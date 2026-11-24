#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace soundquilt {
	struct AudioBuffer {
		std::uint32_t sampleRate = 0;
		std::uint16_t channels = 0;
		std::vector<float> samples;					// 降噪、互相关、混音、FFT使用浮点数方便一点

		std::size_t frameCount() const noexcept;
		double durationSeconds() const noexcept;
	};
}