#include "soundquilt/audio/audio_quality.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <string_view>
#include <vector>

namespace {
	using soundquilt::AudioBuffer;
	using soundquilt::SegmentQuality;

	float pcm(double x) {
		return static_cast<float>(std::clamp(std::round(x * 32768.0), -32768.0, 32767.0) / 32768.0);
	}

	SegmentQuality quality(const AudioBuffer& audio) {
		return soundquilt::analyzeAudioQuality(audio, 0.25).value().at(0);
	}

	AudioBuffer signal(std::uint32_t rate, double hz, double scale, double postScale) {
		AudioBuffer out{rate, 1, {}};
		for (std::uint32_t i = 0; i < rate / 4; ++i) {
			const auto t = static_cast<double>(i) / rate;
			const auto wave = std::sin(2.0 * std::numbers::pi * hz * t);
			out.samples.push_back(pcm(pcm(wave * scale) * postScale));
		}
		return out;
	}
}

int main() {
	int failed = 0;
	int checks = 0;
	const auto check = [&](bool condition, std::string_view name) {
		++checks;
		if (!condition) {
			std::cerr << "Failed: " << name << '\n';
			++failed;
		}
	};

	// Isolated and constant plateaus, including a large leading DC offset.
	AudioBuffer quiet{8000, 1, std::vector<float>(2000, 0.0f)};
	check(!quality(quiet).clipping, "silence");
	auto flat = quiet;
	std::fill(flat.samples.begin(), flat.samples.end(), 0.7f);
	check(!quality(flat).clipping, "one constant level");
	std::fill_n(flat.samples.begin(), 1000, 0.0f);
	check(!quality(flat).clipping, "one isolated plateau");
	for (std::size_t i = 0; i < flat.samples.size(); ++i) {
		flat.samples[i] = i % 20 < 10 ? -0.8f : 0.8f;
	}
	check(!quality(flat).clipping, "two-level square wave");
	check(!quality(signal(8000, 220, 4.0, 0.001)).clipping, "very low level quantization");
	check(!quality(AudioBuffer{8000, 1, {0.3f, 0.3f, 0.3f}}).clipping, "short final fragment");

	for (const auto rate : {8000u, 44100u, 48000u, 96000u}) {
		for (const auto hz : {15.0, 60.0, 220.0, 500.0, 1000.0, 3000.0}) {
			for (const auto amp : {0.015, 0.1, 0.5, 0.995}) {
				const auto clean = quality(signal(rate, hz, amp, 1.0));
				check(!clean.clipping && clean.fullScaleRatio == 0.0, "unclipped quantized sine");
			}
		}
		const auto original = quality(signal(rate, 220, 3.0, 1.0));
		check(original.clipping && original.fullScaleRatio > 0.0, "PCM full scale");
		for (const auto db : {-0.1, -1.0, -3.0, -6.0, -12.0, -20.0}) {
			const auto gain = std::pow(10., db / 20.);
			const auto attenuated = quality(signal(rate, 220, 3.0, gain));
			check(attenuated.clipping && attenuated.fullScaleRatio == 0.0 &&
				attenuated.score < 40.0, "attenuated overload");
		}
	}

	// Adjacent channels must not count as consecutive samples of one waveform.
	AudioBuffer stereo{8000, 2, {}};
	auto clean = signal(8000, 220, 0.8, 1.0);
	auto clipped = signal(8000, 220, 4.0, 0.5);
	for (std::size_t i = 0; i < clean.frameCount(); ++i) {
		stereo.samples.push_back(clean.samples[i]);
		stereo.samples.push_back(clean.samples[i]);
	}
	check(!quality(stereo).clipping, "duplicated clean channel");
	for (std::size_t i = 0; i < clean.frameCount(); ++i) {
		stereo.samples[i*2+1] = clipped.samples[i];
	}
	const auto stereoQuality = quality(stereo);
	check(stereoQuality.clipping && stereoQuality.fullScaleRatio == 0.0, "clipping in right channel only");
	for (std::size_t i = 0; i < clean.frameCount(); ++i) {
		std::swap(stereo.samples[i*2], stereo.samples[i*2+1]);
	}
	const auto reversed = quality(stereo);
	check(reversed.clipping && std::abs(stereoQuality.score - reversed.score) < 1.e-8,
		"channel order does not matter");
	std::cout << checks << " checks, " << failed << " failures\n";
	return failed ? 1 : 0;
}
