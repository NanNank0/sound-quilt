#include "soundquilt/audio/time_offset.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
	soundquilt::AudioBuffer noise(std::uint32_t seed, std::size_t frames, std::uint32_t rate = 8000) {
		soundquilt::AudioBuffer audio{rate, 1, {}};
		audio.samples.resize(frames);
		for (auto& sample : audio.samples) {
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			sample = static_cast<float>(seed & 0xffffu) / 32768.0f - 1.0f;
		}
		return audio;
	}

	soundquilt::AudioBuffer delayed(const soundquilt::AudioBuffer& audio, std::size_t delay) {
		soundquilt::AudioBuffer result{audio.sampleRate, audio.channels, {}};
		result.samples.resize(delay * audio.channels);
		result.samples.insert(result.samples.end(), audio.samples.begin(), audio.samples.end());
		return result;
	}

	soundquilt::AudioBuffer crop(const soundquilt::AudioBuffer& audio, std::size_t begin, std::size_t frames) {
		return {audio.sampleRate, 1, {audio.samples.begin() + begin, audio.samples.begin() + begin + frames}};
	}

	soundquilt::AudioBuffer interpolate(const soundquilt::AudioBuffer& base, std::uint32_t factor, bool stereo) {
		const std::uint16_t channels = stereo ? 2 : 1;
		soundquilt::AudioBuffer audio{base.sampleRate * factor, channels, {}};
		for (std::size_t i = 0; i < base.samples.size(); i++) {
			const auto next = std::min(i + 1, base.samples.size() - 1);
			for (std::uint32_t j = 0; j < factor; j++) {
				const auto value = std::lerp(base.samples[i], base.samples[next], static_cast<float>(j) / factor);
				audio.samples.push_back(value);
				if (stereo) {
					audio.samples.push_back(value * 0.7f);
				}
			}
		}
		return audio;
	}
}

int main() {
	int failures = 0;
	const auto check = [&failures](bool passed, std::string_view name) {
		if (!passed) {
			std::cerr << "Failed: " << name << '\n';
			++failures;
		}
	};
	const auto expectOffset = [&check](const soundquilt::AudioBuffer& first, const soundquilt::AudioBuffer& second,
		std::int64_t expected, std::uint32_t rate, std::string_view name, double maxSeconds = 10.0) {
		const auto match = soundquilt::estimateTimeOffset(first, second, maxSeconds);
		const bool correct = match && match->frames == expected && match->sampleRate == rate &&
			match->correlation > 0.95 && match->overlapSeconds >= 0.25 &&
			std::abs(match->seconds() - static_cast<double>(expected) / rate) < 1e-12;
		if (!correct && match) {
			std::cerr << "Expected " << expected << " frames at " << rate << " Hz, got " << match->frames
				<< " at " << match->sampleRate << " with correlation " << match->correlation << '\n';
		}
		check(correct, name);
	};

	const auto first = noise(0x1b52843du, 12000);
	auto second = delayed(first, 807);
	for (auto& sample : second.samples) {
		sample = sample * 0.45f + 0.14f;
	}
	expectOffset(first, second, 807, 8000, "positive delay between coarse samples");
	expectOffset(second, first, -807, 8000, "negative delay");
	expectOffset(first, first, 0, 8000, "zero search range", 0.0);
	check(!soundquilt::estimateTimeOffset(first, second, 0.02), "true delay outside search range");


	const auto intermittent = noise(0x7d346f91u, 24000);
	auto masked = delayed(noise(0x54afdc97u, 24000), 800);
	std::copy_n(intermittent.samples.begin(), 4500, masked.samples.begin() + 800);
	std::copy_n(intermittent.samples.begin() + 14500, 5000, masked.samples.begin() + 15300);
	const auto shortWindowMatch = soundquilt::estimateTimeOffset(intermittent, masked);
	check(shortWindowMatch && shortWindowMatch->frames == 800 && shortWindowMatch->correlation < 0.5 &&
		shortWindowMatch->supportingWindows >= 2, "consistent separated windows confirm a weak global match");

	auto singleWindow = delayed(noise(0x46aaa46fu, 12000), 800);
	std::copy_n(intermittent.samples.begin(), 4000, singleWindow.samples.begin() + 800);
	check(!soundquilt::estimateTimeOffset(crop(intermittent, 0, 12000), singleWindow),
		"a single short window cannot confirm a weak global match");

	const auto master = noise(0x414514a5u, 20000);
	expectOffset(crop(master, 4100, 9000), crop(master, 700, 8500), 3400, 8000, "partial overlap");
	const auto lowRate = noise(0x71577de3u, 1500, 1000);
	expectOffset(interpolate(lowRate, 8, false), interpolate(delayed(lowRate, 100), 12, true),
		800, 8000, "different sample rates and channel counts");

	const soundquilt::AudioBuffer silence{8000, 1, std::vector<float>(12000, 0.0f)};
	check(!soundquilt::estimateTimeOffset(first, silence), "silence");
	check(!soundquilt::estimateTimeOffset(first, noise(0x59d43a62u, 12000)), "unrelated signals");
	auto periodic = silence;
	const auto period = noise(0x283d8691u, 200);
	for (std::size_t i = 0; i < periodic.samples.size(); i++) {
		periodic.samples[i] = period.samples[i % period.samples.size()];
	}
	check(!soundquilt::estimateTimeOffset(periodic, periodic), "ambiguous repeating audio");

	check(!soundquilt::estimateTimeOffset(first, crop(first, 0, 1000)), "overlap shorter than one quarter second");
	check(!soundquilt::estimateTimeOffset(first, {}), "empty input");
	auto broken = first;
	broken.channels = 2;
	broken.samples.pop_back();
	check(!soundquilt::estimateTimeOffset(first, broken), "incomplete interleaved frame");
	check(!soundquilt::estimateTimeOffset(first, second, -1.0), "negative search range");
	check(!soundquilt::estimateTimeOffset(first, second, std::numeric_limits<double>::infinity()), "infinite search range");
	return failures == 0 ? 0 : 1;
}
