#pragma once

#include "soundquilt/audio/audio_buffer.hpp"
#include "soundquilt/audio/time_offset.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace soundquilt {
	struct StitchSection {
		// 从成品的第 0 帧开始数，和录音在原时间轴上的秒数是两回事
		std::size_t startFrame;
		std::size_t frameCount;
		// 有值时是原始 recordings 里的下标，从 0 开始
		std::optional<std::size_t> source; // 空值表示这段时间没有录音覆盖
		// 主选段对应的源文件本地秒数，右端不含。增益包含全局峰值补偿。
		double sourceStartSeconds = 0.0, sourceEndSeconds = 0.0, gain = 0.0;
		// 以下均为成品时间，0/0 表示此端没有淡化。交叉淡化会跨越选段边界。
		double fadeInStartSeconds = 0.0, fadeInEndSeconds = 0.0;
		double fadeOutStartSeconds = 0.0, fadeOutEndSeconds = 0.0;
		double driftPpm = 0.0;
	};

	struct StitchResult {
		AudioBuffer audio;
		// 成品的第 0 帧在原时间轴上的位置，可能是负数
		double timelineStartSeconds;
		std::vector<StitchSection> sections;
	};

	struct StitchRange {
		std::size_t firstFrame;
		std::size_t endFrame; // 右端点不包含在保留范围内
	};

	struct OrderedStitchPlan {
		std::vector<double> startSeconds; // 原录音第 0 帧在时间轴上的位置
		std::vector<StitchRange> ranges;
		std::size_t matchedBoundaries = 0;
		std::size_t conflictingBoundaries = 0;
	};

	struct AlignmentPlan {
		std::vector<std::optional<double>> positions;
		std::vector<double> driftPpm;
	};

	// 第 i 轨本地时间 = (参考时间 - positions[i]) × (1 + driftPpm[i] / 1e6)。
	AlignmentPlan planAlignment(std::span<const AudioBuffer> recordings,
		double maxOffsetSeconds = defaultMaxTimeOffsetSeconds);

	// 以第一份录音为时间零点，无法连到第一份的轨道保留空值
	std::vector<std::optional<double>> alignRecordings(
		std::span<const AudioBuffer> recordings, double maxOffsetSeconds = defaultMaxTimeOffsetSeconds);

	// 按列表顺序接续，匹配可靠时裁掉接缝处的重复录音
	std::optional<OrderedStitchPlan> planOrderedStitch(std::span<const AudioBuffer> recordings);

	// 已知起始时间也可以直接拼接。输出从最早的录音开始，采用全部输入中的最高采样率。
	std::optional<StitchResult> stitchAligned(
		std::span<const AudioBuffer> recordings, std::span<const double> startSeconds,
		std::span<const StitchRange> ranges = {}, std::span<const double> driftPpm = {});
}
