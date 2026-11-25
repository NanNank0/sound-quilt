#include "soundquilt/version.hpp"
#include "soundquilt/audio/time_offset.hpp"
#include "soundquilt/audio/wav_reader.hpp"

#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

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
        return 0;
    }
}

#ifdef _WIN32   // Windows 特供版
int wmain(int argc, wchar_t* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
    if (argc == 2) {
        return showWaveInfo(std::filesystem::path(argv[1]));
    }

    if ((argc != 4 && argc != 5) || std::filesystem::path(argv[1]) != "align") {
        std::cerr << "Usage: soundquilt <wav-file>\n"
            << "       soundquilt align <first.wav> <second.wav> [max-offset-seconds]\n";
        return 2;
    }

    double maxOffsetSeconds = soundquilt::defaultMaxTimeOffsetSeconds;
    if (argc == 5) {
        const std::basic_string seconds(argv[4]);
        std::size_t parsedLength = 0;
        try {
            maxOffsetSeconds = std::stod(seconds, &parsedLength);
        } catch (const std::logic_error&) {
            parsedLength = 0;
        }
        if (parsedLength == 0 || parsedLength != seconds.size() ||
            !std::isfinite(maxOffsetSeconds) || maxOffsetSeconds < 0.0) {
            std::cerr << "Error: max-offset-seconds must be a finite, non-negative number.\n";
            return 2;
        }
    }

    return alignWaveFiles(std::filesystem::path(argv[2]), std::filesystem::path(argv[3]), maxOffsetSeconds);
}
