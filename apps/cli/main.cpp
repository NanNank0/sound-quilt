#include "soundquilt/version.hpp"
#include "soundquilt/audio/audio_quality.hpp"
#include "soundquilt/audio/audio_stitch.hpp"
#include "soundquilt/audio/time_offset.hpp"
#include "soundquilt/audio/wav_reader.hpp"
#include "soundquilt/audio/wav_writer.hpp"
#include "timeline.hpp"

#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

/*
* 这里解释一下，之前学的主要的 main.cpp 大多数都是这样写的：
* #inlcude <bits/stdc++.h>
* using namespace std;
* int main(){
*   return 0;
* }
* 但是 Soundquilt 要从命令行接受一个 WAV 路径来执行
* 所以入口换成了 argc 和 argv 两个参数
* argc 是参数个数，argv 是存参数的列表
* .\soundquilt.exe "D:\录音\现场 01.wav"
* 这样的话用法就是 argc = 2，argv[0] = .\soundquilt.exe ， argv[1] = "D:\录音\现场 01.wav"
*/

namespace {
    template <typename Char>
    std::optional<double> parseSeconds(const Char* input) {
        const std::basic_string text(input);
        std::size_t parsedLength = 0;
        try {
            const auto value = std::stod(text, &parsedLength);
            if (parsedLength == text.size() && std::isfinite(value)) {
                return value;
            }
        } catch (const std::logic_error&) {
            return std::nullopt;
        }
        return std::nullopt;
    }

    int showWaveInfo(const std::filesystem::path& path) {
        const auto audio = soundquilt::readWavePcm16(path);
        if (!audio) {
            std::cerr << "Error: Could not read the file as a complete 16-bit PCM WAV.\n";
            return 1;
        }

        std::cout << "SoundQuilt v" << soundquilt::version() << '\n'
            << "Format: 16-bit PCM\n"
            << "Channels: " << audio->channels << '\n'
            << "Sample rate: " << audio->sampleRate << " Hz\n"
            << "Frames: " << audio->frameCount() << '\n'
            << "Duration: " << std::setprecision(10) << audio->durationSeconds() << " s\n";
        return 0;
    }

    int alignWaveFiles(const std::filesystem::path& firstPath, const std::filesystem::path& secondPath,
        double maxOffsetSeconds) {
        const auto first = soundquilt::readWavePcm16(firstPath);
        if (!first) {
            std::cerr << "Error: Could not read the first file as a complete 16-bit PCM WAV.\n";
            return 1;
        }
        const auto second = soundquilt::readWavePcm16(secondPath);
        if (!second) {
            std::cerr << "Error: Could not read the second file as a complete 16-bit PCM WAV.\n";
            return 1;
        }

        const auto offset = soundquilt::estimateTimeOffset(*first, *second, maxOffsetSeconds);
        if (!offset) {
            std::cerr << "Error: No reliable time offset found within the search range.\n";
            return 1;
        }

        // 正值表示同一个声音在第二份录音里出现得更晚
        std::cout << std::setprecision(10)
            << "Offset: " << offset->seconds() << " s\n"
            << "Offset frames: " << offset->frames << " at " << offset->sampleRate << " Hz\n"
            << "Correlation: " << offset->correlation << '\n'
            << "Overlap: " << offset->overlapSeconds << " s\n";
        if (offset->supportingWindows > 0) {
            std::cout << "Supporting windows: " << offset->supportingWindows << '\n';
        }
        if (offset->driftPpm != 0.0) {
            std::cout << "Clock drift (ppm): " << offset->driftPpm << '\n';
        }
        return 0;
    }

