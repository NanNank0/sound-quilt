#include "soundquilt/audio/audio_stitch.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace soundquilt;
namespace {
void expect(bool ok, const char* label) {
    if (!ok) throw std::runtime_error(label);
}
bool near(double a, double b) { return std::abs(a-b)<1.e-8; }
AudioBuffer constant(std::size_t frames, float value) {
    return {8000,1,std::vector<float>(frames,value)};
}
}
int main() try {
    // Clock correction must alter the rendered time grid, not just the reported offset.
    auto longTrack=constant(80008, 0.2f);
    longTrack.samples[70007]=0.50f;
    const std::array one{longTrack};
    const auto r=stitchAligned(one,std::array{0.0},{},std::array{100.0}).value();
    expect(r.audio.frameCount()==80000 && std::abs(r.audio.samples[70000]-0.50f)<1.e-6f,"clock scaling");
    expect(near(r.sections.front().sourceEndSeconds,10.001) && near(r.sections.front().driftPpm,100),"source clock fields");
    expect(!stitchAligned(one,std::array{0.0},{},std::array{0.,1.}),"reject wrong slope count");
    expect(!stitchAligned(one,std::array{0.0},{},std::array{std::numeric_limits<double>::quiet_NaN()}),"reject invalid slope");
    const std::array pair{constant(8000,.2f),constant(8000,.2f)};
    const std::array ranges{StitchRange{1600,6400},StitchRange{3200,8000}};
    const auto trimmed=stitchAligned(pair,std::array{-0.2,0.2},ranges).value();
    expect(trimmed.sections.size()==2,"two sources");
    const auto& a=trimmed.sections[0];const auto& b=trimmed.sections[1];
    expect(near(a.sourceStartSeconds,.2)&&near(a.sourceEndSeconds,.8)&&near(b.sourceStartSeconds,.4)&&near(b.sourceEndSeconds,1.),"source trim");
    expect(near(a.fadeOutStartSeconds,.595)&&near(a.fadeOutEndSeconds,.6)&&near(b.fadeInStartSeconds,.6)&&near(b.fadeInEndSeconds,.605),"ordered fades");
    expect(near(a.gain,1.)&&near(b.gain,1.),"linear gain");
    const auto blend=stitchAligned(pair,std::array{0.0,0.5}).value();
    expect(blend.sections.size()==2,"overlap sources");
    const auto& c=blend.sections[0];const auto& d=blend.sections[1];
    expect(near(c.fadeOutStartSeconds,d.fadeInStartSeconds)&&near(c.fadeOutEndSeconds,d.fadeInEndSeconds)&&
        c.fadeOutEndSeconds>c.fadeOutStartSeconds,"crossfade interval both sources");
    AudioBuffer stereo{8000,2,{}};
    for(int i=0;i<8000;++i) {
        stereo.samples.push_back(.25f);stereo.samples.push_back(-.1f);
    }
    const auto keep=stitchAligned(std::array{constant(8000,0.f),stereo},std::array{0.,0.}).value();
    expect(keep.audio.channels==2 && keep.sections.size()==1 && keep.sections[0].source==1 &&
        keep.audio.samples==stereo.samples,"unused mono must not collapse stereo");
    const auto old=planAlignment(std::array{constant(1600,0.f),constant(1600,0.f)});
    expect(old.driftPpm.size()==2 && old.driftPpm.front()==0. && !old.positions[1],"missing alignment");
    std::cout<<"Timing, source intervals, fades and stereo checks passed\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
