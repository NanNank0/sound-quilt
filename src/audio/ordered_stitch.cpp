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

		AudioBuffer edge(const AudioBuffer& audio, bool tail, std::size_t padding = 0) {
			const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
				audio.frameCount() - padding, std::uint64_t{2} * audio.sampleRate));
			const auto first = tail ? audio.frameCount() - padding - count : padding;
			const auto begin = audio.samples.begin() + first * audio.channels;
			return {audio.sampleRate, audio.channels, {begin, begin + count * audio.channels}};
		}

		// 只移动搜索窗口，不直接删音。若未找到重复，仍保留录音及其首尾空白。
		std::size_t quietPadding(const AudioBuffer& audio, bool tail) {
			const auto hop = std::max<std::size_t>(1, audio.sampleRate / 100);
			const auto blocks = std::min<std::size_t>(500, audio.frameCount() / hop);
			if (blocks < 15) return 0;
			std::array<double, 500> power{};
			double peak = 0;
			for (std::size_t i = 0; i < blocks; ++i) {
				const auto start = tail ? audio.frameCount() - (i + 1) * hop : i * hop;
				const auto samples = std::span(audio.samples).subspan(start * audio.channels, hop * audio.channels);
				for (const double x : samples) power[i] += x * x;
				peak = std::max(peak, power[i]);
			}
			// 连续至少 250 毫秒的弱音才移动，给语音起止和匹配后的静音探测留出 100 毫秒。
			// 若直接补了 150 毫秒以上全零采样，则只需留一帧上下文。
			std::size_t zeros = 0;
			while (zeros < blocks && power[zeros] == 0) ++zeros;
			if (zeros >= 15 && zeros < blocks) return (zeros - 1) * hop;
			const auto threshold = peak * 0.0025;
			std::size_t quiet = 0;
			while (quiet < blocks && power[quiet] <= threshold) ++quiet;
			return quiet >= 25 && quiet < blocks ? (quiet - 10) * hop : 0;
		}

		// 有底噪时，不能依赖从文件边缘开始的连续静音。仅在找不到接缝时，尝试判定
		// 持续平稳、没有明显基频的环境声，保留开口/收尾上下文，再做一次语音匹配。
		std::size_t roomTonePadding(const AudioBuffer& audio, bool tail) {
			if (audio.sampleRate < 8000) return 0;
			const auto hop = static_cast<std::size_t>(audio.sampleRate / 100);
			const auto blocks = std::min<std::size_t>(500, audio.frameCount() / hop);
			constexpr std::size_t context = 10, history = 24;
			if (blocks < history + minimumMatch) return 0;
			const auto start = [&](std::size_t i) {
				return tail ? audio.frameCount() - (i + 1) * hop : i * hop;
			};
			std::array<double, 500> power{};
			double peak = 0;
			for (std::size_t i = 0; i < blocks; ++i) {
				const auto block = std::span(audio.samples).subspan(start(i) * audio.channels, hop * audio.channels);
				for (const double x : block) power[i] += x * x;
				if (!std::isfinite(power[i])) return 0;
				peak = std::max(peak, power[i]);
			}
			std::array<double, history> floor;
			std::copy_n(power.begin(), history, floor.begin());
			std::ranges::sort(floor);
			// 接受约 8 dB 内的自然波动，边缘至少比主声弱约 8 dB。
			if (floor[2] <= 0 || floor[history - 3] > std::min(6.3 * floor[2], 0.16 * peak)) return 0;
			const auto threshold = std::max(0.1 * peak, 4 * floor[history / 2]);
			std::size_t quiet = 0;
			while (quiet + 2 < blocks) {
				if (power[quiet] >= threshold && (power[quiet + 1] >= threshold || power[quiet + 2] >= threshold)) break;
				++quiet;
			}
			if (quiet < history || quiet + 2 >= blocks) return 0;

			// 每 40 毫秒检查 2.5 到 15 毫秒的周期性，避免把轻声说出的长元音当作噪声。
			// 4 kHz 下用等宽小块的均值近似，避免按输入采样率平方增加计算量。
			for (std::size_t i = 0; i + 4 <= quiet - context; i += 4) {
				const auto first = start(tail ? i + 3 : i);
				std::array<double, 160> samples{};
				for (std::size_t j = 0; j < samples.size(); ++j) {
					const auto a = (first + j * hop / 40) * audio.channels;
					const auto b = (first + (j + 1) * hop / 40) * audio.channels;
					for (auto k = a; k < b; ++k) samples[j] += audio.samples[k];
					samples[j] /= static_cast<double>(b - a);
				}
				double powerSum = 0;
				for (double x : samples) powerSum += x * x;
				if (powerSum == 0) continue;
				for (std::size_t lag = 10; lag <= 60; ++lag) {
					double corr = 0;
					for (auto j = lag; j < samples.size(); ++j) corr += samples[j] * samples[j - lag];
					if (corr > 0.5 * powerSum) return i < history ? 0 : i * hop;
				}
			}
			return (quiet - context) * hop;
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
			// 前轨若补了数字静音，偏移仍可能匹配，但在文件末尾硬切会漏掉同位置的后轨语音。
			// 在共同时间轴上等量回退；两轨都安静的尾巴仍由后轨提供。
			auto keep = left.frameCount();
			while (keep > 0) {
				const auto frame = std::span(left.samples).subspan((keep - 1) * left.channels, left.channels);
				if (!std::ranges::all_of(frame, [](float sample) { return sample == 0; })) break;
				--keep;
			}
			const auto pad = static_cast<double>(left.frameCount() - keep) / left.sampleRate;
			if (pad < 0.005) {
				keep = left.frameCount();
			} else if (overlap - pad < 0.2) {
				return std::nullopt;
			}
			const auto cut = static_cast<double>(keep) / left.sampleRate + offset->seconds();
			return Boundary{keep, static_cast<std::size_t>(std::round(cut * right.sampleRate))};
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
			// 用当前两段录音所有窗口对的距离作参照。音色相近的说话人即使念不同内容，
			// 也常有很低的距离。匹配路径的单位代价必须进入距离最低的一成，另保留绝对门槛。
			// costs 在动态规划结束后不再按索引使用，可以原地取分位数。
			const auto cutoff = costs.begin() + costs.size() / 10;
			std::nth_element(costs.begin(), cutoff, costs.end());
			const auto minimumMargin = std::max(0.28, -*cutoff);
			for (std::size_t j = minimumMatch; j < columns; j++) {
				const auto path = paths[(left.size() - 1) * columns + j];
				const auto length = left.size() - path.start;
				const auto averageLength = (length + j + 1) / 2.0;
				if (length >= minimumMatch && -path.cost >= minimumMargin * averageLength &&
					featureVariation(left.subspan(path.start)) >= 1.65 &&
					featureVariation(right.first(j + 1)) >= 1.65) {
					// 减轻长路径累积微弱相似度造成的偏置。
					scores[j] = -path.cost - 0.5 * minimumMargin * averageLength;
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
			auto cutA = quietFrame(a, end);
			auto cutB = quietFrame(b, begin + *match);
			if (cutB + 8 >= b.size() || a[cutA].rms > 0.35 * aPeak || b[cutB].rms > 0.35 * bPeak) {
				return std::nullopt;
			}
			// 两侧都留有安静尾音时，等量向后移动切点，保留前轨的自然停顿。遇到轻声即停。
			for (std::size_t move = 0; move < 12 && cutA + 1 < a.size() && cutB + 9 < b.size(); ++move) {
				if (a[cutA].rms > 0.06 * aPeak || b[cutB].rms > 0.06 * bPeak ||
					a[cutA + 1].rms > 0.06 * aPeak || b[cutB + 1].rms > 0.06 * bPeak) break;
				++cutA;
				++cutB;
			}
			return Boundary{features.toSourceFrame(cutA, left), features.toSourceFrame(cutB, right)};
		}

		// A/B 与 B/C 的裁切相交时，只能在确认 A 和 B 是相同采样的区域内改动旧接缝。
		// 将接缝两侧等量前移，使 B 留下足够的尾段。选择低能量处，避免切开响音。
		bool moveSharedSeam(const AudioBuffer& a, const AudioBuffer& b, StitchRange& left,
			StitchRange& middle, std::size_t newEnd) {
			if (a.sampleRate != b.sampleRate || a.channels != b.channels) return false;
			const auto step = std::max<std::size_t>(1, a.sampleRate / 100);
			if (newEnd < 8 * step || middle.firstFrame < newEnd) return false;
			const auto available = std::min(middle.firstFrame, left.endFrame - left.firstFrame);
			const auto delta = middle.firstFrame - newEnd;
			if (available < delta + 10 * step) return false;
			const auto extent = std::min(available - step, delta + 32 * step);
			const auto leftPart = std::span(a.samples).subspan((left.endFrame - extent) * a.channels, extent * a.channels);
			const auto rightPart = std::span(b.samples).subspan((middle.firstFrame - extent) * b.channels, extent * b.channels);
			// 保守判据：不得仅凭发音相似而替换用户的一段原声。
			if (!std::ranges::equal(leftPart, rightPart)) return false;
			double minimum = std::numeric_limits<double>::infinity();
			std::size_t shift = 0;
			for (auto length = delta + 8 * step; length + step <= extent; length += step) {
				double power = 0;
				const auto center = middle.firstFrame - length;
				for (const double x : std::span(b.samples).subspan((center - step) * b.channels, 2 * step * b.channels))
					power += x * x;
				if (power < minimum) {
					minimum = power;
					shift = length;
				}
			}
			if (!shift) return false;
			left.endFrame -= shift;
			middle.firstFrame -= shift;
			return true;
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
			auto left = edge(previous, true);
			auto right = edge(recordings[i], false);
			auto boundary = waveformBoundary(left, right);
			std::size_t tail = 0, head = 0;
			if (!boundary) {
				tail = quietPadding(previous, true);
				head = quietPadding(recordings[i], false);
				if (tail || head) {
					left = edge(previous, true, tail);
					right = edge(recordings[i], false, head);
					boundary = waveformBoundary(left, right);
				}
			}
			if (!boundary) {
				boundary = speechBoundary(left, right);
			}
			if (!boundary) {
				const auto newTail = std::max(tail, roomTonePadding(previous, true));
				const auto newHead = std::max(head, roomTonePadding(recordings[i], false));
				if (newTail != tail || newHead != head) {
					tail = newTail;
					head = newHead;
					left = edge(previous, true, tail);
					right = edge(recordings[i], false, head);
					boundary = speechBoundary(left, right);
				}
			}
			if (!boundary) {
				continue;
			}
			const auto end = previous.frameCount() - tail - left.frameCount() + boundary->firstEnd;
			if (end <= plan.ranges[i - 1].firstFrame && (i < 2 ||
				!moveSharedSeam(recordings[i - 2], previous, plan.ranges[i - 2], plan.ranges[i - 1], end))) {
				++plan.conflictingBoundaries;
				continue;
			}
			plan.ranges[i - 1].endFrame = end;
			plan.ranges[i].firstFrame = head + boundary->secondStart;
			plan.matchedBoundaries++;
		}

		// 每轨的保留部分在输出采样率的帧网格上接续，表格仍显示原录音的起点
		const auto rate = std::ranges::max_element(recordings, {}, &AudioBuffer::sampleRate)->sampleRate;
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