    int analyzeWaveFile(const std::filesystem::path& path, double segmentSeconds) {
        const auto audio = soundquilt::readWavePcm16(path);
        if (!audio) {
            std::cerr << "Error: Could not read the file as a complete 16-bit PCM WAV.\n";
            return 1;
        }

        const auto quality = soundquilt::analyzeAudioQuality(*audio, segmentSeconds);
        if (!quality) {
            std::cerr << "Error: Could not analyze the audio quality.\n";
            return 1;
        }

        // 每段占一行，起止时间从帧数换成秒，频谱数据太少时显示 n/a
        std::cout << "start_s\tend_s\trms_dbfs\tpeak_dbfs\tfull_scale_ratio\tspeech_band_ratio\t"
            << "spectral_flatness\tspeech_ratio\tnoise_ratio\tnoise_dbfs\tscore\tflags\n"
            << std::fixed << std::setprecision(6);
        for (const auto& segment : *quality) {
            const double start = static_cast<double>(segment.startFrame) / audio->sampleRate;
            const double end = static_cast<double>(segment.startFrame + segment.frameCount) / audio->sampleRate;
            std::cout << start << '\t' << end << '\t' << segment.rmsDbfs << '\t'
                << segment.peakDbfs << '\t' << segment.fullScaleRatio << '\t';
            if (segment.spectrum) {
                const auto& spectrum = *segment.spectrum;
                std::cout << spectrum.speechBandRatio << '\t' << spectrum.flatness << '\t'
                    << spectrum.speechActivityRatio << '\t' << spectrum.noiseRatio << '\t';
                if (spectrum.noiseDbfs) {
                    std::cout << *spectrum.noiseDbfs;
                } else {
                    std::cout << "n/a";
                }
            } else {
                std::cout << "n/a\tn/a\tn/a\tn/a\tn/a";
            }

            std::string flags;
            if (segment.quiet) {
                flags += "quiet,";
            }
            if (segment.clipping) {
                flags += "clipping,";
            }
            if (segment.noisy) {
                flags += "noise,";
            }
            if (flags.empty()) {
                flags = "none";
            } else {
                flags.pop_back();
            }
            std::cout << '\t' << segment.score << '\t' << flags << '\n';
        }
        return 0;
    }

    int stitchWaveFiles(const std::filesystem::path& output, const std::vector<std::filesystem::path>& files,
        double maxOffsetSeconds, bool ordered, bool fullTimeline) {
        std::vector<soundquilt::AudioBuffer> recordings;
        recordings.reserve(files.size());
        for (std::size_t index = 0; index < files.size(); index++) {
            auto audio = soundquilt::readWavePcm16(files[index]);
            if (!audio || audio->samples.empty()) {
                std::cerr << "Error: Could not read recording " << index + 1 << " as non-empty 16-bit PCM WAV.\n";
                return 1;
            }
            recordings.push_back(std::move(*audio));
        }

        std::optional<soundquilt::StitchResult> result;
        if (ordered) {
            const auto plan = soundquilt::planOrderedStitch(recordings);
            if (!plan) {
                std::cerr << "Error: Could not plan the ordered recording boundaries.\n";
                return 1;
            }
            result = soundquilt::stitchAligned(recordings, plan->startSeconds, plan->ranges);
            std::cerr << "Ordered join: " << plan->matchedBoundaries << " matched, "
                << recordings.size() - 1 - plan->matchedBoundaries << " direct.\n";
            if (plan->conflictingBoundaries) {
                std::cerr << "Warning: " << plan->conflictingBoundaries
                    << " conflicting boundaries kept uncut. Check for repetitions.\n";
            }
        } else {
            // 对齐缺失时不擅自补零。每轨时钟偏差随起点一同交给渲染器。
            const auto plan = soundquilt::planAlignment(recordings, maxOffsetSeconds);
            std::vector<double> starts;
            starts.reserve(plan.positions.size());
            for (std::size_t index = 0; index < plan.positions.size(); index++) {
                if (!plan.positions[index]) {
                    std::cerr << "Error: Recording " << index + 1 << " could not be aligned with the group.\n";
                    return 1;
                }
                starts.push_back(*plan.positions[index]);
            }
            result = soundquilt::stitchAligned(recordings, starts, {}, plan.driftPpm);
        }
        if (!result) {
            std::cerr << "Error: Could not assemble the recordings as PCM16 WAV.\n";
            return 1;
        }
        if (!soundquilt::writeWavePcm16(output, result->audio)) {
            std::cerr << "Error: Could not create the output WAV. Use a new file path in a writable folder.\n";
            return 1;
        }

        // 输出时间表按成品的时间走，来源编号按命令行里的输入顺序数
        soundquilt::writeTimeline(std::cout, *result, fullTimeline, [](std::optional<std::size_t> source) {
            return source ? std::to_string(*source + 1) : std::string("missing");
        });
        return 0;
    }
}

