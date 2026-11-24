#pragma once

#include <filesystem>

namespace soundquilt {
	bool hasWaveHeader(const std::filesystem::path& path);	// 这个函数用来检查文件是否有 RIFF/WAVE 标识
}