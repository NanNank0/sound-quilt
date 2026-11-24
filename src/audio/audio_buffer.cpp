#include "soundquilt/audio/audio_buffer.hpp"

/*
* 说明一下，对于一段音频，分为以下几个东西
* Sample（采样点） 		某个声道在某一时刻的振幅
* Sample Rate（采样率）	每秒采集的帧数，例如 48000 Hz
* Channel（声道）		单声道为 1，立体声为 2
* Frame（采样帧）		同一时刻所有声道的采样点集合
* Bit Depth（位深）		单个采样点的量化精度
* 例如立体音频可以交错存储：[L0, R0, L1, R1, L2, R2, ...]
* 这里有六个采样点，但是一共只有三帧，帧数的算法为 {采样点/声道数}
* 而音频时长的计算公式为 {采样点/(声道数*采样率)}
* 这个应该很好理解
*/

namespace soundquilt {
	std::size_t AudioBuffer::frameCount() const noexcept{
		return channels == 0 ? 0 : samples.size() / channels;
	}
	double AudioBuffer::durationSeconds() const noexcept{
		return sampleRate == 0 ? 0.0 :
			static_cast<double>(frameCount()) / sampleRate;	// 注意使用浮点数，因为 samples.size() 返回的是一个 int 类型

	}
}