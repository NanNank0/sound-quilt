#include "soundquilt/audio/time_offset.hpp"

#include "fft.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <vector>

/*
* 这个文件是用来解决两段声音延时的问题，举个例子
* 帧下标	0	1	2	3	4	5
* 文件一	2	5	1	4
* 文件二	0	0	2	5	1	4
* 这个录的是同一段声音，但是出声的位置不一样
* 所以要计算中间间隔的时间然后把它拉回来
* 这里算出的是 +2，对齐时就比文件一的第 i 帧和文件二的第 i + 2 帧
* 整体分两步，先用低采样率找大概位置，再在那个位置附近细查
*/

namespace soundquilt {
	namespace {
		// 粗查每秒最多看 2000 个采样点，细查的比较采样率最高 48000 Hz
		constexpr std::uint32_t coarseSampleRate = 2000;
		constexpr std::uint32_t maxFineSampleRate = 48000;
		constexpr double minimumCorrelation = 0.5;

		struct Overlap {
			std::size_t firstStart;
			std::size_t secondStart;
			std::size_t count;
		};

		struct Moments {
			double sum = 0.0;
			double squares = 0.0;
		};

		bool hasCompleteFrames(const AudioBuffer& audio) {
			return audio.sampleRate != 0 && audio.channels != 0 && !audio.samples.empty() &&
				audio.samples.size() % audio.channels == 0;
		}

		std::size_t frameCountAtRate(const AudioBuffer& audio, std::uint32_t rate) {
			// 先算完整秒数能换成多少帧，再算余下的帧，分开算可以避免用整段帧数去乘采样率
			const auto frames = audio.frameCount();
			return frames / audio.sampleRate * rate + static_cast<std::size_t>(
				std::uint64_t{frames % audio.sampleRate} * rate / audio.sampleRate);
		}

		std::size_t minimumOverlapFrames(std::uint32_t rate) {
			// 四分之一秒换成帧数，向上取整，同时至少要有 16 帧
			return std::max<std::size_t>(16, (std::uint64_t{rate} + 3) / 4);
		}

		std::int64_t offsetLimit(double seconds, std::uint32_t rate, std::size_t availableFrames) {
			// 把用户给的搜索秒数换成帧数，再限制在还能凑够重叠的范围里
			const auto frames = seconds * rate;
			return frames >= static_cast<double>(availableFrames)
				? static_cast<std::int64_t>(availableFrames)
				: static_cast<std::int64_t>(frames);
		}

		Overlap overlapAt(std::size_t firstCount, std::size_t secondCount, std::int64_t offset) {
			// 比如偏移 +2 时从第一段的第 0 帧和第二段的第 2 帧开始比，偏移 -2 时反过来
			const auto firstStart = static_cast<std::size_t>(std::max<std::int64_t>(0, -offset));
			const auto secondStart = static_cast<std::size_t>(std::max<std::int64_t>(0, offset));
			// 哪一边先到末尾，重叠区间就在哪里结束
			return {firstStart, secondStart, std::min(firstCount - firstStart, secondCount - secondStart)};
		}

		// 把对应时段里的样本和声道取平均，变成同一低采样率的单声道
		std::vector<float> makeAnalysisTrack(const AudioBuffer& audio, std::uint32_t rate) {
			std::vector<float> track(frameCountAtRate(audio, rate));
			std::size_t sampleIndex = 0;
			std::uint64_t remainder = 0;
			for (auto& monoSample : track) {
				remainder += audio.sampleRate;
				const auto frames = static_cast<std::size_t>(remainder / rate);
				remainder %= rate;
				const auto sampleCount = frames * audio.channels;
				const auto end = sampleIndex + sampleCount;

				double sum = 0.0;
				for (; sampleIndex < end; sampleIndex++) {
					sum += audio.samples[sampleIndex];
				}
				if (!std::isfinite(sum)) {
					return {};
				}
				monoSample = static_cast<float>(sum / static_cast<double>(sampleCount));
			}
			return track;
		}

		// prefix[i] 记的是前 i 个采样点的和与平方和。求一段区间时，用结束位置的值减去开始位置的值。
		std::vector<Moments> prefixMoments(const std::vector<float>& track) {
			std::vector<Moments> result(track.size() + 1);
			for (std::size_t i = 0; i < track.size(); i++) {
				const double sample = track[i];
				result[i + 1] = {result[i].sum + sample, result[i].squares + sample * sample};
			}
			return result;
		}

		Moments rangeMoments(const std::vector<Moments>& prefix, std::size_t start, std::size_t count) {
			return {
				prefix[start + count].sum - prefix[start].sum,
				prefix[start + count].squares - prefix[start].squares,
			};
		}

