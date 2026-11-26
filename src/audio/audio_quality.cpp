#include "soundquilt/audio/audio_quality.hpp"

#include "fft.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>

namespace soundquilt {
	namespace {
		constexpr double quietDbfs = -50.0;
		constexpr double healthyDbfs = -25.0;
		constexpr double positiveFullScale = 32767.0 / 32768.0;
		constexpr std::uint32_t speechLowHz = 150;
		constexpr std::uint32_t speechHighHz = 4000;

		struct LevelStats {
			double sumSquares = 0.0;
			double peak = 0.0;
			std::size_t fullScaleCount = 0;
		};

		struct WindowSpectrum {
			double speechBandRatio;
			double flatness;
			double strongestToneRatio;
		};

		struct SpectrumWorkspace {
			std::vector<detail::Complex> bins;
			std::vector<double> power;
			std::vector<double> window;
		};

		double dbfsFromPower(double power) {
			return power > 0.0 ? 10.0 * std::log10(power) : -std::numeric_limits<double>::infinity();
		}

		std::optional<LevelStats> measureLevels(std::span<const float> samples) {
			LevelStats stats;
			for (const double sample : samples) {
				if (!std::isfinite(sample)) {
					return std::nullopt;
				}
				stats.sumSquares += sample * sample;
				stats.peak = std::max(stats.peak, std::abs(sample));
				// 16 位 PCM 的正满幅是 32767，负满幅是 -32768，归一化以后的边界也不同
				if (sample >= positiveFullScale || sample <= -1.0) {
					++stats.fullScaleCount;
				}
			}
			return stats;
		}

		std::optional<WindowSpectrum> measureSpectrum(std::span<const float> samples,
			std::size_t channels, std::uint32_t sampleRate, SpectrumWorkspace& workspace) {
			const auto frames = samples.size() / channels;
			const auto fftSize = workspace.bins.size();
			const auto lowBin = static_cast<std::size_t>(
				(std::uint64_t{speechLowHz} * fftSize + sampleRate - 1) / sampleRate);
			const auto highBin = std::min(workspace.power.size() - 1,
				static_cast<std::size_t>(std::uint64_t{speechHighHz} * fftSize / sampleRate));
			if (highBin < lowBin || highBin - lowBin < 3) {
				return std::nullopt;
			}

			// 每个短窗两端乘 Hann 系数，减轻直接切断造成的频谱泄漏
			if (workspace.window.size() != frames) {
				workspace.window.resize(frames);
				for (std::size_t i = 0; i < frames; i++) {
					const auto phase = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(frames);
					workspace.window[i] = 0.5 - 0.5 * std::cos(phase);
				}
			}

			std::fill(workspace.power.begin(), workspace.power.end(), 0.0);
			for (std::size_t channel = 0; channel < channels; channel++) {
				double mean = 0.0;
				for (std::size_t i = 0; i < frames; i++) {
					mean += samples[i * channels + channel];
				}
				mean /= static_cast<double>(frames);

				// 每个声道单独去掉均值并做 FFT，再把各声道的功率加在一起
				// 这样两个声道就算相位相反，能量也可以正常参与统计
				std::fill(workspace.bins.begin(), workspace.bins.end(), detail::Complex{});
				for (std::size_t i = 0; i < frames; i++) {
					workspace.bins[i] = (samples[i * channels + channel] - mean) * workspace.window[i];
				}
				detail::fft(workspace.bins, false);
				for (std::size_t bin = 1; bin < workspace.power.size(); bin++) {
					const auto weight = bin + 1 == workspace.power.size() ? 0.5 : 1.0;
					workspace.power[bin] += weight * std::norm(workspace.bins[bin]);
				}
			}

			double totalPower = 0.0;
			double speechPower = 0.0;
			std::size_t strongestBin = lowBin;
			for (std::size_t bin = 1; bin < workspace.power.size(); bin++) {
				const auto power = workspace.power[bin];
				totalPower += power;
				if (bin >= lowBin && bin <= highBin) {
					speechPower += power;
					if (power > workspace.power[strongestBin]) {
						strongestBin = bin;
					}
				}
			}
			if (totalPower <= 0.0) {
				return std::nullopt;
			}
			if (speechPower <= 0.0) {
				return WindowSpectrum{0.0, 0.0, 1.0};
			}

			// 平坦度是几何平均除以算术平均，先用平均功率归一化，再在对数里算几何平均
			const auto bandSize = static_cast<double>(highBin - lowBin + 1);
			const auto meanPower = speechPower / bandSize;
			double logSum = 0.0;
			for (std::size_t bin = lowBin; bin <= highBin; bin++) {
				logSum += std::log(std::max(workspace.power[bin] / meanPower, 1e-12));
			}

			// 看最强频点附近集中了多少能量，用来区分单一纯音和有多个频率成分的声音
			const auto peakWidth = static_cast<std::size_t>((std::uint64_t{60} * fftSize + sampleRate - 1) / sampleRate);
			const auto peakBegin = strongestBin - std::min(peakWidth, strongestBin - lowBin);
			const auto peakEnd = std::min(highBin, strongestBin + peakWidth);
			double tonePower = 0.0;
			for (std::size_t bin = peakBegin; bin <= peakEnd; bin++) {
				tonePower += workspace.power[bin];
			}
			return WindowSpectrum{
				std::clamp(speechPower / totalPower, 0.0, 1.0),
				std::clamp(std::exp(logSum / bandSize), 0.0, 1.0),
				std::clamp(tonePower / speechPower, 0.0, 1.0),
			};
		}

