#include "soundquilt/audio/audio_quality.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numbers>
#include <string_view>

namespace {
	constexpr std::uint32_t sampleRate = 8000;
	constexpr float maximumPcmSample = 32767.0f / 32768.0f;

	float voicedSample(std::size_t frame) {
		const auto seconds = static_cast<double>(frame) / sampleRate;
		const auto phase = 2.0 * std::numbers::pi * 220.0 * seconds;
		const auto envelope = 0.75 + 0.25 * std::sin(2.0 * std::numbers::pi * 3.0 * seconds);
		return static_cast<float>(envelope * (
			0.25 * std::sin(phase) + 0.17 * std::sin(2.0 * phase) +
			0.14 * std::sin(3.0 * phase) + 0.12 * std::sin(5.0 * phase)));
	}

	float noiseSample(std::uint32_t& seed) {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		return (static_cast<float>(seed & 0xffffu) / 32768.0f - 1.0f) * 0.25f;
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

	soundquilt::AudioBuffer mixed{sampleRate, 1, std::vector<float>(sampleRate, 0.0f)};
	for (std::size_t i = 0; i < sampleRate; i++) {
		mixed.samples.push_back(voicedSample(i));
	}
	std::uint32_t seed = 0x18396e4bu;
	for (std::size_t i = 0; i < sampleRate; i++) {
		mixed.samples.push_back(noiseSample(seed));
	}
	for (std::size_t i = 0; i < sampleRate; i++) {
		mixed.samples.push_back(std::clamp(voicedSample(i) * 8.0f, -1.0f, maximumPcmSample));
	}
	mixed.samples.insert(mixed.samples.end(), 8, 0.25f);

	const auto report = soundquilt::analyzeAudioQuality(mixed);
	check(report && report->size() == 5, "per-second segments and short final segment");
	if (report && report->size() == 5) {
		const auto& quiet = (*report)[0];
		const auto& speech = (*report)[1];
		const auto& noise = (*report)[2];
		const auto& clipped = (*report)[3];
		const auto& tail = (*report)[4];

		check(quiet.quiet && !quiet.noisy && !quiet.clipping && !quiet.spectrum &&
			std::isinf(quiet.rmsDbfs) && quiet.rmsDbfs < 0 && quiet.score == 0.0, "silence");
		check(speech.spectrum && speech.spectrum->speechActivityRatio > 0.90 &&
			speech.spectrum->speechBandRatio > 0.90 && !speech.noisy && !speech.clipping,
			"voiced spectral pattern");
		check(noise.noisy && noise.spectrum && noise.spectrum->noiseRatio > 0.70 &&
			noise.spectrum->noiseDbfs && noise.spectrum->flatness > 0.45, "broadband noise");
		check(clipped.clipping && clipped.fullScaleRatio > 0.10 && clipped.peakDbfs == 0.0,
			"digital clipping");
		check(speech.score > noise.score && speech.score > clipped.score &&
			noise.score > quiet.score && clipped.score > quiet.score, "quality score ordering");
		for (std::size_t i = 0; i < report->size(); i++) {
			check((*report)[i].score >= 0.0 && (*report)[i].score <= 100.0, "score bounds");
			check((*report)[i].startFrame == i * sampleRate, "segment starts");
		}
		check(tail.frameCount == 8 && !tail.spectrum && !tail.clipping &&
			std::abs(tail.rmsDbfs - 20.0 * std::log10(0.25)) < 1e-10 &&
			tail.rmsDbfs == tail.peakDbfs, "short segment level and unavailable spectrum");
	}

	soundquilt::AudioBuffer stereo{sampleRate, 2, {}};
	soundquilt::AudioBuffer pureTone{sampleRate, 1, {}};
	for (std::size_t i = 0; i < sampleRate; i++) {
		const auto sample = voicedSample(i);
		stereo.samples.push_back(sample);
		stereo.samples.push_back(-sample);
		pureTone.samples.push_back(static_cast<float>(0.25 *
			std::sin(2.0 * std::numbers::pi * 500.0 * static_cast<double>(i) / sampleRate)));
	}
	const auto stereoReport = soundquilt::analyzeAudioQuality(stereo, 0.5);
	check(stereoReport && stereoReport->size() == 2 && (*stereoReport)[1].startFrame == 4000 &&
		(*stereoReport)[0].spectrum && (*stereoReport)[0].spectrum->speechActivityRatio > 0.90 &&
		!(*stereoReport)[0].quiet, "opposite-phase stereo and custom duration");
	const auto toneReport = soundquilt::analyzeAudioQuality(pureTone);
	check(toneReport && !toneReport->empty() && toneReport->front().spectrum &&
		toneReport->front().spectrum->speechBandRatio > 0.95 &&
		toneReport->front().spectrum->speechActivityRatio < 0.10 &&
		!toneReport->front().noisy, "single tone is not a voice or broadband-noise candidate");

	const soundquilt::AudioBuffer boundaries{sampleRate, 1,
		{-1.0f, maximumPcmSample, -maximumPcmSample, 0.0f}};
	const auto boundaryReport = soundquilt::analyzeAudioQuality(boundaries);
	check(boundaryReport && boundaryReport->size() == 1 && boundaryReport->front().fullScaleRatio == 0.5,
		"asymmetric PCM full scale");
	check(!soundquilt::analyzeAudioQuality({sampleRate, 2, {0.5f}}), "partial audio frame");
	check(!soundquilt::analyzeAudioQuality({0, 1, {0.5f}}), "invalid sample rate");
	check(!soundquilt::analyzeAudioQuality({sampleRate, 1, {std::numeric_limits<float>::quiet_NaN()}}),
		"non-finite sample");
	check(!soundquilt::analyzeAudioQuality(boundaries, 0.0), "zero segment length");
	check(!soundquilt::analyzeAudioQuality(boundaries, std::numeric_limits<double>::infinity()),
		"infinite segment length");
	const auto empty = soundquilt::analyzeAudioQuality({sampleRate, 1, {}});
	check(empty && empty->empty(), "empty recording");
	return failures == 0 ? 0 : 1;
}
