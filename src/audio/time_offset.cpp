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

		std::vector<Complex> crossProducts(const std::vector<float>& first, const std::vector<float>& second,
			bool phaseOnly = false) {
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
				if (phaseOnly) {
					left[i] /= std::max(1e-12, std::abs(left[i]));
				}
			}
			fft(left, true);
			return left;
		}

		// 补充候选只用于长交集。削波会令整段能量差悬殊，先用相位归一化找峰，
		// 再经原采样率的独立短窗核实，不将无条件最大值当作定位结果。
		std::optional<std::int64_t> phaseCandidate(const std::vector<float>& a,
			const std::vector<float>& b, std::uint32_t rate, double limit) {
			if (a.size() < rate || b.size() < rate) return std::nullopt;
			const auto products = crossProducts(a, b, true);
			if (products.empty()) return std::nullopt;
			const auto begin = -offsetLimit(limit, rate, a.size() - rate);
			const auto end = offsetLimit(limit, rate, b.size() - rate);
			const auto peak = [&](std::int64_t offset) {
				return products[static_cast<std::size_t>(static_cast<std::int64_t>(a.size() - 1) + offset)].real();
			};
			auto best = begin;
			for (auto i = begin; i <= end; ++i) {
				if (peak(i) > peak(best)) best = i;
			}
			if (peak(best) < 0.10) return std::nullopt;
			for (auto i = begin; i <= end; ++i) {
				if (std::abs(i - best) > rate / 100 && peak(i) >= 0.75 * peak(best)) return std::nullopt;
			}
			return best;
		}

		std::optional<std::int64_t> findCoarseOffset(const std::vector<float>& first,
			const std::vector<float>& second, std::uint32_t rate, double maxSeconds, bool& repeated) {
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
					repeated = bestScore >= 0.85;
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

		struct Landmark {
			double frame;
			double lag;
		};

		// 用分散的 0.4 秒窗找局部时差。只有孤立且有足够能量的峰才能作为锚点。
		std::optional<std::int64_t> localPeak(const std::vector<float>& a, const std::vector<float>& b,
			std::uint32_t rate, double threshold) {
			if (b.size() < a.size()) return std::nullopt;
			const auto energy = prefixMoments(a).back();
			if (energy.squares < a.size() * 1e-5) return std::nullopt;
			const auto product = crossProducts(a, b);
			if (product.empty()) return std::nullopt;
			const auto prefix = prefixMoments(b);
			std::vector<double> scores(b.size() - a.size() + 1);
			std::size_t best = 0;
			for (std::size_t k = 0; k < scores.size(); ++k) {
				const auto m = rangeMoments(prefix, k, a.size());
				scores[k] = m.squares < a.size() * 1e-5 ? -1. :
					normalizedCorrelation(energy, m, product[k + a.size() - 1].real(), a.size());
				if (scores[k] > scores[best]) best = k;
			}
			if (scores[best] < threshold) return std::nullopt;
			for (std::size_t k = 0; k < scores.size(); ++k) {
				if (std::abs(static_cast<double>(k) - best) > rate / 100 &&
					scores[k] > scores[best] - 0.06) return std::nullopt;
			}
			return static_cast<std::int64_t>(best);
		}

		// 两台录音机标称采样率相同，实际采样速度也可能略有不同。先分窗
		// 匹配，再以相距足够远的两个锚点提出直线，用一致的锚点重新拟合。
		std::optional<TimeOffset> estimateDrift(const AudioBuffer& a, const AudioBuffer& b,
			const std::vector<float>& x, const std::vector<float>& y, double limit, std::uint32_t rate) {
			constexpr auto coarse = coarseSampleRate;
			constexpr auto span = coarse * 2 / 5;
			constexpr auto maxSlope = 0.0003;
			if (limit <= 0 || rate < 8000 || std::min(x.size(), y.size()) < 12 * coarse) return std::nullopt;
			const auto n = static_cast<std::int64_t>(x.size());
			const auto m = static_cast<std::int64_t>(y.size());
			const auto search = offsetLimit(std::min(limit, 30.0), coarse, std::max(n, m));
			std::vector<Landmark> points;
			// 各锚点仅使用局部搜索区，避免构建整段录音的高采样率互相关数组。
			const auto fineSpan = rate * 2 / 5;
			const auto fineRadius = static_cast<std::int64_t>(rate / 500);
			const auto fineCount = static_cast<std::int64_t>(frameCountAtRate(b, rate));
			const auto samples = [&](const AudioBuffer& audio, std::int64_t start, std::size_t count) {
				std::vector<float> z(count);
				for (std::size_t i = 0; i < count; ++i)
					z[i] = static_cast<float>(sampleAt(audio, static_cast<std::size_t>(start) + i, rate));
				return z;
			};
			const auto stop = std::min(n, m + search) - span;
			for (int i = 0; i < 16; ++i) {
				const auto start = stop * (2 * i + 1) / 32;
				const auto bound = search + static_cast<std::int64_t>(start * maxSlope) + 1;
				const auto left = std::max<std::int64_t>(0, start - bound);
				const auto right = std::min<std::int64_t>(m, start + span + bound);
				if (right - left < span) continue;
				const auto coarseLag = localPeak({x.begin() + start, x.begin() + start + span},
					{y.begin() + left, y.begin() + right}, coarse, 0.58);
				if (!coarseLag) continue;
				const auto f = start * rate / coarse;
				const auto predicted = (left + *coarseLag) * rate / coarse;
				const auto lo = std::max<std::int64_t>(0, predicted - fineRadius);
				const auto hi = std::min(fineCount, predicted + fineSpan + fineRadius);
				if (hi - lo < fineSpan) continue;
				const auto fine = localPeak(samples(a, f, fineSpan), samples(b, lo, hi - lo), rate, 0.58);
				if (fine) points.push_back({f + fineSpan * 0.5, static_cast<double>(lo + *fine - f)});
			}
			if (points.size() < 5) return std::nullopt;
			const double tolerance = std::max(1.5, rate * 0.00009);
			const double minSpan = std::min(n, m) * (0.4 * rate / coarse);
			std::vector<Landmark> best;
			for (auto p : points) for (auto q : points) {
				if (q.frame - p.frame < minSpan) continue;
				const auto slope = (q.lag - p.lag) / (q.frame - p.frame);
				if (std::abs(slope) > maxSlope) continue;
				std::vector<Landmark> inliers;
				for (auto r : points) {
					if (std::abs(r.lag - p.lag - slope * (r.frame - p.frame)) <= tolerance)
						inliers.push_back(r);
				}
				if (inliers.size() > best.size()) best = std::move(inliers);
			}
			if (best.size() < 5 || best.size() * 3 < points.size() * 2) return std::nullopt;
			double sx = 0., sy = 0., xx = 0., xy = 0.;
			for (auto p : best) {
				sx += p.frame; sy += p.lag; xx += p.frame * p.frame; xy += p.frame * p.lag;
			}
			const auto slope = (xy - sx * sy / best.size()) / (xx - sx * sx / best.size());
			const auto intercept = std::llround((sy - slope * sx) / best.size());
			if (std::abs(slope) > maxSlope || std::abs(slope) * (best.back().frame - best.front().frame) < 2.5 ||
				std::abs(intercept) > limit * rate) return std::nullopt;
			// 在整段上重新取点验证，避免只依赖参与拟合的局部样本。
			const auto count = frameCountAtRate(a, rate);
			Moments u, v;
			double dot = 0.;
			std::size_t used = 0;
			for (std::size_t j = 0; j < count; j += count / 16384 + 1) {
				const double position = intercept + (1. + slope) * j;
				if (position < 0. || position >= fineCount - 1) continue;
				const auto k = static_cast<std::size_t>(position);
				const auto l = sampleAt(a, j, rate);
				const auto r = std::lerp(sampleAt(b, k, rate), sampleAt(b, k + 1, rate), position - k);
				u.sum += l; u.squares += l * l; v.sum += r; v.squares += r * r;
				dot += l * r; ++used;
			}
			if (used < 256) return std::nullopt;
			const auto score = normalizedCorrelation(u, v, dot, used);
			if (score < minimumCorrelation) return std::nullopt;
			const auto end = std::min(static_cast<double>(count), (fineCount - intercept) / (1. + slope));
			const auto begin = std::max(0., -intercept / (1. + slope));
			return TimeOffset{intercept, rate, score, (end - begin) / rate, best.size(), slope * 1e6};
		}

		std::optional<TimeOffset> confirmWindowOffset(const AudioBuffer& first, const AudioBuffer& second,
			std::uint32_t rate, std::int64_t center, double maxSeconds, bool phaseHint = false) {
			const auto firstCount = frameCountAtRate(first, rate);
			const auto secondCount = frameCountAtRate(second, rate);
			const auto windowSize = std::max<std::size_t>(16, rate / (phaseHint ? 4 : 2));
			if (firstCount < 2 * windowSize || secondCount < 2 * windowSize) {
				return std::nullopt;
			}

			// 在粗查结果前后五毫秒细查，所有短窗沿用同一组候选偏移
			const auto radius = std::max<std::int64_t>(2, rate / (phaseHint ? 1000 : 200));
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
			const auto windows = std::min<std::size_t>(phaseHint ? 12 : 8, length / windowSize);
			const auto span = static_cast<std::size_t>(latest - earliest);
			std::vector<float> left(windowSize);
			std::vector<float> right(windowSize + span);
			std::vector<std::int64_t> matches;

			// 相位峰候选用至多十二个 250 ms 短窗，普通候选用至多八个半秒窗。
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
			if (bestCount < (phaseHint ? 3u : 2u) || ambiguous) {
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
		const auto a = makeAnalysisTrack(first, coarseRate);
		const auto b = makeAnalysisTrack(second, coarseRate);
		const auto rate = std::min({first.sampleRate, second.sampleRate, maxFineSampleRate});
		if (auto drift = estimateDrift(first, second, a, b, maxOffsetSeconds, rate)) return drift;
		bool repeated = false;
		const auto coarseOffset = findCoarseOffset(a, b, coarseRate, maxOffsetSeconds, repeated);
		if (repeated) return std::nullopt;
		const auto fallback = [&]() -> std::optional<TimeOffset> {
			if (const auto alt = phaseCandidate(a, b, coarseRate, maxOffsetSeconds)) {
				const auto pos = std::llround(static_cast<double>(*alt) * rate / coarseRate);
				return confirmWindowOffset(first, second, rate, pos, maxOffsetSeconds, true);
			}
			return std::nullopt;
		};
		const auto shared = coarseOffset ? overlapAt(a.size(), b.size(), *coarseOffset).count : 0;
		if (!coarseOffset || shared < std::min(a.size(), b.size()) / 2) {
			if (const auto match = fallback(); match && match->overlapSeconds * coarseRate > shared) return match;
		}
		if (!coarseOffset) {
			return std::nullopt;
		}

		// 把粗查峰换算到较密的时间网格，在它两边各一个粗采样点的范围内细查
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
			const auto confirmation = confirmWindowOffset(first, second, rate, center, maxOffsetSeconds);
			if (confirmation || shared < std::min(a.size(), b.size()) / 2) return confirmation;
			return fallback();
		}
		return best;
	}
}
