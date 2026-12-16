#include "soundquilt/audio/audio_stitch.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string_view>

namespace {
	constexpr std::uint32_t sampleRate = 8000;

	soundquilt::AudioBuffer constant(std::size_t frames, float value, std::uint32_t rate = sampleRate) {
		return {rate, 1, std::vector<float>(frames, value)};
	}
}

int main() {
	int failures = 0;
	const auto check = [&failures](bool condition, std::string_view name) {
		if (!condition) {
			std::cerr << "Failed: " << name << '\n';
			failures++;
		}
	};

	auto master = constant(2 * sampleRate, 0);
	std::uint32_t seed = 0xc615ba7du;
	for (auto& sample : master.samples) {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		sample = static_cast<float>(seed & 0xffffu) / 65536.0f - 0.5f;
	}
	const auto clip = [&](std::size_t start) -> soundquilt::AudioBuffer {
		return {sampleRate, 1, {master.samples.begin() + start, master.samples.begin() + start + sampleRate}};
	};
	const std::array chain{clip(0), clip(sampleRate / 2), clip(sampleRate)};
	const auto alignment = soundquilt::alignRecordings(chain, 0.75);
	check(alignment.size() == 3 && alignment[0] == 0.0 && alignment[1] == 0.5 && alignment[2] == 1.0,
		"indirect alignment through the middle recording");
	const std::array disconnected{chain[0], constant(sampleRate, 0)};
	const auto missing = soundquilt::alignRecordings(disconnected);
	check(missing.size() == 2 && missing[0] == 0.0 && !missing[1], "unconnected recording is not assigned a start");

	const auto ordered = soundquilt::planOrderedStitch(chain);
	check(ordered && ordered->matchedBoundaries == 2 && ordered->startSeconds[1] == 0.5 &&
		ordered->startSeconds[2] == 1.0 && ordered->ranges[1].firstFrame == sampleRate / 2 &&
		ordered->ranges[2].firstFrame == sampleRate / 2, "ordered join finds duplicate edges on three tracks");
	if (ordered) {
		const auto joined = soundquilt::stitchAligned(chain, ordered->startSeconds, ordered->ranges);
		check(joined && joined->audio.frameCount() == master.frameCount() && joined->sections.size() == 3 &&
			joined->sections[1].startFrame == sampleRate && joined->sections[2].startFrame == sampleRate * 3 / 2,
			"ordered join renders each overlapping section only once");
	}

	const std::array separated{constant(4000, 0.125f), constant(4000, 0.25f)};
	const auto direct = soundquilt::planOrderedStitch(separated);
	check(direct && direct->matchedBoundaries == 0 && direct->startSeconds[1] == 0.5 &&
		direct->ranges[1].firstFrame == 0, "ordered join leaves unrelated edges intact");
	const auto gap = soundquilt::stitchAligned(separated, std::array{-0.5, 1.0});
	check(gap && gap->timelineStartSeconds == -0.5 && gap->audio.frameCount() == 16000 &&
		gap->sections.size() == 3 && !gap->sections[1].source &&
		gap->sections[1].startFrame == 4000 && gap->sections[1].frameCount == 8000, "reported missing interval");
	if (gap && gap->audio.samples.size() == 16000) {
		check(std::ranges::all_of(gap->audio.samples.begin() + 4000, gap->audio.samples.begin() + 12000,
			[](float sample) { return sample == 0.0f; }), "gap stays silent");
		check(std::abs(gap->audio.samples[2000] - gap->audio.samples[14000]) < 0.00001f,
			"level matching balances recordings");
	}

	const std::array choices{constant(sampleRate, 1.0f), constant(sampleRate, 0.25f)};
	const auto clean = soundquilt::stitchAligned(choices, std::array{0.0, 0.0});
	check(clean && clean->sections.size() == 1 && clean->sections[0].source == 1, "clean source beats clipping");
	const std::array minorImprovement{constant(sampleRate, 0.043f), constant(2000, 0.25f)};
	const auto stable = soundquilt::stitchAligned(minorImprovement, std::array{0.0, 0.25});
	check(stable && stable->sections.size() == 1 && stable->sections[0].source == 0,
		"switching cost avoids a short detour");

	const std::array overlap{constant(sampleRate, 0.25f), constant(sampleRate, -0.25f)};
	const auto fade = soundquilt::stitchAligned(overlap, std::array{0.0, 0.5});
	check(fade && fade->sections.size() == 2 && fade->sections[0].source == 0 &&
		fade->sections[1].source == 1 && fade->audio.frameCount() == 12000, "overlap can switch sources");
	if (fade && fade->sections.size() == 2) {
		const auto cut = fade->sections[1].startFrame;
		const auto& samples = fade->audio.samples;
		check(std::abs(samples[cut] - samples[cut - 1]) < 0.02f &&
			std::ranges::any_of(samples, [](float sample) { return std::abs(sample) < 0.1f; }),
			"crossfade smooths the transition");
	}

	soundquilt::AudioBuffer stereo{sampleRate, 2, {}};
	for (std::size_t frame = 0; frame < 2000; frame++) {
		stereo.samples.push_back(0.5f);
		stereo.samples.push_back(-0.25f);
	}
	const std::array mixed{stereo, constant(3000, 0.125f, 12000)};
	const auto common = soundquilt::stitchAligned(mixed, std::array{0.0, 0.25});
	// The shared time grid now uses the highest rate, independently of which file comes first.
	check(common && common->audio.sampleRate == 12000 && common->audio.channels == 2 &&
		common->audio.frameCount() == 6000 && common->audio.samples[0] > 0.0f &&
		std::abs(common->audio.samples[0] + 2 * common->audio.samples[1]) < 0.00001f &&
		common->audio.samples[11998] > 0.0f && common->audio.samples[11998] == common->audio.samples[11999],
		"preserve stereo and upmix mono without discarding stereo information");
	const auto reversed = soundquilt::stitchAligned(std::array{mixed[1], mixed[0]}, std::array{0.25, 0.0});
	check(common && reversed && reversed->audio.sampleRate == common->audio.sampleRate &&
		reversed->audio.channels == common->audio.channels && reversed->audio.samples == common->audio.samples,
		"exchanging mixed-format inputs and corresponding starts preserves output");
	const auto orderedMixed = soundquilt::planOrderedStitch(mixed);
	check(orderedMixed && orderedMixed->matchedBoundaries == 0 && orderedMixed->startSeconds[1] == 0.25,
		"ordered mode keeps the original order and time boundary");
	if (orderedMixed) {
		const auto joined = soundquilt::stitchAligned(mixed, orderedMixed->startSeconds, orderedMixed->ranges);
		check(joined && joined->audio.sampleRate == 12000 && joined->audio.frameCount() == 6000 &&
			joined->sections.size() == 2 && joined->sections[0].source == 0 &&
			joined->sections[1].source == 1 && joined->sections[1].startFrame == 3000,
			"ordered mixed-rate join preserves the requested sequence");
	}
	check(!soundquilt::stitchAligned(choices, std::array{0.0, 1e10}), "RIFF output limit");
	check(!soundquilt::stitchAligned(choices, std::array{0.0}), "missing starts");
	check(!soundquilt::stitchAligned(choices, std::array{0.0, 1.0},
		std::array{soundquilt::StitchRange{0, sampleRate}, soundquilt::StitchRange{100, 100}}), "empty trim range");
	return failures ? 1 : 0;
}
