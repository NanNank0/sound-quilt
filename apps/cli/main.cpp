#include "soundquilt/version.hpp"
#include "soundquilt/audio/audio_buffer.hpp"
#include "soundquilt/audio/wav_reader.hpp"
#include <iostream>

int main() {
	soundquilt::AudioBuffer test;
	test.sampleRate = 48000;
	test.channels = 2;
	test.samples.resize(24000);
	
	std::cout << "SoundQuilt v" << soundquilt::version() << '\n';
	std::cout << "Frames :" << test.frameCount() << '\n';
	std::cout << "Duration :" << test.durationSeconds() << '\n';
	
	std::cout << "Can open?" << soundquilt::hasWaveHeader(R"(C:\Windows\Media\Alarm01.wav)") << '\n';
	return 0;
}