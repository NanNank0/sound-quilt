#include "soundquilt/version.hpp"
#include "soundquilt/audio/wav_reader.hpp"

#include <filesystem>
#include <iomanip>
#include <iostream>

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

#ifdef _WIN32   // Windows 特供版
int wmain(int argc, wchar_t* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
    if (argc != 2) {
        std::cerr << "Usage: soundquilt <wav-file>\n";
        return 2;
    }

    const std::filesystem::path path(argv[1]);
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
