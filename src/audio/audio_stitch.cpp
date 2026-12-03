#include "soundquilt/audio/audio_stitch.hpp"

#include "soundquilt/audio/audio_quality.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <utility>

namespace soundquilt {
	std::vector<std::optional<double>> alignRecordings(
		std::span<const AudioBuffer> recordings, double maxOffsetSeconds) {
		std::vector<std::optional<double>> starts(recordings.size());
		if (starts.empty() || !std::isfinite(maxOffsetSeconds) || maxOffsetSeconds < 0) {
			return starts;
		}
		// 先把第一轨放在第 0 秒，其他轨要找到和已定位轨道的匹配才能接上
		starts[0] = 0.0;

		struct Match {
			std::size_t first;
			std::size_t second;
			double delay;
			double strength;
		};
		std::vector<Match> matches;
		for (std::size_t first = 0; first < recordings.size(); first++) {
			for (auto second = first + 1; second < recordings.size(); second++) {
				const auto offset = estimateTimeOffset(recordings[first], recordings[second], maxOffsetSeconds);
				if (offset) {
					// 重叠不足 1 秒时按重叠时长降低匹配权重，减少很短的相似片段抢先定位的机会
					matches.push_back({first, second, offset->seconds(),
						offset->correlation * std::min(1.0, offset->overlapSeconds)});
				}
			}
		}

		// 从第一份录音往外接，每次挑一条最可信而且能接到新录音的匹配
		std::ranges::stable_sort(matches, [](const Match& left, const Match& right) {
			return left.strength > right.strength;
		});
		for (;;) {
			const auto next = std::ranges::find_if(matches, [&](const Match& match) {
				return starts[match.first].has_value() != starts[match.second].has_value();
			});
			if (next == matches.end()) {
				break;
			}

			// 同一个声音在第二份里晚出现，第二份录音的起点就往前挪
			if (starts[next->first]) {
				starts[next->second] = *starts[next->first] - next->delay;
			} else {
				starts[next->first] = *starts[next->second] + next->delay;
			}
		}
		return starts;
	}

	namespace {
		constexpr double selectionSeconds = 0.25;
		constexpr double switchCost = 12.0;

		struct Track {
			const AudioBuffer* original = nullptr;
			AudioBuffer converted;
			std::size_t start = 0;
			std::vector<SegmentQuality> quality;
			std::optional<double> typicalDbfs;
			double gain = 1.0;
			bool trimmedStart = false;
			bool trimmedEnd = false;

			// 采样率和声道数已经一致时直接用原录音，需要转换时才用新缓冲区
			const AudioBuffer& audio() const {
				return converted.samples.empty() ? *original : converted;
			}
			std::size_t end() const {
				return start + audio().frameCount();
			}
		};

		double frameSample(const AudioBuffer& audio, std::size_t frame, std::size_t channel, bool downmix) {
			const auto* samples = audio.samples.data() + frame * audio.channels;
			if (!downmix) {
				return samples[channel];
			}
			double sum = 0.0;
			for (std::size_t index = 0; index < audio.channels; index++) {
				sum += samples[index];
			}
			return sum / audio.channels;
		}

		AudioBuffer convertTrack(const AudioBuffer& input, std::uint32_t rate, std::uint16_t channels,
			std::size_t frames, StitchRange range) {
			AudioBuffer result{rate, channels, std::vector<float>(frames * channels)};
			const auto downmix = channels != input.channels;
			const auto last = range.endFrame - range.firstFrame - 1;

			// 换采样率时按时间找前后两个原始帧，再用线性插值
			for (std::size_t frame = 0; frame < frames; frame++) {
				const auto position = std::min(static_cast<double>(last),
					static_cast<double>(frame) * input.sampleRate / rate);
				const auto left = static_cast<std::size_t>(position);
				const auto right = std::min(left + 1, last);
				for (std::size_t channel = 0; channel < channels; channel++) {
					result.samples[frame * channels + channel] = static_cast<float>(std::lerp(
						frameSample(input, range.firstFrame + left, channel, downmix),
						frameSample(input, range.firstFrame + right, channel, downmix),
						position - static_cast<double>(left)));
				}
			}
			return result;
		}

