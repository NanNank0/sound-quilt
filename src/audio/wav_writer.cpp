#include "soundquilt/audio/wav_writer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>

namespace soundquilt {
	namespace {
		void putLittleEndian(unsigned char* destination, std::uint32_t value, unsigned bytes) {
			for (unsigned index = 0; index < bytes; index++) {
				destination[index] = static_cast<unsigned char>(value >> (index * 8));
			}
		}
	}

	bool writeWavePcm16(const std::filesystem::path& path, const AudioBuffer& audio) {
		constexpr auto maxSize = std::numeric_limits<std::uint32_t>::max();
		// 一帧包含所有声道各一个采样，每个 PCM16 采样占 2 字节
		const auto blockAlign = std::uint32_t{audio.channels} * 2;
		const auto byteRate = std::uint64_t{audio.sampleRate} * blockAlign;
		if (audio.channels == 0 || audio.sampleRate == 0 || audio.samples.size() % audio.channels != 0 ||
			blockAlign > std::numeric_limits<std::uint16_t>::max() || byteRate > maxSize ||
			audio.samples.size() > (maxSize - 36) / 2 ||
			!std::ranges::all_of(audio.samples, [](float sample) { return std::isfinite(sample); })) {
			return false;
		}

		// 用独占创建打开目标，已有文件保持原样
#ifdef _WIN32
		auto* file = _wfopen(path.c_str(), L"wbx");
#else
		auto* file = std::fopen(path.c_str(), "wbx");
#endif
		if (!file) {
			return false;
		}

		// 先写固定长度的 PCM 格式头，再顺序写交错样本
		const auto dataSize = static_cast<std::uint32_t>(audio.samples.size() * 2);
		std::array<unsigned char, 44> header{};
		std::copy_n("RIFF", 4, header.data());
		std::copy_n("WAVEfmt ", 8, header.data() + 8);
		std::copy_n("data", 4, header.data() + 36);
		// RIFF 的长度从文件第 8 字节以后开始算，所以是剩下的 36 字节头加采样数据
		putLittleEndian(header.data() + 4, 36 + dataSize, 4);
		putLittleEndian(header.data() + 16, 16, 4);
		putLittleEndian(header.data() + 20, 1, 2);
		putLittleEndian(header.data() + 22, audio.channels, 2);
		putLittleEndian(header.data() + 24, audio.sampleRate, 4);
		putLittleEndian(header.data() + 28, static_cast<std::uint32_t>(byteRate), 4);
		putLittleEndian(header.data() + 32, blockAlign, 2);
		putLittleEndian(header.data() + 34, 16, 2);
		putLittleEndian(header.data() + 40, dataSize, 4);

		bool okay = std::fwrite(header.data(), 1, header.size(), file) == header.size();
		// 用一块固定大小的缓冲区分批转换和写入
		std::array<unsigned char, 8192> samples{};
		for (std::size_t start = 0; okay && start < audio.samples.size();) {
			const auto count = std::min(samples.size() / 2, audio.samples.size() - start);
			for (std::size_t index = 0; index < count; index++) {
				// 把浮点振幅换成 PCM16 整数，负端能到 -32768，正端最多到 32767
				const auto scaled = std::lround(std::clamp(audio.samples[start + index], -1.0f, 1.0f) * 32768.0f);
				const auto sample = static_cast<std::uint16_t>(std::clamp(scaled, -32768L, 32767L));
				putLittleEndian(samples.data() + index * 2, sample, 2);
			}
			okay = std::fwrite(samples.data(), 2, count, file) == count;
			start += count;
		}
		// 关闭文件还会尝试写出剩余的缓冲内容，这里失败也要清掉没写完的文件
		if (std::fclose(file) != 0) {
			okay = false;
		}
		if (!okay) {
			std::error_code ignored;
			std::filesystem::remove(path, ignored);
		}
		return okay;
	}
}