#ifdef _WIN32   // Windows 特供版
int wmain(int argc, wchar_t* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
    const bool ordered = argc >= 2 && std::filesystem::path(argv[1]) == "join";
    if (ordered || (argc >= 2 && std::filesystem::path(argv[1]) == "stitch")) {
        double maxOffsetSeconds = soundquilt::defaultMaxTimeOffsetSeconds;
        bool fullTimeline = false, explicitRange = false;
        int outputIndex = 2;
        while (outputIndex < argc) {
            const std::filesystem::path option(argv[outputIndex]);
            if (option == "--") {
                ++outputIndex;
                break;
            }
            if (option == "--timeline-full" && !fullTimeline) {
                fullTimeline = true;
                ++outputIndex;
            } else if (option == "--max-offset" && !ordered && !explicitRange) {
                const auto seconds = outputIndex + 1 < argc ? parseSeconds(argv[outputIndex + 1]) : std::nullopt;
                if (!seconds || *seconds < 0.0) {
                    std::cerr << "Error: --max-offset must be a finite, non-negative number.\n";
                    return 2;
                }
                maxOffsetSeconds = *seconds;
                explicitRange = true;
                outputIndex += 2;
            } else if (option.native().starts_with(std::filesystem::path("--").native())) {
                std::cerr << "Error: unexpected or repeated option.\n";
                return 2;
            } else {
                break;
            }
        }
        if (argc < outputIndex + 3) {
            std::cerr << "Usage: soundquilt " << (ordered ? "join" : "stitch [--max-offset seconds]")
                << " [--timeline-full] <output.wav> <first.wav> <second.wav> [...]\n";
            return 2;
        }
        std::vector<std::filesystem::path> inputs;
        for (int index = outputIndex + 1; index < argc; index++) {
            inputs.emplace_back(argv[index]);
        }
        return stitchWaveFiles(std::filesystem::path(argv[outputIndex]), inputs, maxOffsetSeconds, ordered, fullTimeline);
    }

    if (argc == 2 && std::filesystem::path(argv[1]) != "analyze") {
        return showWaveInfo(std::filesystem::path(argv[1]));
    }

    if ((argc == 3 || argc == 4) && std::filesystem::path(argv[1]) == "analyze") {
        const auto segmentSeconds = argc == 4 ? parseSeconds(argv[3])
            : std::optional<double>{soundquilt::defaultQualitySegmentSeconds};
        if (!segmentSeconds || *segmentSeconds <= 0.0) {
            std::cerr << "Error: segment-seconds must be a finite, positive number.\n";
            return 2;
        }
        return analyzeWaveFile(std::filesystem::path(argv[2]), *segmentSeconds);
    }

    if ((argc != 4 && argc != 5) || std::filesystem::path(argv[1]) != "align") {
        std::cerr << "Usage: soundquilt <wav-file>\n"
            << "       soundquilt align <first.wav> <second.wav> [max-offset-seconds]\n"
            << "       soundquilt analyze <wav-file> [segment-seconds]\n"
            << "       soundquilt stitch [--max-offset seconds] [--timeline-full] <output.wav> <first.wav> <second.wav> [...]\n"
            << "       soundquilt join [--timeline-full] <output.wav> <first.wav> <second.wav> [...]\n";
        return 2;
    }

    const auto maxOffsetSeconds = argc == 5 ? parseSeconds(argv[4])
        : std::optional<double>{soundquilt::defaultMaxTimeOffsetSeconds};
    if (!maxOffsetSeconds || *maxOffsetSeconds < 0.0) {
        std::cerr << "Error: max-offset-seconds must be a finite, non-negative number.\n";
        return 2;
    }

    return alignWaveFiles(std::filesystem::path(argv[2]), std::filesystem::path(argv[3]), *maxOffsetSeconds);
}
