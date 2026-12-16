#include "soundquilt/audio/audio_quality.hpp"
#include "soundquilt/audio/audio_stitch.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <vector>

using namespace soundquilt;
namespace {
	void require(bool ok) {
		if (!ok) throw std::runtime_error("Paired quality regression");
	}
	AudioBuffer voice(unsigned channels, double amp, int raiseBlock) {
		AudioBuffer x{8000, static_cast<std::uint16_t>(channels), {}};
		for (int i = 0; i < 16000; ++i) {
			const auto t = 2.0 * std::numbers::pi * i / 8000;
			const auto v = (0.21 * std::sin(237 * t) + 0.12 * std::sin(373 * t) + 0.06 * std::sin(591 * t)) *
				amp * (i / 2000 == raiseBlock ? 2.0 : 1.0);
			x.samples.insert(x.samples.end(), channels, static_cast<float>(v));
		}
		return x;
	}
	void check(unsigned channels, int raisedA, int raisedB, double gainB, bool change) {
		const auto a = voice(channels, 1.0, raisedA);
		const auto b = voice(channels, gainB, raisedB);
		const auto originalA = analyzeAudioQuality(a, .25).value();
		const auto originalB = analyzeAudioQuality(b, .25).value();
		auto qa = originalA, qb = originalB, ra = originalA, rb = originalB;
		refinePairedQuality(a, b, qa, qb);
		refinePairedQuality(b, a, rb, ra);
		for (std::size_t i = 0; i < qa.size(); ++i) {
			require(qa[i].score == ra[i].score && qb[i].score == rb[i].score);
			require(qa[i].clipping == originalA[i].clipping && qb[i].clipping == originalB[i].clipping);
			require(change && static_cast<int>(i) == raisedA ?
				qa[i].score < originalA[i].score : qa[i].score == originalA[i].score);
			require(change && static_cast<int>(i) == raisedB ?
				qb[i].score < originalB[i].score : qb[i].score == originalB[i].score);
		}
	}

	// B 的首尾只删掉正常声音。交替过载仍在共同区，不能因本地帧号不同而失去判据。
	void checkOverlap(unsigned channels, std::size_t late, std::size_t tail) {
		const auto a = voice(channels, 1.0, 1);
		auto b = voice(channels, 1.0, 6);
		b.samples.resize(b.samples.size() - tail * channels);
		b.samples.erase(b.samples.begin(), b.samples.begin() + late * channels);
		const auto shift = static_cast<double>(late) / a.sampleRate;
		const auto result = stitchAligned(std::array{a, b}, std::array{-shift, 0.0}).value();
		const auto reverse = stitchAligned(std::array{b, a}, std::array{0.0, -shift}).value();
		require(result.audio.samples == reverse.audio.samples);
		require(result.timelineStartSeconds == -shift);
		require(result.audio.frameCount() == a.frameCount() && result.audio.channels == channels);
		std::size_t pos = 0;
		for (const auto& section : result.sections) {
			require(section.startFrame == pos && section.source.has_value());
			pos += section.frameCount;
			if (*section.source == 1) require(section.startFrame >= late && pos <= a.frameCount() - tail);
			if (section.startFrame <= 3000 && pos > 3000) require(*section.source == 1);
			if (section.startFrame <= 13000 && pos > 13000) require(*section.source == 0);
		}
		require(pos == a.frameCount());
	}

	void checkEdges(unsigned channels) {
		const auto a = voice(channels, 1.0, 1);
		const auto b = voice(channels, 1.0, 6);
		for (const auto delta : {-1, 0, 1}) {
			const auto delay = 2.0 + delta / 8000.;
			const auto r = stitchAligned(std::array{a, b}, std::array{0., delay}).value();
			require(r.audio.frameCount() == static_cast<std::size_t>(32000 + delta));
			require(r.sections.front().source == 0 && r.sections.back().source == 1);
			if (delta > 0) require(r.sections.size() == 3 && !r.sections[1].source && r.sections[1].frameCount == 1);
		}
		// 不接受越界的第二路、错长分段及非连续的帧映射，且不能部分改分。
		const auto qa = analyzeAudioQuality(a, .25).value();
		const auto qb = analyzeAudioQuality(b, .25).value();
		for (int i = 0; i < 3; ++i) {
			auto x = qa, y = qb;
			if (i == 0) y.back().startFrame++;
			if (i == 1) y.back().frameCount--;
			if (i == 2) y.back().startFrame--;
			refinePairedQuality(a, b, x, y);
			for (std::size_t j = 0; j < x.size(); ++j) {
				require(qa[j].score == x[j].score && qb[j].score == y[j].score);
			}
		}
	}
}
int main() try {
	for (const auto channels : {1u, 2u}) {
		check(channels, 1, 6, 1.0, true);
		check(channels, 1, 1, 1.0, false);
		check(channels, -1, -1, .3, false);
		check(channels, 1, -1, 1.0, false);
		check(channels, -1, 4, 1.0, false);
		checkOverlap(channels, 0, 1);
		checkOverlap(channels, 443, 0);
		checkOverlap(channels, 1999, 1);
		checkOverlap(channels, 1307, 539);
		checkEdges(channels);
	}
	std::cout << "10 paired quality, 8 partial-overlap and 12 boundary checks passed\n";
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
