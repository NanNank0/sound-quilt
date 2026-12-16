// Standalone regression test, link with the same soundquilt audio sources as audio_stitch_test.
#include "soundquilt/audio/audio_stitch.hpp"

#include "soundquilt/audio/audio_quality.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <vector>

using namespace soundquilt;

namespace {
	AudioBuffer tone(float level, std::size_t frames) {
		AudioBuffer x{8000, 1, std::vector<float>(frames)};
		for (std::size_t i = 0; i < frames; ++i)
			x.samples[i] = level * (static_cast<float>(i % 32 < 16 ? i % 32 : 32 - i % 32) / 8.f - 1.f);
		return x;
	}

	bool exchange(const AudioBuffer& a, const AudioBuffer& b, std::size_t split) {
		const auto ab = stitchAligned(std::array{a, b}, std::array{0., 0.});
		const auto ba = stitchAligned(std::array{b, a}, std::array{0., 0.});
		if (!ab || !ba || ab->audio.samples != ba->audio.samples ||
			ab->sections.size() != ba->sections.size()) return false;
		for (std::size_t i = 0; i < ab->sections.size(); ++i) {
			const auto& left = ab->sections[i];
			const auto& right = ba->sections[i];
			if (left.startFrame != right.startFrame || left.frameCount != right.frameCount ||
				!left.source || !right.source || *left.source + *right.source != 1) return false;
		}
		if (split == 0) return ab->sections.size() == 1;
		return ab->sections.size() == 2 && ab->sections[0].source == 0 &&
			ab->sections[1].source == 1 && ab->sections[1].startFrame == split;
	}

	bool identicalInputs() {
		for (float level : {0.f, .25f}) {
			const auto a = tone(level, 6000);
			const auto b = a;
			const auto z = stitchAligned(std::array{a, b}, std::array{0., 0.});
			if (!z || z->audio.samples != a.samples || z->sections.size() != 1 ||
				!z->sections[0].source || *z->sections[0].source > 1) return false;
		}
		return true;
	}

	bool exchangeRates() {
		auto low = tone(.15f, 44100);
		auto high = tone(.15f, 48000);
		low.sampleRate = 44100;
		high.sampleRate = 48000;
		std::fill(low.samples.begin() + 22050, low.samples.end(), 0.f);
		std::fill(high.samples.begin(), high.samples.begin() + 24000, 0.f);
		const auto ab = stitchAligned(std::array{low, high}, std::array{0., 0.});
		return ab && ab->audio.sampleRate == 48000 && ab->audio.frameCount() == 48000 &&
			exchange(low, high, 24000);
	}

	bool permutations() {
		const std::array inputs{tone(.25f, 4000), tone(.20f, 4000), tone(.3f, 2000)};
		const std::array starts{0., 0., 1.};
		const auto base = stitchAligned(inputs, starts);
		if (!base || base->sections.size() != 3 || base->sections[1].source) return false;
		std::array<std::size_t, 3> ids{0, 1, 2};
		do {
			const std::array t{inputs[ids[0]], inputs[ids[1]], inputs[ids[2]]};
			const std::array s{starts[ids[0]], starts[ids[1]], starts[ids[2]]};
			const auto z = stitchAligned(t, s);
			if (!z || z->audio.samples != base->audio.samples || z->sections.size() != 3 ||
				z->sections[1].source) return false;
			for (std::size_t k : {0u,2u}) {
				if (!z->sections[k].source || ids[*z->sections[k].source] != base->sections[k].source)
					return false;
			}
		} while (std::next_permutation(ids.begin(), ids.end()));
		return true;
	}
}

int main() {
	if (!exchangeRates()) {
		std::cerr << "44.1/48 kHz inputs changed the source path, switch time or samples after exchange.\n";
		return 1;
	}
	// Both candidates have the maximum block score in the middle 250 ms.
	// The start of B's middle block contains a local dropout.
	auto a = tone(.25f, 6000);
	auto b = tone(.25f, 6000);
	std::fill_n(a.samples.begin() + 4000, 2000, 0.f);
	std::fill_n(b.samples.begin(), 3000, 0.f);
	const auto qa = analyzeAudioQuality(a, .25);
	const auto qb = analyzeAudioQuality(b, .25);
	if (!qa || !qb || qa->size() != 3 || qb->size() != 3 ||
		qa->at(1).score != 100. || qb->at(1).score != 100. || !exchange(a, b, 4000)) {
		std::cerr << "Equal-score path includes a dropout or changes with track order.\n";
		return 1;
	}
	if (!identicalInputs() ||
		!exchange(tone(.25f, 6000), tone(.25f, 4000), 0) ||
		!exchange(tone(0.f, 6000), tone(0.f, 4000), 0)) {
		std::cerr << "Identical recordings, unequal lengths or silence broke the output.\n";
		return 1;
	}
	if (!exchange(tone(.25f, 6000), tone(-.25f, 6000), 0) || !permutations()) {
		std::cerr << "Exact ties or gaps change the selected content after permutation.\n";
		return 1;
	}
	return 0;
}
