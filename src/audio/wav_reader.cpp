#include "soundquilt/audio/wav_reader.hpp"

#include <fstream>
#include <array>
#include <string_view>

/*
* 检查文件是否具有 RIFF/WAVE 标识
* WAV 开头的 12 个字节分别是
* RIFF(四个字节)
* RIFF区块大小（四个字节）
* WAVE（四个字节）
*/

namespace soundquilt {
	bool hasWaveHeader(const std::filesystem::path& path) {
		// 判断能否正常打开
		std::ifstream file(path, std::ios::binary);
		if (!file) return false;

		// 判断是否满 12 个字节
		std::array<char, 12> header{};
		if (!file.read(header.data(), header.size())) return false;
		
		// 校验 RIFF & WAVE 八个特殊字节
		std::string_view view(header.data(), header.size());
		return view.substr(0, 4) == "RIFF"
			&& view.substr(8, 4) == "WAVE";
	}
}