#include "soundquilt/audio/audio_quality.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <string_view>

namespace {
    using soundquilt::AudioBuffer;
    auto analyze(const AudioBuffer& x) {
        return soundquilt::analyzeAudioQuality(x, .25).value().at(0);
    }
    double randomValue(std::uint32_t& state) {
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return static_cast<double>(state & 0xffff) / 32768.0 - 1.0;
    }
}
int main() {
    int count = 0, failed = 0;
    const auto check = [&](bool valid, std::string_view label) {
        ++count;
        if (!valid) { std::cerr << "Failed: " << label << '\n'; ++failed; }
    };
    for (const auto rate : {8000u, 44100u, 48000u}) {
        std::uint32_t state = 0x973c34a1U;
        AudioBuffer clean{rate,1,{}}, distorted{rate,1,{}}, noise{rate,1,{}},
            tone{rate,1,{}}, unilateral{rate,1,{}}, stereo{rate,2,{}};
        for (std::size_t i = 0; i < rate / 4; ++i) {
            const auto t = i * (2.0 * std::numbers::pi / rate);
            const double x = (.6 + .35 * std::sin(13*t)) *
                (.45 * std::sin(179*t) + .23 * std::cos(451*t) + .16 * std::sin(723*t));
            // A deterministic surrogate for an amplitude ceiling blurred by residual errors.
            // The actual MP3/AAC round trips are checked separately.
            const auto y = .6 * std::clamp(8*x,-1.,1.) + .018 * randomValue(state);
            clean.samples.push_back(static_cast<float>(x));
            distorted.samples.push_back(static_cast<float>(y));
            noise.samples.push_back(static_cast<float>(.75 * randomValue(state)));
            tone.samples.push_back(static_cast<float>(.8 * std::sin(711*t)));
            unilateral.samples.push_back(static_cast<float>(std::abs(y)));
            stereo.samples.push_back(static_cast<float>(x));
            stereo.samples.push_back(static_cast<float>(y));
        }
        check(!analyze(clean).clipping, "clean modulated signal");
        check(!analyze(noise).clipping, "uniform noise");
        check(!analyze(tone).clipping, "unclipped sine");
        check(!analyze(unilateral).clipping, "one-sided peak concentration");
        auto quality = analyze(distorted);
        check(quality.clipping && quality.fullScaleRatio == 0 && quality.score <= 31., "blurred overload");
        const auto original = analyze(stereo);
        check(original.clipping && original.fullScaleRatio == 0, "overlay in right channel");
        for(std::size_t i=0; i<stereo.samples.size();i+=2)std::swap(stereo.samples[i],stereo.samples[i+1]);
        const auto swapped = analyze(stereo);
        check(swapped.clipping && std::abs(original.score-swapped.score)<1e-8, "channel symmetry");
    }
    std::cout << count << " cluster checks, " << failed << " failures\n";
    return failed != 0;
}
