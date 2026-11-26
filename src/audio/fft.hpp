#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <vector>

namespace soundquilt::detail {
	// 调用方先补齐到 2 的幂，时间对齐和质量分析都用同一套 FFT
	using Complex = std::complex<double>;

	inline void fft(std::vector<Complex>& values, bool inverse) {
		const auto size = values.size();
		// 先把下标按二进制位反转，后面逐层合并相邻的小变换
		for (std::size_t i = 1, reversed = 0; i < size; i++) {
			std::size_t bit = size >> 1;
			while (reversed & bit) {
				reversed ^= bit;
				bit >>= 1;
			}
			reversed ^= bit;
			if (i < reversed) {
				std::swap(values[i], values[reversed]);
			}
		}

		// 每次把前一层的两个小结果合起来，块长依次是 2、4、8，直到合成整段
		for (std::size_t length = 2; length <= size; length *= 2) {
			const auto half = length / 2;
			const auto angle = (inverse ? 2.0 : -2.0) * std::numbers::pi / static_cast<double>(length);
			const Complex rotation(std::cos(angle), std::sin(angle));
			for (std::size_t start = 0; start < size; start += length) {
				Complex factor(1.0, 0.0);
				for (std::size_t i = 0; i < half; i++) {
					const auto even = values[start + i];
					const auto odd = values[start + i + half] * factor;
					values[start + i] = even + odd;
					values[start + i + half] = even - odd;
					// 下一个位置的复数系数再转同样的角度
					factor *= rotation;
				}
			}
		}
		// 做逆变换时除以总点数，把结果缩放回原来的量级
		if (inverse) {
			for (auto& value : values) {
				value /= static_cast<double>(size);
			}
		}
	}
}
