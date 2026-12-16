#include "soundquilt/audio/audio_quality.hpp"

#include "fft.hpp"

#include <algorithm>
#include <array>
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

		// 硬削波后的等比例衰减会保留平顶，但峰值不再触及数字满幅。
		// 分声道检查，避免把左右声道相同的样本误当成时间上连续的平顶。
		std::size_t attenuatedClipCount(std::span<const float> samples, std::size_t channels) {
			const auto frames = samples.size() / channels;
			std::size_t total = 0;
			for (std::size_t c = 0; c < channels; ++c) {
				const auto at = [&](std::size_t i) { return samples[i * channels + c]; };
				float peak = 0.0f;
				bool fullScale = false;
				for (std::size_t i = 0; i < frames; ++i) {
					const float s = at(i);
					if (s >= positiveFullScale || s <= -1.0f) {
						fullScale = true;
						break;
					}
					peak = std::max(peak, std::abs(s));
				}
				// 满幅通道沿用原始计数。极低电平下量化台阶容易与平顶混淆。
				if (fullScale || peak < 0.01f) {
					continue;
				}
				constexpr float pcmStep = 1.0f / 32768.0f;
				std::size_t peakSamples = 0;
				std::size_t plateaus = 0;
				for (std::size_t i = 0; i < frames;) {
					const float s = at(i);
					// 正负轨顶可能因 PCM 的非对称量程和再次量化相差一个刻度。
					if (peak - std::abs(s) > pcmStep) {
						++i;
						continue;
					}
					const auto begin = i++;
					while (i < frames && at(i) == s) {
						++i;
					}
					peakSamples += i - begin;
					// 相邻采样至少一侧有明显转折，排除缓慢变化的量化正弦峰值。
					if (i - begin >= 3 &&
						((begin > 0 && std::abs(s - at(begin - 1)) > 8 * pcmStep) ||
						 (i < frames && std::abs(s - at(i)) > 8 * pcmStep))) {
						++plateaus;
					}
				}
				// 单个突发平台或仅有两个幅值的方波不能独立证明削波。
				if (plateaus >= 2 && peakSamples < frames) {
					total += peakSamples;
				}
			}
			return total;
		}


		// 有损编码或重采样后，硬削波的同值平顶会散成一簇相近的振幅。
		// 逐声道寻找对称的高幅值堆积。候选带宽为峰值的 10%，
		// 用其下方两条等宽带估计本底，避免将普通大音量当成失真。
		std::size_t clusteredPeakCount(std::span<const float> samples, std::size_t channels) {
			const auto frames = samples.size() / channels;
			if (frames < 200) {
				return 0;
			}
			constexpr std::size_t bins = 40;
			constexpr std::size_t width = 4;
			std::size_t detected = 0;
			for (std::size_t c = 0; c < channels; ++c) {
				float peak = 0.0f;
				for (std::size_t i = c; i < samples.size(); i += channels) {
					peak = std::max(peak, std::abs(samples[i]));
				}
				if (peak < 0.03f) {
					continue;
				}
				std::array<std::size_t, bins> pos{}, neg{};
				std::size_t exact = 0;
				for (std::size_t i = c; i < samples.size(); i += channels) {
					const auto value = samples[i];
					const auto idx = static_cast<std::size_t>(std::abs(value) / peak * bins);
					++(value < 0 ? neg : pos)[std::min(idx, bins - 1)];
					exact += peak - std::abs(value) <= 1.0f / 32768.0f;
				}
				// 离散方波、稀疏脉冲和低采样率下的纯音不作判据。
				std::size_t occupied = 0;
				for (std::size_t i = 0; i < bins; ++i) {
					occupied += pos[i] + neg[i] != 0;
				}
				if (occupied < bins / 2) {
					continue;
				}
				std::size_t excess = 0;
				for (std::size_t begin = bins / 2; begin + width <= bins; ++begin) {
					std::size_t p = 0, n = 0, below = 0;
					for (auto k = begin; k < begin + width; ++k) {
						p += pos[k];
						n += neg[k];
					}
					for (auto k = begin - 2 * width; k < begin; ++k) {
						below += pos[k] + neg[k];
					}
					const auto count = p + n;
					// 要求正负两侧都有贡献，且局部密度高于本底两倍。
					// 原始满幅或精确平顶沿用原有检测和惩罚。
					if (std::min(p, n) < std::max<std::size_t>(3, frames / 200) ||
						count <= below || exact >= count / 2) {
						continue;
					}
					excess = std::max(excess, count - below / 2);
				}
				if (excess <= frames / 50) {
					continue;
				}
				// 正弦波在波峰也会聚集，但满足 x[i-1]+x[i+1]=k*x[i]。
				// 最小二乘残差极小时按单音处理，不因峰值密集而扣分。
				double xx = 0.0, xy = 0.0, yy = 0.0;
				for (std::size_t i = c + channels; i + channels < samples.size(); i += channels) {
					const double x = samples[i];
					const double y = static_cast<double>(samples[i - channels]) + samples[i + channels];
					xx += x * x;
					xy += x * y;
					yy += y * y;
				}
				if (xx > 0.0 && yy - xy * xy / xx > 1e-4 * xx) {
					detected += excess;
				}
			}
			return detected;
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
			// fullScaleRatio 仍只报告实际满幅的比例。评分和增益估计也考虑衰减后的削波。
			const auto segment = std::span<const float>(audio.samples).subspan(start * channels, frames * channels);
			const auto exactClips = levels.fullScaleCount + attenuatedClipCount(segment, channels);
			const auto clipCount = exactClips >= sampleTotal * 0.02 ? exactClips :
				std::max(exactClips, clusteredPeakCount(segment, channels));
			const auto clipRatio = static_cast<double>(clipCount) / sampleTotal;
			const auto clippingPenalty = 0.70 * std::clamp(clipRatio / 0.02, 0.0, 1.0);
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
				.clipping = clipCount != 0,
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

	void refinePairedQuality(const AudioBuffer& first, const AudioBuffer& second,
		std::vector<SegmentQuality>& a, std::vector<SegmentQuality>& b) {
		if (first.sampleRate < 8000 || first.sampleRate != second.sampleRate ||
			first.channels == 0 || first.channels != second.channels ||
			a.size() != b.size() || a.empty()) {
			return;
		}
		// 对齐的语音在短窗中近似成比例。相对电平中位数抵消设备间固定增益。
		// 若本来就有明显满幅证据，则继续使用原有单轨评分。
		struct Vote { std::size_t block; double delta, peakA, peakB; };
		std::vector<Vote> votes;
		std::vector<double> levels;
		const auto window = static_cast<std::size_t>(first.sampleRate / 40); // 25 ms
		const auto channels = first.channels;
		for (std::size_t i = 0; i < a.size(); ++i) {
			const auto startA = a[i].startFrame;
			const auto startB = b[i].startFrame;
			const auto frames = a[i].frameCount;
			if (frames == 0 || frames != b[i].frameCount ||
				startA > first.frameCount() || frames > first.frameCount() - startA ||
				startB > second.frameCount() || frames > second.frameCount() - startB ||
				(i > 0 && (startA != a[i-1].startFrame + a[i-1].frameCount ||
					startB != b[i-1].startFrame + b[i-1].frameCount)) ||
				a[i].fullScaleRatio >= 0.02 || b[i].fullScaleRatio >= 0.02) {
				return;
			}
			// 两轨的时间轴对应同一段声音，局部帧号可以不同。短于 25 ms 的余量不补零。
			for (std::size_t j = 0; j + window <= frames; j += window) {
				double aa = 0, bb = 0, ab = 0, peakA = 0, peakB = 0;
				const auto* left  = first.samples.data() + (startA + j) * channels;
				const auto* right = second.samples.data() + (startB + j) * channels;
				for (std::size_t k = 0; k < window * channels; ++k) {
					const double x = left[k], y = right[k];
					aa += x * x;
					bb += y * y;
					ab += x * y;
					peakA = std::max(peakA, std::abs(x));
					peakB = std::max(peakB, std::abs(y));
				}
				if (std::min(aa, bb) < 1e-5 * static_cast<double>(window * channels) || ab < 0.8 * std::sqrt(aa * bb)) {
					continue;
				}
				const double delta = 10 * (std::log10(aa) - std::log10(bb));
				votes.push_back({i, delta, peakA, peakB});
				levels.push_back(delta);
			}
		}
		// 至少半秒的有效共同内容；相似度和瞬时功率太低的窗不参与。
		if (levels.size() < 20) {
			return;
		}
		std::ranges::sort(levels);
		const double typical = (levels[(levels.size() - 1) / 2] + levels[levels.size() / 2]) * 0.5;
		std::size_t normal = 0, highA = 0, highB = 0;
		double peakA = 0, peakB = 0;
		std::vector<std::ptrdiff_t> imbalance(a.size());
		for (const auto& v : votes) {
			if (std::abs(v.delta - typical) < 1) {
				++normal;
			} else if (v.delta > typical + 3) {
				++imbalance[v.block];
				++highA;
				peakA = std::max(peakA, v.peakA);
			} else if (v.delta < typical - 3) {
				--imbalance[v.block];
				++highB;
				peakB = std::max(peakB, v.peakB);
			}
		}
		// 两轨交替出现高峰和持续抬升才干预。不要把固定增益差或单侧掉音当成过载。
		if (normal < (votes.size() + 3) / 4 || std::min(highA, highB) < 4 || std::min(peakA, peakB) < 0.5) {
			return;
		}
		// 只限制抬升更久那轨的上限，不重复扣除单轨已判定的削波。
		for (std::size_t i = 0; i < imbalance.size(); ++i) {
			const auto count = std::abs(imbalance[i]);
			if (count > 0) {
				auto& q = imbalance[i] > 0 ? a[i] : b[i];
				q.score = std::min(q.score, std::max(0.0, 100.0 - 35.0 * static_cast<double>(count)));
			}
		}
	}
}