		double median(std::vector<double>& values) {
			std::ranges::sort(values);
			return std::midpoint(values[(values.size() - 1) / 2], values[values.size() / 2]);
		}

		std::vector<StitchSection> chooseSections(std::span<const Track> tracks, std::size_t totalFrames,
			std::size_t blockFrames) {
			// 轨道编号到 tracks.size() - 1 为止，多留一个编号表示没有录音覆盖
			const auto gap = tracks.size();
			const auto unreachable = -std::numeric_limits<double>::infinity();
			// 按固定时长切块，再加上每轨的起点和终点，这样每轨对每一块要么完整覆盖，要么完全不覆盖
			std::vector<std::size_t> boundaries{0, totalFrames};
			for (const auto& track : tracks) {
				boundaries.push_back(track.start);
				boundaries.push_back(track.end());
			}
			for (auto frame = blockFrames; frame < totalFrames; frame += blockFrames) {
				boundaries.push_back(frame);
			}
			std::ranges::sort(boundaries);
			boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());

			const auto blocks = boundaries.size() - 1;
			std::vector<std::vector<std::size_t>> predecessor(blocks, std::vector<std::size_t>(gap + 1, gap));
			// previous[source] 记录上一块选这条轨道时的最高累计分，开始时当作前面是空白
			std::vector<double> previous(gap + 1, unreachable);
			std::vector<double> current(gap + 1);
			previous[gap] = 0.0;

			// 每段试一遍可用录音，累计质量得分，换录音就扣一次切换分
			for (std::size_t block = 0; block < blocks; block++) {
				const auto start = boundaries[block];
				const auto end = boundaries[block + 1];
				// 被轨道边界切短的块按实际长度计分，避免一小截和完整一块拿到同样多的分
				const auto weight = static_cast<double>(end - start) / static_cast<double>(blockFrames);
				std::ranges::fill(current, unreachable);
				bool covered = false;
				for (std::size_t source = 0; source < gap; source++) {
					const auto& track = tracks[source];
					if (track.start > start || track.end() < end) {
						continue;
					}
					covered = true;
					// 先把块的中点换算成轨道内的帧，再用它找到这条轨自己的质量评分
					const auto qualityIndex = (start - track.start + (end - start) / 2) / blockFrames;
					const auto score = track.quality[qualityIndex].score * weight;
					for (std::size_t old = 0; old <= gap; old++) {
						const auto penalty = old == source || old == gap ? 0.0 : switchCost;
						const auto candidate = previous[old] + score - penalty;
						if (candidate > current[source]) {
							current[source] = candidate;
							predecessor[block][source] = old;
						}
					}
				}
				if (!covered) {
					const auto best = std::ranges::max_element(previous);
					current[gap] = *best;
					predecessor[block][gap] = static_cast<std::size_t>(best - previous.begin());
				}
				previous.swap(current);
			}

			// 从末尾最高分往回找，拿到整条录音的选段结果
			std::vector<std::size_t> sources(blocks);
			auto best = static_cast<std::size_t>(std::ranges::max_element(previous) - previous.begin());
			for (auto block = blocks; block > 0; block--) {
				sources[block - 1] = best;
				best = predecessor[block - 1][best];
			}

			// 连续几块都来自同一轨时合并成一段，连续的空白也一样合并
			std::vector<StitchSection> sections;
			for (std::size_t block = 0; block < blocks; block++) {
				const auto source = sources[block] == gap ? std::nullopt : std::optional{sources[block]};
				const auto length = boundaries[block + 1] - boundaries[block];
				if (!sections.empty() && sections.back().source == source) {
					sections.back().frameCount += length;
				} else {
					sections.push_back({boundaries[block], length, source});
				}
			}
			return sections;
		}

		double gainedSample(const Track& track, std::size_t frame, std::size_t channel) {
			const auto& audio = track.audio();
			return audio.samples[(frame - track.start) * audio.channels + channel] * track.gain;
		}

