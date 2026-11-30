#pragma once

#include "soundquilt/audio/audio_buffer.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace soundquilt {
	struct WaveChunk {
		std::array<char, 4> id;	// 块的 4 字节标记，比如 "fmt " 末尾还有一个空格
		std::uint32_t size;	// 块头记录的数据长度，单位是字节
		std::uint64_t dataOffset;	// 数据从文件的哪个字节开始
	};

	struct WaveInfo {
		std::uint16_t formatTag;		// 音频格式编号，1 代表 PCM
		std::uint16_t channels;		// 声道数
		std::uint32_t sampleRate;	// 每秒采集多少帧
		std::uint32_t byteRate;		// 平均每秒的音频数据字节数
		std::uint16_t blockAlign;	// PCM 里是一帧音频占多少字节
		std::uint16_t bitsPerSample;	// 每个采样点的位数
		std::uint64_t dataOffset;	// data 块的音频数据从文件的哪个字节开始
		std::uint32_t dataSize;		// data 块里有多少字节的音频数据
	};

	bool hasWaveHeader(const std::filesystem::path& path);	// 这个函数用来检查文件是否有 RIFF/WAVE 标识

	// 按文件顺序拿到各个顶层子块，文件读不了或者块的范围有问题时返回 nullopt
	std::optional<std::vector<WaveChunk>> readWaveChunks(const std::filesystem::path& path);

	// 读取 fmt 的基本字段，记录 data 的位置和长度，读不到就返回 nullopt
	std::optional<WaveInfo> readWaveInfo(const std::filesystem::path& path);

	// 把 16 位 PCM 读进 AudioBuffer，遇到格式不支持或数据有问题时返回 nullopt
	std::optional<AudioBuffer> readWavePcm16(const std::filesystem::path& path);
}
