#include "soundquilt/audio/wav_reader.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string_view>
#include <vector>

/*
* 检查文件是否具有 RIFF/WAVE 标识
* WAV 开头的 12 个字节分别是
* RIFF(四个字节)
* RIFF区块大小（四个字节）
* WAVE（四个字节）
*/

namespace soundquilt {
	// 解码函数先定义，后面的 static_assert 就能在编译时直接调用它
	namespace {
		// 作为匿名 namespace 只让本文件的函数调用
		constexpr std::uint32_t decodeUint32LE(const char* bytes) noexcept {
			// 先转成 unsigned char，得到 0 到 255 的字节值，再转成 32 位来做左移
			const auto b0 = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[0]));
			const auto b1 = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[1]));
			const auto b2 = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[2]));
			const auto b3 = static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[3]));

			// 这里的逻辑是将第 i 个字节左移 8i 位然后全部按位或起来
			return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
		}

		// 这个是 uint16_t 的，逻辑相同
		constexpr std::uint16_t decodeUint16LE(const char* bytes) noexcept {
			const auto b0 = static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[0]));
			const auto b1 = static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[1]));
			return b0 | (b1 << 8);
		}

		// 编译时测试
		static_assert(decodeUint32LE("\x34\x00\x00\x00") == 52u);
		static_assert(decodeUint32LE("\x78\x56\x34\xF2") == 0xF2345678u);
		static_assert(decodeUint16LE("\x10\x00") == 16u);
		static_assert(decodeUint16LE("\x34\xF2") == 0xF234u);

		constexpr std::size_t waveHeaderSize = 12;

		// 从当前文件位置读 12 字节，读满且两个标记都对，就把 RIFF 长度交给调用者
		// 返回 nullopt 表示这一步失败，返回的长度就算是 0 也是一个读到的值
		std::optional<std::uint32_t> readWaveRiffSize(std::istream& file) {
			std::array<char, waveHeaderSize> header{};
			if (!file.read(header.data(), header.size())) {
				return std::nullopt;
			}

			const std::string_view view(header.data(), header.size());
			if (view.substr(0, 4) != "RIFF" || view.substr(8, 4) != "WAVE") {
				return std::nullopt;
			}

			// 中间四个字节从偏移 4 开始，还是用上面的小端函数来解码
			return decodeUint32LE(header.data() + 4);
		}

		std::optional<std::vector<WaveChunk>> scanWaveChunks(std::istream& file) {
			const auto riffSize = readWaveRiffSize(file);
			if (!riffSize) {
				return std::nullopt;
			}

			// RIFF 长度从偏移 8 的 WAVE 开始数，所以容器的结束位置是 8 + riffSize
			// 先用 64 位再加 8，避免长度接近 4 GiB 时加法溢出
			const auto riffEnd = std::uint64_t{8} + *riffSize;
			// RIFF 至少要把 4 个字节的 WAVE 标记算进去
			if (riffEnd < waveHeaderSize) {
				return std::nullopt;
			}

			// 先移到文件末尾，用 tellg 取实际大小。RIFF 声明得比这还长，说明文件没这么多字节
			file.seekg(0, std::ios::end);
			const std::streamoff fileSize = file.tellg();
			if (fileSize < 0 || static_cast<std::uint64_t>(fileSize) < riffEnd) {
				return std::nullopt;
			}
			// 查完大小再跳回偏移 12，也就是第一个子块头的位置
			if (!file.seekg(static_cast<std::streamoff>(waveHeaderSize), std::ios::beg)) {
				return std::nullopt;
			}

			// 每轮复用这个 8 字节数组，前 4 字节是块 ID，后 4 字节是块数据长度
			std::array<char, 8> chunkHeader{};
			std::vector<WaveChunk> chunks;
			// 从当前文件位置到 RIFF 末尾还剩多少字节
			auto remainingBytes = riffEnd - waveHeaderSize;
			while (remainingBytes != 0) {
				// 边界里面要先放得下这个 8 字节块头，才能接着从文件里读
				if (remainingBytes < chunkHeader.size() ||
					!file.read(chunkHeader.data(), chunkHeader.size())) {
					return std::nullopt;
				}
				// 块头读完，剩余长度先扣掉这 8 字节
				remainingBytes -= chunkHeader.size();

				// 扣掉 8 字节后作为第三个字段放进 chunks
				const auto dataOffset = riffEnd - remainingBytes;

				const auto chunkSize = decodeUint32LE(chunkHeader.data() + 4);
				// chunkSize 只数数据字节。数据长度是奇数时，往下跳还要多算 1 字节填充
				const auto paddedSize = std::uint64_t{chunkSize} + (chunkSize % 2);
				// 把数据和填充一起算进去，确认这次跳转还在 RIFF 范围内，再跳到下一块
				if (paddedSize > remainingBytes ||
					!file.seekg(static_cast<std::streamoff>(paddedSize), std::ios::cur)) {
					return std::nullopt;
				}

				// 记下块 ID 和长度字段里的值，填充只在移动文件位置时用
				chunks.push_back({
					{chunkHeader[0], chunkHeader[1], chunkHeader[2], chunkHeader[3]},
					chunkSize,
					dataOffset,
				});
				// 文件位置向前跳了多少，就扣掉多少，刚好扣到 0 就读完整个容器
				remainingBytes -= paddedSize;
			}

			return chunks;
		}

		std::optional<WaveInfo> parseWaveInfo(std::istream& file) {

			// 先沿着 RIFF 扫一遍，拿到每个块的位置和大小，后面用同一个文件流回去读 fmt
			const auto chunks = scanWaveChunks(file);
			if (!chunks) {
				return std::nullopt;
			}

			// 找到第一个 fmt 和第一个 data，其他块沿用刚才的扫描结果跳过
			const WaveChunk* formatChunk = nullptr;
			const WaveChunk* dataChunk = nullptr;
			for (const auto& chunk : *chunks) {
				const std::string_view id(chunk.id.data(), chunk.id.size());
				if (!formatChunk && id == "fmt ") {
					formatChunk = &chunk;
				} else if (!dataChunk && id == "data") {
					dataChunk = &chunk;
				}
				if (formatChunk && dataChunk) {
					break;
				}
			}

			// fmt 的前 16 字节就是六个基础字段，块长一点也只需要读这 16 字节
			std::array<char, 16> formatBytes{};
			if (!formatChunk || !dataChunk || formatChunk->size < formatBytes.size()) {
				return std::nullopt;
			}

			// dataOffset 是从文件开头算的，所以 seekg 用 beg
			if (!file.seekg(static_cast<std::streamoff>(formatChunk->dataOffset), std::ios::beg) ||
				!file.read(formatBytes.data(), formatBytes.size())) {
				return std::nullopt;
			}

			// 下面加的偏移都以 fmt 数据开头为 0，2 字节和 4 字节的字段用各自的小端函数
			return WaveInfo{
				.formatTag = decodeUint16LE(formatBytes.data()),
				.channels = decodeUint16LE(formatBytes.data() + 2),
				.sampleRate = decodeUint32LE(formatBytes.data() + 4),
				.byteRate = decodeUint32LE(formatBytes.data() + 8),
				.blockAlign = decodeUint16LE(formatBytes.data() + 12),
				.bitsPerSample = decodeUint16LE(formatBytes.data() + 14),
				.dataOffset = dataChunk->dataOffset,
				.dataSize = dataChunk->size,
			};
		}
	}

	bool hasWaveHeader(const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		// 检查结果里面有没有值
		return readWaveRiffSize(file).has_value();
	}

	std::optional<std::vector<WaveChunk>> readWaveChunks(const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		return scanWaveChunks(file);
	}

	std::optional<WaveInfo> readWaveInfo(const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		return parseWaveInfo(file);
	}

	std::optional<AudioBuffer> readWavePcm16(const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		const auto info = parseWaveInfo(file);
		// 格式编号 1 是普通 PCM，这一步只解码其中的 16 位样本
		if (!info || info->formatTag != 1 || info->bitsPerSample != 16 ||
			info->channels == 0 || info->sampleRate == 0) {
			return std::nullopt;
		}

		// 每个采样点占 2 字节，一帧里面有各个声道在同一时刻的采样点
		constexpr std::uint32_t bytesPerSample = 2;
		const auto bytesPerFrame = std::uint32_t{info->channels} * bytesPerSample;
		const auto expectedByteRate = std::uint64_t{info->sampleRate} * bytesPerFrame;
		// 数据长度要恰好包含整数帧，头里记的每帧和每秒字节数也要对得上
		if (info->blockAlign != bytesPerFrame || info->byteRate != expectedByteRate ||
			info->dataSize % bytesPerFrame != 0) {
			return std::nullopt;
		}

		// 用刚才查到的 data 位置跳到第一个采样点
		if (!file.seekg(static_cast<std::streamoff>(info->dataOffset), std::ios::beg)) {
			return std::nullopt;
		}

		AudioBuffer audio;
		audio.sampleRate = info->sampleRate;
		audio.channels = info->channels;
		const auto sampleCount = info->dataSize / bytesPerSample;
		if (sampleCount > audio.samples.max_size()) {
			return std::nullopt;
		}
		audio.samples.reserve(sampleCount);

		// 分批读 data，每批都是偶数字节，正好在一个采样点结束的位置停下
		std::array<char, 4096> sampleBytes{};
		std::size_t remainingBytes = info->dataSize;
		while (remainingBytes != 0) {
			const auto bytesToRead = std::min(remainingBytes, sampleBytes.size());
			if (!file.read(sampleBytes.data(), static_cast<std::streamsize>(bytesToRead))) {
				return std::nullopt;
			}

			for (std::size_t offset = 0; offset < bytesToRead; offset += bytesPerSample) {
				const auto raw = decodeUint16LE(sampleBytes.data() + offset);
				// 最高位为 1 的是负数，比如 0xFFFF 减去 0x10000，就还原出 -1
				const auto value = raw < 0x8000u ? std::int32_t{raw} : std::int32_t{raw} - 0x10000;
				// 除以 32768，把 -32768 映射到 -1，按文件顺序存，立体声还是 L、R 交错
				audio.samples.push_back(static_cast<float>(value) / 32768.0f);
			}
			remainingBytes -= bytesToRead;
		}

		return audio;
	}
}