		std::optional<SegmentQuality> measureSegment(const AudioBuffer& audio, std::size_t start,
			std::size_t frames, std::size_t windowFrames, std::size_t minSpectrumFrames,
			SpectrumWorkspace& workspace) {
			const auto channels = static_cast<std::size_t>(audio.channels);
			LevelStats levels;
			std::size_t spectralFrames = 0;
			std::size_t speechFrames = 0;
			std::size_t noiseFrames = 0;
			double ratioSum = 0.0;
			double flatnessSum = 0.0;
			double noiseSquares = 0.0;

			for (std::size_t offset = 0; offset < frames;) {
				const auto count = std::min(windowFrames, frames - offset);
				const std::span<const float> samples(audio.samples.data() + (start + offset) * channels, count * channels);
				offset += count;

				const auto stats = measureLevels(samples);
				if (!stats) {
					return std::nullopt;
				}
				levels.sumSquares += stats->sumSquares;
				levels.peak = std::max(levels.peak, stats->peak);
				levels.fullScaleCount += stats->fullScaleCount;

				// 整段电平统计包含每个采样点，频谱只分析够长而且有声音的短窗
				const auto power = stats->sumSquares / static_cast<double>(samples.size());
				if (count < minSpectrumFrames || dbfsFromPower(power) <= quietDbfs) {
					continue;
				}
				const auto window = measureSpectrum(samples, channels, audio.sampleRate, workspace);
				if (!window) {
					continue;
				}
				spectralFrames += count;
				ratioSum += window->speechBandRatio * static_cast<double>(count);
				flatnessSum += window->flatness * static_cast<double>(count);

				// 频谱比较平的窗计成宽带噪声候选，能量集中在语音频段且有多个成分的窗计成语音候选
				if (window->flatness >= 0.45) {
					noiseFrames += count;
					noiseSquares += stats->sumSquares;
				} else if (window->speechBandRatio >= 0.55 && window->flatness <= 0.30 &&
					window->strongestToneRatio <= 0.90) {
					speechFrames += count;
				}
			}

			const auto frameTotal = static_cast<double>(frames);
			const auto sampleTotal = static_cast<double>(frames * channels);
			const auto rmsDbfs = dbfsFromPower(levels.sumSquares / sampleTotal);
			const auto fullScaleRatio = static_cast<double>(levels.fullScaleCount) / sampleTotal;
			std::optional<SegmentSpectrum> spectrum;
			if (spectralFrames != 0) {
				std::optional<double> noiseDbfs;
				if (noiseFrames != 0) {
					noiseDbfs = dbfsFromPower(noiseSquares / static_cast<double>(noiseFrames * channels));
				}
				const auto analyzed = static_cast<double>(spectralFrames);
				spectrum = SegmentSpectrum{
					ratioSum / analyzed,
					flatnessSum / analyzed,
					static_cast<double>(speechFrames) / frameTotal,
					static_cast<double>(noiseFrames) / frameTotal,
					noiseDbfs,
				};
			}

			// 电平到健康范围就给满基础分，满幅和声音明显的宽带噪声按比例扣分
			const auto levelFactor = std::clamp((rmsDbfs - quietDbfs) / (healthyDbfs - quietDbfs), 0.0, 1.0);
			const auto clippingPenalty = 0.70 * std::clamp(fullScaleRatio / 0.02, 0.0, 1.0);
			double noisePenalty = 0.0;
			if (spectrum && spectrum->noiseDbfs) {
				const auto noiseLevel = std::clamp((*spectrum->noiseDbfs - quietDbfs) / (healthyDbfs - quietDbfs), 0.0, 1.0);
				noisePenalty = 0.60 * spectrum->noiseRatio * noiseLevel;
			}
			return SegmentQuality{
				.startFrame = start,
				.frameCount = frames,
				.rmsDbfs = rmsDbfs,
				.peakDbfs = dbfsFromPower(levels.peak * levels.peak),
				.fullScaleRatio = fullScaleRatio,
				.spectrum = spectrum,
				.score = 100.0 * levelFactor * (1.0 - clippingPenalty) * (1.0 - noisePenalty),
				.quiet = rmsDbfs <= quietDbfs,
				.clipping = levels.fullScaleCount != 0,
				.noisy = spectrum && spectrum->noiseRatio >= 0.35,
			};
		}
	}

