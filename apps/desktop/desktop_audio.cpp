#include "desktop_audio.hpp"

#include "soundquilt/audio/audio_quality.hpp"
#include "soundquilt/audio/wav_reader.hpp"

#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QEventLoop>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <limits>

namespace soundquilt::desktop {
	std::filesystem::path nativePath(const QString& file) {
#ifdef _WIN32
		return std::filesystem::path(file.toStdWString());
#else
		return std::filesystem::u8path(file.toUtf8().constData());
#endif
	}

	std::optional<AudioBuffer> loadRecording(const QString& file, QString& error) {
		if (auto audio = readWavePcm16(nativePath(file)); audio && !audio->samples.empty()) {
			return audio;
		}

		QAudioDecoder decoder;
		// Qt 分批发出解码信号，这个局部事件循环让导入任务等到读完、出错或超时
		QEventLoop events;
		QTimer timer;
		timer.setSingleShot(true);
		AudioBuffer audio;
		const auto fail = [&](const QString& message) {
			if (!error.isEmpty()) {
				return;
			}
			error = message.isEmpty() ? QStringLiteral("无法解码这份录音") : message;
			decoder.stop();
			events.quit();
		};
		QObject::connect(&timer, &QTimer::timeout, &events, [&] {
			fail(QStringLiteral("解码超时"));
		});
		QObject::connect(&decoder, &QAudioDecoder::finished, &events, &QEventLoop::quit);
		QObject::connect(&decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), &events,
			[&](QAudioDecoder::Error) { fail(decoder.errorString()); });

		// 解码信号在后台任务的事件循环里处理，样本直接存进核心库的缓冲区
		QObject::connect(&decoder, &QAudioDecoder::bufferReady, &events, [&] {
			const auto buffer = decoder.read();
			if (!buffer.isValid() || buffer.sampleCount() == 0) {
				return;
			}
			const auto format = buffer.format();
			if (!format.isValid() || format.channelCount() > std::numeric_limits<std::uint16_t>::max() ||
				format.bytesPerSample() <= 0) {
				fail(QStringLiteral("解码得到的音频格式无效"));
				return;
			}
			// 一个 AudioBuffer 只能用一组采样率和声道数，后续的解码块也要和第一块一致
			const auto rate = static_cast<std::uint32_t>(format.sampleRate());
			const auto channels = static_cast<std::uint16_t>(format.channelCount());
			if (audio.sampleRate != 0 && (audio.sampleRate != rate || audio.channels != channels)) {
				fail(QStringLiteral("录音中途切换了采样率或声道数"));
				return;
			}
			if (buffer.sampleCount() % channels != 0 ||
				static_cast<std::size_t>(buffer.sampleCount()) > audio.samples.max_size() - audio.samples.size()) {
				fail(QStringLiteral("解码得到的采样数据无效或过大"));
				return;
			}
			audio.sampleRate = rate;
			audio.channels = channels;
			const auto* data = buffer.constData<char>();
			for (qsizetype index = 0; index < buffer.sampleCount(); index++) {
				// 根据 Qt 给的采样格式读取每个值，统一转成核心处理用的浮点振幅
				const auto value = format.normalizedSampleValue(data + index * format.bytesPerSample());
				if (!std::isfinite(value)) {
					fail(QStringLiteral("录音含有无效采样"));
					return;
				}
				audio.samples.push_back(std::clamp(value, -1.0f, 1.0f));
			}
			timer.start(30000);
		});

		// 先进入事件循环再开始解码，立即报错时也可以正常退出
		QTimer::singleShot(0, &events, [&] {
			decoder.setSource(QUrl::fromLocalFile(file));
			if (error.isEmpty()) {
				timer.start(30000);
				decoder.start();
			}
		});
		events.exec();
		if (!error.isEmpty()) {
			return std::nullopt;
		}
		if (audio.samples.empty()) {
			error = QStringLiteral("录音没有可用的采样");
			return std::nullopt;
		}
		return audio;
	}

	std::vector<Peak> waveformPeaks(const AudioBuffer& audio) {
		const auto frames = audio.frameCount();
		if (frames == 0) {
			return {};
		}

		// 每份录音最多存三千个峰值桶，缩放和重绘时复用缓存
		const auto bucketCount = std::min<std::size_t>(3000, frames);
		std::vector<Peak> peaks;
		peaks.reserve(bucketCount);
		std::size_t frame = 0;
		std::size_t carry = 0;
		for (std::size_t bucket = 0; bucket < bucketCount; bucket++) {
			auto width = frames / bucketCount;
			carry += frames % bucketCount;
			if (carry >= bucketCount) {
				width++;
				carry -= bucketCount;
			}

			// 每组连续帧取所有声道的最低值和最高值，界面用这两个值画一条竖线
			const auto first = audio.samples.begin() + frame * audio.channels;
			const auto last = first + width * audio.channels;
			const auto [low, high] = std::minmax_element(first, last);
			peaks.push_back({*low, *high});
			frame += width;
		}
		return peaks;
	}

	RecordingView describeRecording(const QString& file, const AudioBuffer& audio) {
		RecordingView view{file, audio.durationSeconds(), waveformPeaks(audio), 0.0, 0};
		const auto quality = analyzeAudioQuality(audio);
		if (quality && audio.frameCount() > 0) {
			for (const auto& segment : *quality) {
				// 按帧数算整轨平均分，最后一段如果更短，分量也相应更小
				view.meanScore += segment.score * static_cast<double>(segment.frameCount);
				if (segment.quiet || segment.clipping || segment.noisy) {
					view.flaggedSegments++;
				}
			}
			view.meanScore /= static_cast<double>(audio.frameCount());
		}
		return view;
	}
}
