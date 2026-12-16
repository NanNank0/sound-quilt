#include "soundquilt/audio/audio_stitch.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
	using namespace soundquilt;
	constexpr unsigned rate = 8000;
	AudioBuffer signal(unsigned seed, unsigned seconds) {
		AudioBuffer a{rate, 1, {}};
		double state = 0.;
		for (unsigned i = 0; i < seconds * rate; ++i) {
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			state = 0.85 * state + 0.15 * (static_cast<int>(seed & 65535) - 32768) / 32768.;
			a.samples.push_back(static_cast<float>(state));
		}
		return a;
	}
	AudioBuffer sampleClock(const AudioBuffer& a, double ppm, int skip) {
		AudioBuffer b{rate, 1, {}};
		const auto scale = 1 + ppm * 1e-6;
		for (std::size_t j = 0; ; ++j) {
			const auto i = skip + j / scale;
			const auto k = static_cast<std::size_t>(i);
			if (k + 1 >= a.samples.size()) break;
			b.samples.push_back(std::lerp(a.samples[k], a.samples[k+1], static_cast<float>(i - k)));
		}
		return b;
	}
	void require(bool condition, const char* label) {
		if (!condition) throw std::runtime_error(label);
	}
}
int main() try {
	const auto a = signal(123473u, 24);
	constexpr int skip = 1367;
	for (double ppm : {-90., 0., 90.}) {
		const std::array tracks{a, sampleClock(a, ppm, skip)};
		const auto plan = planAlignment(tracks);
		require(plan.positions[1].has_value(), "missing clock match");
		require(std::abs(*plan.positions[1] * rate - skip) < 2, "clock intercept");
		require(std::abs(plan.driftPpm[1] - ppm) < 6., "clock slope");
		const std::array starts{0., *plan.positions[1]};
		const auto result = stitchAligned(tracks, starts, {}, plan.driftPpm);
		require(result && std::abs(result->audio.durationSeconds() - 24.) < .001, "render length");
	}
	require(!estimateTimeOffset(a, signal(271822u, 24)), "unrelated long recordings");
	auto left = signal(471426u, 4);
	auto right = left;
	for (std::size_t i = 0; i < rate; i++) {
		left.samples[i] = std::clamp(16 * left.samples[i], -1.f, 1.f);
		right.samples[3*rate + i] = std::clamp(16 * right.samples[3*rate + i], -1.f, 1.f);
	}
	const auto clipped = estimateTimeOffset(left, right);
	require(clipped && clipped->frames == 0 && clipped->driftPpm == 0., "complementary clipping");
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