	std::optional<std::vector<SegmentQuality>> analyzeAudioQuality(const AudioBuffer& audio, double segmentSeconds) {
		if (audio.sampleRate == 0 || audio.channels == 0 || audio.samples.size() % audio.channels != 0 ||
			!std::isfinite(segmentSeconds) || segmentSeconds <= 0.0) {
			return std::nullopt;
		}

		std::vector<SegmentQuality> results;
		const auto totalFrames = audio.frameCount();
		if (totalFrames == 0) {
			return results;
		}

		// 按帧切段，最后一段照实际长度算，短窗取约三十二分之一秒
		const auto requested = segmentSeconds * audio.sampleRate;
		const auto segmentFrames = requested >= static_cast<double>(totalFrames) ? totalFrames
			: std::max<std::size_t>(1, static_cast<std::size_t>(std::round(requested)));
		const auto nominalWindow = std::clamp<std::size_t>((std::uint64_t{audio.sampleRate} + 16) / 32, 1, 4096);
		const auto windowFrames = std::min(segmentFrames, nominalWindow);
		const auto minSpectrumFrames = std::max<std::size_t>(16, (std::uint64_t{audio.sampleRate} + 99) / 100);
		const auto fftSize = std::bit_ceil(windowFrames);
		SpectrumWorkspace workspace{
			std::vector<detail::Complex>(fftSize), std::vector<double>(fftSize / 2 + 1), {},
		};

		results.reserve(1 + (totalFrames - 1) / segmentFrames);
		for (std::size_t start = 0; start < totalFrames;) {
			const auto frames = std::min(segmentFrames, totalFrames - start);
			const auto quality = measureSegment(audio, start, frames, windowFrames, minSpectrumFrames, workspace);
			if (!quality) {
				return std::nullopt;
			}
			results.push_back(*quality);
			start += frames;
		}
		return results;
	}
}
