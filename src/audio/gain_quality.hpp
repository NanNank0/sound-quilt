#pragma once

#include "soundquilt/audio/audio_quality.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

namespace soundquilt {
	// 对同源双轨的交集进行相对增益估计。a / b 使用各自的局部起点和相同的时间分段。
	// 仅在多处波形高度相关、相对电平稳定时介入；非同源、短重叠沿用原评分和渲染增益。
	inline void refineGainQuality(const AudioBuffer& first, const AudioBuffer& second,
		std::vector<SegmentQuality>& a, std::vector<SegmentQuality>& b, double& gainA, double& gainB) {
		if (first.sampleRate < 8000 || first.sampleRate != second.sampleRate ||
			first.channels == 0 || first.channels != second.channels || a.empty() || a.size() != b.size()) return;
		const auto channels = first.channels;
		const auto window = static_cast<std::size_t>(first.sampleRate / 40); // 25 ms
		struct Power { double x, y, xy; };
		const auto measure = [&](std::size_t p, std::size_t q, std::size_t frames) {
			double xx = 0., yy = 0., xy = 0.;
			const auto count = frames * channels;
			for (std::size_t j = 0; j < count; ++j) {
				const double x = first.samples[p * channels + j], y = second.samples[q * channels + j];
				xx += x * x;
				yy += y * y;
				xy += x * y;
			}
			const auto n = static_cast<double>(count);
			return Power{xx / n, yy / n, xy / n};
		};
		const auto median = [](std::vector<double>& v) {
			std::ranges::sort(v);
			return std::midpoint(v[(v.size() - 1) / 2], v[v.size() / 2]);
		};
		std::vector<double> relative;
		std::size_t active = 0;
		for (std::size_t i = 0; i < a.size(); ++i) {
			const auto n = a[i].frameCount;
			if (n != b[i].frameCount || a[i].startFrame > first.frameCount() ||
				n > first.frameCount() - a[i].startFrame || b[i].startFrame > second.frameCount() ||
				n > second.frameCount() - b[i].startFrame) return;
			for (std::size_t j = 0; j + window <= n; j += window) {
				const auto p = measure(a[i].startFrame + j, b[i].startFrame + j, window);
				if (std::min(p.x, p.y) < 1e-5) continue;
				++active;
				if (p.xy >= 0.97 * std::sqrt(p.x * p.y)) {
					relative.push_back(10.0 * (std::log10(p.x) - std::log10(p.y)));
				}
			}
		}
		if (relative.size() < 20 || relative.size() * 4 < active) return;
		const double typical = median(relative);
		for (auto& d : relative) d = std::abs(d - typical);
		// 原有响度补偿每轨不超过 6 dB；过大的固定电平差继续用单轨估值。
		if (std::abs(typical) > 12. || median(relative) > 0.5) return;
		const double ga = std::pow(10., -typical / 40.), gb = std::pow(10., typical / 40.);
		gainA = ga;
		gainB = gb;

		// 相邻段若出现明显满幅，优先保留过载判断。没有过载证据，
		// 且高相关窗的功率差达八倍时，检查是否属于一边的局部衰减。
		const auto saturates = [](const auto& parts, std::size_t i) {
			return parts[i].fullScaleRatio > 0. || (i && parts[i - 1].fullScaleRatio > 0.) ||
				(i + 1 < parts.size() && parts[i + 1].fullScaleRatio > 0.);
		};
		// 校正后，正常共同波形在差分中相消。按 25 ms 估计附加能量，
		// 把显著单边掉音与高能量干扰分开，以保留另一轨的正常语音或自然停顿。
		for (std::size_t i = 0; i < a.size(); ++i) {
			double excess = 0., residual = 0.;
			const auto n = a[i].frameCount;
			for (std::size_t j = 0; j < n; j += window) {
				const auto length = std::min(window, n - j);
				const auto p = measure(a[i].startFrame + j, b[i].startFrame + j, length);
				const double x = p.x * ga * ga, y = p.y * gb * gb;
				const double diff = std::max(0., x + y - 2. * p.xy);
				residual += diff * length;
				if (diff < 1e-4) continue; // 低于 -40 dBFS，忽略细小的量化或底噪差异
				const auto& louder = x > y ? a : b;
				const bool quiet = std::min(x, y) < 1e-7 * std::min(ga * ga, gb * gb);
				// 仅在较轻轨补偿至另一轨电平后，窗内残差仍低于 -40 dBFS 时，
				// 才把同源局部衰减与另一轨的过载、附加干扰区分开。
				const auto lo = std::min(x, y), hi = std::max(x, y);
				const bool down = lo > 0. && lo * 8. < hi && p.xy > 0.95 * std::sqrt(x * y) &&
					2. * (hi - p.xy * std::sqrt(hi / lo)) < 1e-4;
				const bool drop = quiet || (down && !saturates(louder, i)) ||
					(std::min(x, y) < 0.0001 * std::max(x, y) && p.xy > 0.8 * std::sqrt(x * y));
				excess += (drop ? y - x : x - y) * length;
			}
			if (residual < 1e-4 * n) {
				// 共同干净或安静片段不给换轨激励。
				a[i].score = b[i].score = std::max(a[i].score, b[i].score);
			} else if (std::abs(excess) > std::max(1e-4 * n, 0.25 * residual)) {
				auto& worse = excess > 0. ? a[i] : b[i];
				auto& better = excess > 0. ? b[i] : a[i];
				worse.score = 0.;
				better.score = 100.;
			}
		}
	}
}
