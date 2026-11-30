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
	};

	struct StitchResult {
		AudioBuffer audio;
		// 成品的第 0 帧在原时间轴上的位置，可能是负数
		double timelineStartSeconds;
		std::vector<StitchSection> sections;
	};

	// 以第一份录音为时间零点，无法连到第一份的轨道保留空值
	std::vector<std::optional<double>> alignRecordings(
		std::span<const AudioBuffer> recordings, double maxOffsetSeconds = defaultMaxTimeOffsetSeconds);

	// 已知起始时间也可以直接拼接，输出从最早的录音开始
	std::optional<StitchResult> stitchAligned(
		std::span<const AudioBuffer> recordings, std::span<const double> startSeconds);
}
