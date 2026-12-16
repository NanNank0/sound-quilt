#include "soundquilt/audio/audio_stitch.hpp"
#include "soundquilt/audio/wav_reader.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace soundquilt;

namespace {
	AudioBuffer signal(std::size_t n, std::uint32_t seed) {
		AudioBuffer out{8000, 1, std::vector<float>(n)};
		for (auto& sample : out.samples) {
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			sample = static_cast<float>(seed & 0xffffu) / 65536.f - 0.5f;
		}
		return out;
	}

	bool sharedWaveform(std::size_t tail, std::size_t head) {
		const auto ref = signal(24000, 329u);
		auto left = ref;
		auto right = ref;
		left.samples.resize(12000);
		left.samples.resize(12000 + tail);
		right.samples.erase(right.samples.begin(), right.samples.begin() + 8000);
		right.samples.insert(right.samples.begin(), head, 0.f);
		const std::array tracks{left, right};
		const auto p = planOrderedStitch(tracks);
		if (!p || p->matchedBoundaries != 1 || p->conflictingBoundaries != 0 ||
			p->ranges[0].endFrame != 12000 || p->ranges[1].firstFrame != 4000 + head) return false;
		const auto result = stitchAligned(tracks, p->startSeconds, p->ranges);
		return result && result->audio.frameCount() == ref.frameCount() && result->sections.size() == 2 &&
			result->sections[1].startFrame == 12000 && result->sections[1].source == 1;
	}

	bool preservePause() {
		auto left = signal(12000, 981u);
		auto right = signal(16000, 923u);
		left.samples.resize(16000);
		right.samples.insert(right.samples.begin(), 4000, 0.f);
		const auto p = planOrderedStitch(std::array{left, right});
		return p && !p->matchedBoundaries && !p->conflictingBoundaries &&
			p->ranges[0].endFrame == left.frameCount() && !p->ranges[1].firstFrame;
	}

	void roomTone(AudioBuffer& audio, bool tail, std::uint32_t ms, float gain) {
		auto pad = signal(audio.sampleRate * ms / 1000 * audio.channels, tail ? 803u : 933u);
		for (auto& x : pad.samples) x *= gain;
		auto where = tail ? audio.samples.end() : audio.samples.begin();
		audio.samples.insert(where, pad.samples.begin(), pad.samples.end());
	}

	bool preserveRoomTone() {
		for (const auto length : {280u, 470u, 891u}) {
			auto a = signal(16000, 981u);
			auto b = signal(16000, 923u);
			roomTone(a, true, length, 0.18f);
			roomTone(b, false, length, 0.15f);
			const auto p = planOrderedStitch(std::array{a, b});
			if (!p || p->matchedBoundaries || p->ranges[0].endFrame != a.frameCount() ||
				p->ranges[1].firstFrame || p->ranges[1].endFrame != b.frameCount()) return false;
		}
		return true;
	}

	// Optional original two-part retake. Inject independent room tone at either edge.
	bool noisyRetake(const char* first, const char* second) {
		const auto front = readWavePcm16(first);
		const auto back = readWavePcm16(second);
		if (!front || !back || front->sampleRate != back->sampleRate) return false;
		const auto clean = planOrderedStitch(std::array{*front, *back});
		if (!clean || clean->matchedBoundaries != 1) return false;
		// The two-second edge window may start on a different 10 ms analysis grid.
		const auto close = [&](std::size_t a, std::size_t b) {
			return std::max(a, b) - std::min(a, b) <= front->sampleRate / 100;
		};
		for (auto ms : {360u, 620u}) {
			for (const auto edge : {1, 2, 3}) {
				auto a = *front;
				auto b = *back;
				if (edge & 1) roomTone(a, true, ms, 0.16f);
				if (edge & 2) roomTone(b, false, ms, 0.16f);
				const auto p = planOrderedStitch(std::array{a, b});
				if (!p || p->matchedBoundaries != 1 || !close(p->ranges[0].endFrame, clean->ranges[0].endFrame) ||
					!close(p->ranges[1].firstFrame, clean->ranges[1].firstFrame + (b.frameCount() - back->frameCount())))
					return false;
			}
		}
		return true;
	}

	bool mixedRateTimeline() {
		// 47997 frames at 48 kHz would round up to 8000 frames on the first track's clock.
		const std::array tracks{AudioBuffer{8000, 1, std::vector<float>(8000)},
			AudioBuffer{48000, 1, std::vector<float>(47997)}, AudioBuffer{48000, 1, std::vector<float>(24000)}};
		const auto p = planOrderedStitch(tracks);
		if (!p || p->matchedBoundaries) return false;
		const auto out = stitchAligned(tracks, p->startSeconds, p->ranges);
		return out && out->audio.sampleRate == 48000 && out->audio.frameCount() == 119997 &&
			out->sections.size() == 3 && out->sections[2].source == 2 && out->sections[2].startFrame == 95997;
	}
}

int main(int argc, char** argv) {
	for (auto n : {0u, 800u, 1600u, 3200u, 16000u}) {
		if (!sharedWaveform(n, 0) || !sharedWaveform(0, n) || !sharedWaveform(n, n)) {
			std::cerr << "Incorrect overlap with " << n << " frames of padding.\n";
			return 1;
		}
	}
	if (!preservePause() || !preserveRoomTone() || !mixedRateTimeline()) {
		std::cerr << "Unmatched pause was trimmed or mixed-rate join inserted a gap.\n";
		return 1;
	}
	if (argc != 1) {
		if (argc != 3 || !noisyRetake(argv[1], argv[2])) {
			std::cerr << "Noisy retake changed the cut or did not match.\n";
			return 1;
		}
		std::cout << "Both cuts preserved in six noisy team retakes.\n";
	}
	std::cout << "Ordered stitching: padded overlaps, unmatched pauses, room tone and mixed rates OK.\n";
	return 0;
}
