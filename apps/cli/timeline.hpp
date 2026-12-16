#pragma once

#include "soundquilt/audio/audio_stitch.hpp"

#include <iomanip>
#include <locale>
#include <ostream>

namespace soundquilt {
    // Keep the three legacy columns first. The optional columns describe the original
    // track interval, linear gain and output-time fades, with ends exclusive.
    template <typename SourceLabel>
    void writeTimeline(std::ostream& output, const StitchResult& result, bool full, SourceLabel label) {
        output.imbue(std::locale::classic());
        output << "start_s\tend_s\tsource";
        if (full) {
            output << "\ttrack_id\tsource_start_s\tsource_end_s\tgain\tfade_in_start_s\tfade_in_end_s"
                << "\tfade_out_start_s\tfade_out_end_s\tdrift_ppm";
        }
        output << '\n' << std::fixed;
        const double rate = result.audio.sampleRate;
        for (const auto& part : result.sections) {
            output << std::setprecision(6) << part.startFrame / rate << '\t'
                << (part.startFrame + part.frameCount) / rate << '\t' << label(part.source);
            if (full && part.source) {
                output << '\t' << *part.source + 1 << std::setprecision(12)
                    << '\t' << part.sourceStartSeconds << '\t' << part.sourceEndSeconds << '\t' << part.gain
                    << '\t' << part.fadeInStartSeconds << '\t' << part.fadeInEndSeconds
                    << '\t' << part.fadeOutStartSeconds << '\t' << part.fadeOutEndSeconds << '\t' << part.driftPpm;
            } else if (full) {
                output << "\t\t\t\t\t\t\t\t\t";
            }
            output << '\n';
        }
    }
}
