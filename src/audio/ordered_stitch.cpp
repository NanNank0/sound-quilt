#include "soundquilt/audio/audio_stitch.hpp"

#include "fft.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

namespace soundquilt {
	namespace {
		constexpr std::size_t fftSize = 512;
		constexpr std::size_t bandCount = 24;
		constexpr std::size_t coefficientCount = 16;
		constexpr std::size_t minimumMatch = 25;
		constexpr std::size_t maximumMatch = 95;

		struct Boundary {
			std::size_t firstEnd;
			std::size_t secondStart;
		};

		struct SpeechFrame {
			double rms;
			std::array<double, coefficientCount> coefficients;
		};

		AudioBuffer edge(const AudioBuffer& audio, bool tail) {
			const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
				audio.frameCount(), std::uint64_t{2} * audio.sampleRate));
			const auto begin = tail ? audio.samples.end() - count * audio.channels : audio.samples.begin();
			return {audio.sampleRate, audio.channels, {begin, begin + count * audio.channels}};
		}

		// 有同一段波形时直接用原来的对齐算法，下一轨从这段重复波形的末尾开始
		std::optional<Boundary> waveformBoundary(const AudioBuffer& left, const AudioBuffer& right) {
			const auto offset = estimateTimeOffset(left, right, left.durationSeconds());
			if (!offset || offset->frames >= 0 || offset->correlation < 0.75) {
				return std::nullopt;
			}
			const auto overlap = left.durationSeconds() + offset->seconds();
			if (overlap < 0.25 || overlap + 0.08 > right.durationSeconds()) {
				return std::nullopt;
			}
			return Boundary{left.frameCount(), static_cast<std::size_t>(std::round(overlap * right.sampleRate))};
		}

		class SpeechFeatures {
		public:
			explicit SpeechFeatures(std::uint32_t rate) : rate_(rate), hop_(rate / 100) {
				const auto toMel = [](double hz) { return std::log1p(hz / 700.0); };
				const auto low = toMel(150.0);
				const auto high = toMel(std::min(7000.0, rate / 2.0));
				std::array<double, bandCount + 2> edges{};
				for (std::size_t i = 0; i < edges.size(); i++) {
					edges[i] = 700 * std::expm1(std::lerp(low, high, static_cast<double>(i) / (edges.size() - 1)));
				}
				for (std::size_t band = 0; band < bandCount; band++) {
					const auto left = edges[band];
					const auto center = edges[band + 1];
					const auto right = edges[band + 2];
					for (std::size_t bin = 0; bin < bands_[band].size(); bin++) {
						const auto hz = static_cast<double>(bin * rate) / fftSize;
						bands_[band][bin] = std::max(0.0, std::min((hz - left) / (center - left),
							(right - hz) / (right - center)));
					}
					for (std::size_t k = 0; k < coefficientCount; k++) {
						const auto angle = std::numbers::pi * (k + 1) * (band + 0.5) / bandCount;
						cosines_[k][band] = std::cos(angle) / (5 * (1 + 3 * std::exp(-static_cast<double>(k) / 3)));
					}
				}
			}

			std::vector<SpeechFrame> extract(const AudioBuffer& audio) const {
				// 先把两轨换成同一分析采样率，同一个窗口只比较各频段的强弱分布
				const auto count = static_cast<std::size_t>(std::uint64_t{audio.frameCount()} * rate_ / audio.sampleRate);
				std::vector<double> mono(count);
				for (std::size_t i = 0; i < count; i++) {
					const auto from = std::uint64_t{i} * audio.sampleRate / rate_ * audio.channels;
					const auto to = std::uint64_t{i + 1} * audio.sampleRate / rate_ * audio.channels;
					double sum = 0;
					for (auto sample = from; sample < to; sample++) {
						sum += audio.samples[sample];
					}
					if (!std::isfinite(sum)) {
						return {};
					}
					mono[i] = sum / static_cast<double>(to - from);
				}

				const auto window = static_cast<std::size_t>(rate_ / 40);
				std::vector<double> weights(window);
				for (std::size_t i = 0; i < window; i++) {
					weights[i] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (window - 1));
				}
				std::vector<detail::Complex> bins(fftSize);
				std::vector<SpeechFrame> frames(count / hop_ + 1);
				for (std::size_t frame = 0; frame < frames.size(); frame++) {
					std::ranges::fill(bins, detail::Complex{});
					double squares = 0;
					for (std::size_t i = 0; i < window; i++) {
						const auto sample = frame * hop_ + i;
						if (sample >= window / 2 && sample - window / 2 < count) {
							const auto value = mono[sample - window / 2];
							bins[i] = value * weights[i];
							squares += value * value;
						}
					}
					frames[frame].rms = std::sqrt(squares / window);
					detail::fft(bins, false);

					std::array<double, fftSize / 2 + 1> power{};
					for (std::size_t bin = 0; bin < power.size(); bin++) {
						power[bin] = std::norm(bins[bin]);
					}
					std::array<double, bandCount> levels{};
					for (std::size_t band = 0; band < bandCount; band++) {
						double energy = 0;
						for (std::size_t bin = 0; bin < power.size(); bin++) {
							energy += power[bin] * bands_[band][bin];
						}
						levels[band] = 10 * std::log10(std::max(energy, 1e-9));
					}
					const auto peak = *std::ranges::max_element(levels);
					for (auto& level : levels) {
						level = std::max(-45.0, level - peak);
					}
					// 取倒谱系数保留频谱包络，降低音量和波形相位的影响
					for (std::size_t k = 0; k < coefficientCount; k++) {
						for (std::size_t band = 0; band < bandCount; band++) {
							frames[frame].coefficients[k] += levels[band] * cosines_[k][band];
						}
					}
				}
				return frames;
			}

			std::size_t toSourceFrame(std::size_t frame, const AudioBuffer& audio) const {
				return static_cast<std::size_t>(std::min<std::uint64_t>(audio.frameCount(),
					std::uint64_t{frame} * hop_ * audio.sampleRate / rate_));
			}

		private:
			std::uint32_t rate_;
			std::size_t hop_;
			std::array<std::array<double, fftSize / 2 + 1>, bandCount> bands_{};
			std::array<std::array<double, bandCount>, coefficientCount> cosines_{};
		};

		double featureVariation(std::span<const SpeechFrame> frames) {
			double variance = 0;
			for (std::size_t k = 0; k < coefficientCount; k++) {
				double total = 0;
				double squares = 0;
				for (const auto& frame : frames) {
					const auto value = frame.coefficients[k];
					total += value;
					squares += value * value;
				}
				const auto mean = total / frames.size();
				variance += squares / frames.size() - mean * mean;
			}
			return std::sqrt(std::max(0.0, variance / coefficientCount));
		}

		double featureDistance(const SpeechFrame& left, const SpeechFrame& right, double leftPeak, double rightPeak) {
			double sum = 0;
			for (std::size_t k = 0; k < coefficientCount; k++) {
				const auto delta = left.coefficients[k] - right.coefficients[k];
				sum += delta * delta;
			}
			const auto levelRatio = std::max(0.03, left.rms / leftPeak) / std::max(0.03, right.rms / rightPeak);
			return std::sqrt(sum / coefficientCount) + 0.5 * std::abs(std::log10(levelRatio));
		}

		std::optional<std::size_t> matchSpeech(std::span<const SpeechFrame> left, std::span<const SpeechFrame> right,
			double leftPeak, double rightPeak) {
			struct Path {
				double cost = std::numeric_limits<double>::infinity();
				std::size_t start = 0;
			};
			const auto columns = right.size();
			std::vector<double> costs(left.size() * columns);
			std::vector<Path> paths(costs.size());
			for (std::size_t i = 0; i < left.size(); i++) {
				for (std::size_t j = 0; j < columns; j++) {
					costs[i * columns + j] = featureDistance(left[i], right[j], leftPeak, rightPeak) - 3.35;
				}
				paths[i * columns] = {costs[i * columns], i};
			}

			// 后轨固定从开头开始，前轨可以从任一窗口开始，逐帧匹配允许一边稍快
			for (std::size_t i = 1; i < left.size(); i++) {
				for (std::size_t j = 1; j < columns; j++) {
					const auto index = i * columns + j;
					auto best = paths[index - columns - 1];
					if (i > 1) {
						auto slower = paths[index - 2 * columns - 1];
						slower.cost += 0.55 + costs[index - columns] / 2;
						if (slower.cost < best.cost) {
							best = slower;
						}
					}
					if (j > 1) {
						auto slower = paths[index - columns - 2];
						slower.cost += 0.55 + costs[index - 1] / 2;
						if (slower.cost < best.cost) {
							best = slower;
						}
					}
					paths[index] = {best.cost + costs[index], best.start};
				}
			}

			// 只看走到前轨末尾的匹配，持续的底噪或很平的频谱不足以确认重复
			std::vector<double> scores(columns);
			for (std::size_t j = minimumMatch; j < columns; j++) {
				const auto path = paths[(left.size() - 1) * columns + j];
				const auto length = left.size() - path.start;
				const auto averageLength = (length + j + 1) / 2.0;
				if (length >= minimumMatch && -path.cost >= 0.28 * averageLength &&
					featureVariation(left.subspan(path.start)) >= 1.65 &&
					featureVariation(right.first(j + 1)) >= 1.65) {
					scores[j] = -path.cost;
				}
			}
			const auto best = std::ranges::max_element(scores);
			if (*best == 0) {
				return std::nullopt;
			}
			const auto end = static_cast<std::size_t>(best - scores.begin());
			for (std::size_t j = 0; j < columns; j++) {
				const auto distance = j > end ? j - end : end - j;
				if (distance >= 10 && scores[j] >= *best * 0.88) {
					return std::nullopt;
				}
			}
			return end;
		}

		std::size_t quietFrame(std::span<const SpeechFrame> frames, std::size_t from) {
			// 从匹配末尾往后最多找六个窗口，尽量在音量较小的地方剪
			const auto nearby = frames.subspan(from, std::min<std::size_t>(7, frames.size() - from));
			return from + static_cast<std::size_t>(std::ranges::min_element(nearby, {}, &SpeechFrame::rms) - nearby.begin());
		}

		std::optional<Boundary> speechBoundary(const AudioBuffer& left, const AudioBuffer& right) {
			const auto rate = std::min({16000u, left.sampleRate, right.sampleRate});
			if (rate < 8000) {
				return std::nullopt;
			}
			const SpeechFeatures features(rate);
			const auto a = features.extract(left);
			const auto b = features.extract(right);
			if (a.empty() || b.empty()) {
				return std::nullopt;
			}
			const auto aPeak = std::ranges::max_element(a, {}, &SpeechFrame::rms)->rms;
			const auto bPeak = std::ranges::max_element(b, {}, &SpeechFrame::rms)->rms;
			if (aPeak < 0.003 || bPeak < 0.003) {
				return std::nullopt;
			}

			// 编码和录音都可能留下空白，先找到前轨最后一个响窗和后轨第一个响窗
			const auto activeA = std::find_if(a.rbegin(), a.rend(), [&](const auto& frame) { return frame.rms >= 0.16 * aPeak; });
			const auto activeB = std::ranges::find_if(b, [&](const auto& frame) { return frame.rms >= 0.16 * bPeak; });
			const auto end = static_cast<std::size_t>(activeA.base() - a.begin() - 1);
			const auto begin = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, activeB - b.begin() - 2));
			const auto first = end > maximumMatch ? end - maximumMatch : 0;
			const auto count = std::min(maximumMatch + 1, b.size() - begin);
			if (end + 1 - first < minimumMatch || count <= minimumMatch) {
				return std::nullopt;
			}

			const auto match = matchSpeech(std::span(a).subspan(first, end + 1 - first),
				std::span(b).subspan(begin, count), aPeak, bPeak);
			if (!match) {
				return std::nullopt;
			}
			const auto cutA = quietFrame(a, end);
			const auto cutB = quietFrame(b, begin + *match);
			if (cutB + 8 >= b.size() || a[cutA].rms > 0.35 * aPeak || b[cutB].rms > 0.35 * bPeak) {
				return std::nullopt;
			}
			return Boundary{features.toSourceFrame(cutA, left), features.toSourceFrame(cutB, right)};
		}
	}

	std::optional<OrderedStitchPlan> planOrderedStitch(std::span<const AudioBuffer> recordings) {
		if (recordings.empty()) {
			return std::nullopt;
		}
		OrderedStitchPlan plan;
		plan.ranges.reserve(recordings.size());
		for (const auto& audio : recordings) {
			if (audio.sampleRate == 0 || audio.channels == 0 || audio.samples.empty() ||
				audio.samples.size() % audio.channels != 0) {
				return std::nullopt;
			}
			plan.ranges.push_back({0, audio.frameCount()});
		}
		for (std::size_t i = 1; i < recordings.size(); i++) {
			const auto& previous = recordings[i - 1];
			const auto left = edge(previous, true);
			const auto right = edge(recordings[i], false);
			auto boundary = waveformBoundary(left, right);
			if (!boundary) {
				boundary = speechBoundary(left, right);
			}
			if (!boundary) {
				continue;
			}
			const auto end = previous.frameCount() - left.frameCount() + boundary->firstEnd;
			if (end <= plan.ranges[i - 1].firstFrame) {
				continue;
			}
			plan.ranges[i - 1].endFrame = end;
			plan.ranges[i].firstFrame = boundary->secondStart;
			plan.matchedBoundaries++;
		}

		// 每轨的保留部分在输出采样率的帧网格上接续，表格仍显示原录音的起点
		const auto rate = recordings.front().sampleRate;
		double next = 0;
		plan.startSeconds.reserve(recordings.size());
		for (std::size_t i = 0; i < recordings.size(); i++) {
			const auto& audio = recordings[i];
			const auto range = plan.ranges[i];
			plan.startSeconds.push_back(next / rate - static_cast<double>(range.firstFrame) / audio.sampleRate);
			next += std::max(1.0, std::round(static_cast<double>(range.endFrame - range.firstFrame) * rate / audio.sampleRate));
		}
		return plan;
	}
}
