#pragma once

#include "soundquilt/audio/audio_buffer.hpp"

#include <filesystem>

namespace soundquilt {
	// 写入新的 PCM16 WAV，路径已存在时返回 false
	bool writeWavePcm16(const std::filesystem::path& path, const AudioBuffer& audio);
}
