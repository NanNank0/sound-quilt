#pragma once

#include "soundquilt/audio/audio_buffer.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace soundquilt {
	inline constexpr double defaultMaxTimeOffsetSeconds = 10.0;

	struct TimeOffset {
		std::int64_t frames;		// 第二段里同一声音出现得更晚时，偏移为正
		std::uint32_t sampleRate;	// frames 所用的时间网格，最高 48000 Hz
		double correlation;		// 重叠区域的归一化互相关，越接近 1 越相似
		double overlapSeconds;		// 这个偏移下，两段录音重合了多久

		std::size_t supportingWindows = 0; // 整段细查未通过时，由多少个短窗共同确认

		double seconds() const noexcept;
	};

	// 比较第一段的第 i 帧和第二段的第 i + frames 帧
	// 两边至少要有 0.25 秒的重叠，找不到可靠的单一偏移时返回 nullopt
	std::optional<TimeOffset> estimateTimeOffset(
		const AudioBuffer& first, const AudioBuffer& second, double maxOffsetSeconds = defaultMaxTimeOffsetSeconds);
}