		double normalizedCorrelation(Moments first, Moments second, double dot, std::size_t count) {
			const auto n = static_cast<double>(count);
			// 先减掉均值的影响，再除以两段的能量尺度，录音音量不同也能比较
			const auto firstVariance = first.squares - first.sum * first.sum / n;
			const auto secondVariance = second.squares - second.sum * second.sum / n;
			// 这两个量是去掉均值以后的平方和。任一段几乎没有起伏时，就没有足够的信息判断偏移
			if (!(firstVariance > 1e-12 * n && secondVariance > 1e-12 * n)) {
				return -1.0;
			}
			// dot 是两边对应的采样值相乘再相加。归一化后，分数接近 1 说明波形起伏很像
			const auto score = (dot - first.sum * second.sum / n) /
				std::sqrt(firstVariance * secondVariance);
			return std::isfinite(score) ? std::clamp(score, -1.0, 1.0) : -1.0;
		}

		using detail::Complex;
		using detail::fft;

		std::vector<Complex> crossProducts(const std::vector<float>& first, const std::vector<float>& second) {
			const auto requiredSize = first.size() + second.size() - 1;
			if (requiredSize > std::bit_floor(std::vector<Complex>{}.max_size())) {
				return {};
			}

			// 翻转第一段再卷积，结果下标 first.size() - 1 + offset 就是这个偏移的乘积和
			// 这个 FFT 用 2 的幂次作为长度，所以把需要的长度向上凑齐，空出来的位置补零
			const auto fftSize = std::bit_ceil(requiredSize);
			std::vector<Complex> left(fftSize);
			std::vector<Complex> right(fftSize);
			std::copy(first.rbegin(), first.rend(), left.begin());
			std::copy(second.begin(), second.end(), right.begin());
			// 两段先转到频域，对应位置相乘，再转回去，就能一次得到所有偏移的乘积和
			fft(left, false);
			fft(right, false);
			for (std::size_t i = 0; i < fftSize; i++) {
				left[i] *= right[i];
			}
			fft(left, true);
			return left;
		}

		std::optional<std::int64_t> findCoarseOffset(const std::vector<float>& first,
			const std::vector<float>& second, std::uint32_t rate, double maxSeconds) {
			const auto minimum = minimumOverlapFrames(rate);
			if (first.size() < minimum || second.size() < minimum) {
				return std::nullopt;
			}
			const auto products = crossProducts(first, second);
			if (products.empty()) {
				return std::nullopt;
			}

			const auto firstPrefix = prefixMoments(first);
			const auto secondPrefix = prefixMoments(second);
			// 正负两边都受最大搜索秒数限制，也都要预留 minimum 帧来比较
			const auto earliest = -offsetLimit(maxSeconds, rate, first.size() - minimum);
			const auto latest = offsetLimit(maxSeconds, rate, second.size() - minimum);
			// 卷积结果有一个零偏移的位置，加上带正负号的 offset 就得到数组下标
			const auto zeroIndex = static_cast<std::int64_t>(first.size() - 1);
			std::vector<double> scores;
			scores.reserve(static_cast<std::size_t>(latest - earliest + 1));
			std::int64_t bestOffset = 0;
			double bestScore = -1.0;
			for (auto offset = earliest; offset <= latest; offset++) {
				const auto overlap = overlapAt(first.size(), second.size(), offset);
				const auto score = normalizedCorrelation(
					rangeMoments(firstPrefix, overlap.firstStart, overlap.count),
					rangeMoments(secondPrefix, overlap.secondStart, overlap.count),
					products[static_cast<std::size_t>(zeroIndex + offset)].real(), overlap.count);
				scores.push_back(score);
				if (score > bestScore) {
					bestScore = score;
					bestOffset = offset;
				}
			}

			// 粗查的分数太低就没有可供细查的候选，最终的接受门槛会在细查时再判断
			if (bestScore < 0.25) {
				return std::nullopt;
			}
			// 同一个峰附近允许有相邻高分，离开峰还有同样高的分数，说明偏移有歧义
			const auto peakNeighborhood = std::max<std::int64_t>(2, rate / 100);
			for (auto offset = earliest; offset <= latest; offset++) {
				if (std::abs(offset - bestOffset) > peakNeighborhood &&
					scores[static_cast<std::size_t>(offset - earliest)] >= bestScore - 0.02) {
					return std::nullopt;
				}
			}
			return bestOffset;
		}