		void render(StitchResult& result, std::span<const Track> tracks) {
			auto& audio = result.audio;
			const auto channels = static_cast<std::size_t>(audio.channels);
			for (const auto& section : result.sections) {
				// 输出缓冲区一开始全是 0，没有来源的这段留作静音
				if (!section.source) {
					continue;
				}
				const auto& track = tracks[*section.source];
				for (std::size_t frame = section.startFrame; frame < section.startFrame + section.frameCount; frame++) {
					for (std::size_t channel = 0; channel < channels; channel++) {
						audio.samples[frame * channels + channel] = static_cast<float>(gainedSample(track, frame, channel));
					}
				}
			}

			// 两段都覆盖切换点附近时才做约二十毫秒的交叉淡化
			const auto halfFade = static_cast<std::size_t>(audio.sampleRate / 100);
			for (std::size_t index = 1; index < result.sections.size(); index++) {
				const auto& before = result.sections[index - 1];
				const auto& after = result.sections[index];
				if (!before.source || !after.source) {
					continue;
				}
				const auto& left = tracks[*before.source];
				const auto& right = tracks[*after.source];
				const auto boundary = after.startFrame;
				if (left.end() == boundary && right.start == boundary && (left.trimmedEnd || right.trimmedStart)) {
					// 裁剪后的两轨紧挨着，接缝两边各做几毫秒淡入淡出，避免突然跳变
					const auto frames = std::min({halfFade / 2, before.frameCount / 2, after.frameCount / 2});
					for (std::size_t i = 0; i < frames; i++) {
						const auto gain = static_cast<float>(i) / static_cast<float>(frames);
						for (std::size_t channel = 0; channel < channels; channel++) {
							audio.samples[(boundary - 1 - i) * channels + channel] *= gain;
							audio.samples[(boundary + i) * channels + channel] *= gain;
						}
					}
					continue;
				}
				// 淡化只能用两轨都有样本的重叠部分，两侧也各自最多占相邻片段的一半
				const auto start = std::max({left.start, right.start, boundary - std::min(halfFade, before.frameCount / 2)});
				const auto end = std::min({left.end(), right.end(), boundary + std::min(halfFade, after.frameCount / 2)});
				if (start >= end || start > boundary || end < boundary) {
					continue;
				}
				for (auto frame = start; frame < end; frame++) {
					// mix 是新轨的比例，越往后新轨越响，旧轨同时变轻
					const auto mix = static_cast<double>(frame - start + 1) / static_cast<double>(end - start + 1);
					for (std::size_t channel = 0; channel < channels; channel++) {
						audio.samples[frame * channels + channel] = static_cast<float>(std::lerp(
							gainedSample(left, frame, channel), gainedSample(right, frame, channel), mix));
					}
				}
			}

			// 响度匹配如果让峰值超出满幅，就对整个结果统一缩小
			float peak = 1.0f;
			for (const auto sample : audio.samples) {
				peak = std::max(peak, std::abs(sample));
			}
			if (peak > 1.0f) {
				for (auto& sample : audio.samples) {
					sample /= peak;
				}
			}
		}
	}

	std::optional<StitchResult> stitchAligned(
		std::span<const AudioBuffer> recordings, std::span<const double> startSeconds,
		std::span<const StitchRange> ranges) {
		if (recordings.empty() || recordings.size() != startSeconds.size() ||
			(!ranges.empty() && ranges.size() != recordings.size()) ||
			!std::ranges::all_of(startSeconds, [](double value) { return std::isfinite(value); })) {
			return std::nullopt;
		}
		for (const auto& audio : recordings) {
			if (audio.sampleRate == 0 || audio.channels == 0 || audio.samples.empty() ||
				audio.samples.size() % audio.channels != 0 ||
				!std::ranges::all_of(audio.samples, [](float sample) { return std::abs(sample) <= 1.0f; })) {
				return std::nullopt;
			}
		}

		// 输出跟随第一轨的采样率，输入的声道数不一致时统一转成单声道
		const auto rate = recordings.front().sampleRate;
		auto channels = recordings.front().channels;
		if (!std::ranges::all_of(recordings, [channels](const AudioBuffer& audio) { return audio.channels == channels; })) {
			channels = 1;
		}
		const auto bytesPerFrame = std::uint32_t{channels} * 2;
		constexpr auto maxRiffSize = std::numeric_limits<std::uint32_t>::max();
		if (bytesPerFrame > std::numeric_limits<std::uint16_t>::max() ||
			std::uint64_t{rate} * bytesPerFrame > maxRiffSize) {
			return std::nullopt;
		}
		// 输出帧数既要能写进 RIFF 的长度字段，也要能放进采样缓冲区
		const auto frameLimit = std::min<std::size_t>((maxRiffSize - 36) / bytesPerFrame,
			std::vector<float>{}.max_size() / channels);
		std::vector<double> trimmedStarts;
		if (!ranges.empty()) {
			trimmedStarts.reserve(recordings.size());
			for (std::size_t i = 0; i < recordings.size(); i++) {
				const auto range = ranges[i];
				if (range.firstFrame >= range.endFrame || range.endFrame > recordings[i].frameCount()) {
					return std::nullopt;
				}
				// 波形图仍显示原轨的起点，成品从实际保留下来的第一帧开始
				trimmedStarts.push_back(startSeconds[i] + static_cast<double>(range.firstFrame) / recordings[i].sampleRate);
			}
			startSeconds = trimmedStarts;
		}
		const auto timelineStart = *std::ranges::min_element(startSeconds);
		const auto blockFrames = std::max<std::size_t>(1, static_cast<std::size_t>(std::round(rate * selectionSeconds)));

		std::vector<Track> tracks(recordings.size());
		std::size_t totalFrames = 0;
		std::vector<double> typicalLevels;
		for (std::size_t index = 0; index < recordings.size(); index++) {
			const auto& input = recordings[index];
			auto& track = tracks[index];
			const auto range = ranges.empty() ? StitchRange{0, input.frameCount()} : ranges[index];
			// 用最早的录音作为输出第 0 帧，把每轨的起始秒数换算成相对它的帧数
			const auto start = std::round((startSeconds[index] - timelineStart) * rate);
			const auto length = std::max(1.0,
				std::round(static_cast<double>(range.endFrame - range.firstFrame) * rate / input.sampleRate));
			if (start > static_cast<double>(frameLimit) || length > static_cast<double>(frameLimit) - start) {
				return std::nullopt;
			}

			track.original = &input;
			track.start = static_cast<std::size_t>(start);
			track.trimmedStart = range.firstFrame != 0;
			track.trimmedEnd = range.endFrame != input.frameCount();
			if (input.sampleRate != rate || input.channels != channels || track.trimmedStart || track.trimmedEnd) {
				track.converted = convertTrack(input, rate, channels, static_cast<std::size_t>(length), range);
			}
			totalFrames = std::max(totalFrames, track.end());
			auto quality = analyzeAudioQuality(track.audio(), selectionSeconds);
			if (!quality) {
				return std::nullopt;
			}
			track.quality = std::move(*quality);

			std::vector<double> cleanLevels;
			for (const auto& part : track.quality) {
				if (!part.quiet && !part.clipping && !part.noisy) {
					cleanLevels.push_back(part.rmsDbfs);
				}
			}
			if (!cleanLevels.empty()) {
				// 去掉过静、削波和噪声片段后取中位数，避免个别特别响或特别轻的片段拉偏结果
				track.typicalDbfs = median(cleanLevels);
				typicalLevels.push_back(*track.typicalDbfs);
			}
		}

		// 用干净片段的典型电平做匹配，每份录音最多增减六分贝
		if (!typicalLevels.empty()) {
			const auto target = median(typicalLevels);
			for (auto& track : tracks) {
				if (track.typicalDbfs) {
					track.gain = std::pow(10.0, std::clamp(target - *track.typicalDbfs, -6.0, 6.0) / 20.0);
				}
			}
		}

		StitchResult result{{rate, channels, std::vector<float>(totalFrames * channels)}, timelineStart,
			chooseSections(tracks, totalFrames, blockFrames)};
		render(result, tracks);
		return result;
	}
}