		double monoFrame(const AudioBuffer& audio, std::size_t frame) {
			// AudioBuffer 的声道是交错存的，乘声道数才能找到这一帧的第一个采样值
			const auto start = frame * audio.channels;
			double sum = 0.0;
			for (std::uint16_t channel = 0; channel < audio.channels; channel++) {
				sum += audio.samples[start + channel];
			}
			return sum / audio.channels;
		}

		double sampleAt(const AudioBuffer& audio, std::size_t frame, std::uint32_t rate) {
			if (rate == audio.sampleRate) {
				return monoFrame(audio, frame);
			}

			// 比较网格落在原始采样点中间时，用左右两个点算插值
			// 原始位置等于 frame 乘原采样率再除以比较采样率，这里拆出整数下标和小数比例
			const auto phase = std::uint64_t{frame % rate} * audio.sampleRate;
			const auto sourceFrame = frame / rate * audio.sampleRate + static_cast<std::size_t>(phase / rate);
			const auto fraction = static_cast<double>(phase % rate) / rate;
			const auto left = monoFrame(audio, sourceFrame);
			const auto right = monoFrame(audio, std::min(sourceFrame + 1, audio.frameCount() - 1));
			return std::lerp(left, right, fraction);
		}

		double fineScore(const AudioBuffer& first, const AudioBuffer& second, Overlap overlap, std::uint32_t rate) {
			// 在整个重叠区间均匀取点，控制长录音每次细查用的点数
			const auto stride = (overlap.count - 1) / 8192 + 1;
			Moments firstMoments;
			Moments secondMoments;
			double dot = 0.0;
			std::size_t count = 0;
			for (std::size_t i = 0; i < overlap.count; i += stride) {
				const auto a = sampleAt(first, overlap.firstStart + i, rate);
				const auto b = sampleAt(second, overlap.secondStart + i, rate);
				firstMoments.sum += a;
				firstMoments.squares += a * a;
				secondMoments.sum += b;
				secondMoments.squares += b * b;
				dot += a * b;
				count++;
			}
			return normalizedCorrelation(firstMoments, secondMoments, dot, count);
		}

		std::optional<TimeOffset> confirmWindowOffset(const AudioBuffer& first, const AudioBuffer& second,
			std::uint32_t rate, std::int64_t center, double maxSeconds) {
			const auto firstCount = frameCountAtRate(first, rate);
			const auto secondCount = frameCountAtRate(second, rate);
			const auto windowSize = std::max<std::size_t>(16, rate / 2);
			if (firstCount < 2 * windowSize || secondCount < 2 * windowSize) {
				return std::nullopt;
			}

			// 在粗查结果前后五毫秒细查，所有短窗沿用同一组候选偏移
			const auto radius = std::max<std::int64_t>(2, rate / 200);
			const auto earliest = std::max(center - radius, -offsetLimit(maxSeconds, rate, firstCount - windowSize));
			const auto latest = std::min(center + radius, offsetLimit(maxSeconds, rate, secondCount - windowSize));
			if (earliest > latest) {
				return std::nullopt;
			}
			const auto firstStart = std::max<std::int64_t>(0, -earliest);
			const auto firstEnd = std::min(static_cast<std::int64_t>(firstCount),
				static_cast<std::int64_t>(secondCount) - latest);
			if (firstEnd - firstStart < static_cast<std::int64_t>(2 * windowSize)) {
				return std::nullopt;
			}
			const auto length = static_cast<std::size_t>(firstEnd - firstStart);
			const auto windows = std::min<std::size_t>(8, length / windowSize);
			const auto span = static_cast<std::size_t>(latest - earliest);
			std::vector<float> left(windowSize);
			std::vector<float> right(windowSize + span);
			std::vector<std::int64_t> matches;

			// 至多取八个互不重叠的半秒窗，每个有声窗只保留一个最强偏移
			for (std::size_t window = 0; window < windows; window++) {
				const auto start = firstStart +
					static_cast<std::int64_t>((length - windowSize) * window / (windows - 1));
				for (std::size_t sample = 0; sample < left.size(); sample++) {
					left[sample] = static_cast<float>(sampleAt(first, static_cast<std::size_t>(start) + sample, rate));
				}
				for (std::size_t sample = 0; sample < right.size(); sample++) {
					right[sample] = static_cast<float>(sampleAt(second,
						static_cast<std::size_t>(start + earliest) + sample, rate));
				}

				const auto firstPrefix = prefixMoments(left);
				const auto firstMoments = firstPrefix.back();
				const auto activePower = 0.00001 * static_cast<double>(windowSize);
				if (firstMoments.squares - firstMoments.sum * firstMoments.sum / windowSize < activePower) {
					continue;
				}
				const auto secondPrefix = prefixMoments(right);
				const auto products = crossProducts(left, right);
				double bestScore = minimumCorrelation;
				std::optional<std::size_t> best;
				for (std::size_t step = 0; step <= span; step++) {
					const auto secondMoments = rangeMoments(secondPrefix, step, windowSize);
					if (secondMoments.squares - secondMoments.sum * secondMoments.sum / windowSize < activePower) {
						continue;
					}
					const auto score = normalizedCorrelation(firstMoments, secondMoments,
						products[windowSize - 1 + step].real(), windowSize);
					if (score >= bestScore) {
						bestScore = score;
						best = step;
					}
				}
				if (best) {
					matches.push_back(earliest + static_cast<std::int64_t>(*best));
				}
			}

			// 两个窗以上要把偏移定位在半毫秒以内，票数相同的两个独立峰仍按无法确认处理
			std::ranges::sort(matches);
			const auto agreement = std::max<std::int64_t>(2, rate / 2000);
			std::size_t bestStart = 0;
			std::size_t bestCount = 0;
			bool ambiguous = false;
			for (std::size_t start = 0; start < matches.size(); start++) {
				auto end = start;
				while (end < matches.size() && matches[end] - matches[start] <= agreement) {
					end++;
				}
				const auto count = end - start;
				if (count > bestCount) {
					bestStart = start;
					bestCount = count;
					ambiguous = false;
				} else if (count == bestCount && start >= bestStart + bestCount) {
					ambiguous = true;
				}
			}
			if (bestCount < 2 || ambiguous) {
				return std::nullopt;
			}
			const auto offset = matches[bestStart + bestCount / 2];
			const auto overlap = overlapAt(firstCount, secondCount, offset);
			return TimeOffset{offset, rate, fineScore(first, second, overlap, rate),
				static_cast<double>(overlap.count) / rate, bestCount};
		}
	}

	double TimeOffset::seconds() const noexcept {
		return static_cast<double>(frames) / sampleRate;
	}

	std::optional<TimeOffset> estimateTimeOffset(
		const AudioBuffer& first, const AudioBuffer& second, double maxOffsetSeconds) {
		if (!hasCompleteFrames(first) || !hasCompleteFrames(second) ||
			!std::isfinite(maxOffsetSeconds) || maxOffsetSeconds < 0.0) {
			return std::nullopt;
		}

		// 先用两段都能提供的低采样率做粗查，得到的是低采样率下的偏移帧数
		const auto coarseRate = std::min({first.sampleRate, second.sampleRate, coarseSampleRate});
		const auto coarseOffset = findCoarseOffset(makeAnalysisTrack(first, coarseRate),
			makeAnalysisTrack(second, coarseRate), coarseRate, maxOffsetSeconds);
		if (!coarseOffset) {
			return std::nullopt;
		}

		// 把粗查峰换算到较密的时间网格，在它两边各一个粗采样点的范围内细查
		const auto rate = std::min({first.sampleRate, second.sampleRate, maxFineSampleRate});
		const auto firstCount = frameCountAtRate(first, rate);
		const auto secondCount = frameCountAtRate(second, rate);
		const auto minimum = minimumOverlapFrames(rate);
		if (firstCount < minimum || secondCount < minimum) {
			return std::nullopt;
		}
		// 同一个时间差用不同采样率表示，帧数会变。比如 2000 Hz 下的 200 帧，换到 44100 Hz 就是 4410 帧
		const auto center = static_cast<std::int64_t>(std::llround(static_cast<double>(*coarseOffset) * rate / coarseRate));
		const auto radius = std::int64_t{rate / coarseRate} + 1;
		const auto earliest = std::max(center - radius, -offsetLimit(maxOffsetSeconds, rate, firstCount - minimum));
		const auto latest = std::min(center + radius, offsetLimit(maxOffsetSeconds, rate, secondCount - minimum));

		// 从粗查峰附近逐个试偏移，记下得分最高的帧数及其对应的重叠时长
		TimeOffset best{0, rate, -1.0, 0.0};
		for (auto offset = earliest; offset <= latest; offset++) {
			const auto overlap = overlapAt(firstCount, secondCount, offset);
			const auto score = fineScore(first, second, overlap, rate);
			if (score > best.correlation) {
				best = {offset, rate, score, static_cast<double>(overlap.count) / rate};
			}
		}
		if (best.correlation < minimumCorrelation) {
			return confirmWindowOffset(first, second, rate, center, maxOffsetSeconds);
		}
		return best;
	}
}
