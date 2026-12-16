#pragma once

#include "soundquilt/audio/audio_buffer.hpp"

#include <cstddef>
#include <optional>
#include <vector>

namespace soundquilt {
	inline constexpr double defaultQualitySegmentSeconds = 1.0;

	struct SegmentSpectrum {
		double speechBandRatio;			// 语音频段能量占整个频谱的比例
		double flatness;				// 频谱有多平，越接近 1 越像均匀的宽带噪声
		double speechActivityRatio;		// 符合语音频谱特征的短窗占了这段多少时间
		double noiseRatio;				// 符合宽带噪声特征的短窗占了这段多少时间
		std::optional<double> noiseDbfs;	// 只在有噪声候选短窗时估算其平均电平
	};

	struct SegmentQuality {
		std::size_t startFrame;					// 从原始录音的哪一帧开始
		std::size_t frameCount;					// 尾段按实际剩余帧数记录
		double rmsDbfs;							// 整段的有效电平，全零时是负无穷
		double peakDbfs;						// 所有声道中绝对值最大的采样点
		double fullScaleRatio;					// 到达数字满幅的样本占比，用来提示削波风险
		std::optional<SegmentSpectrum> spectrum;	// 太短或没有可分析的频谱时留空
		double score;							// 0 到 100，按电平、满幅和噪声估计计算
		bool quiet;
		bool clipping;
		bool noisy;
	};

	// 按时间切段后逐段分析，空录音返回空列表，参数或样本有问题时返回 nullopt
	std::optional<std::vector<SegmentQuality>> analyzeAudioQuality(
		const AudioBuffer& audio, double segmentSeconds = defaultQualitySegmentSeconds);

	// 仅比较已对齐的交集。a[i] 与 b[i] 覆盖相同时间段，但 startFrame 相对于各自音轨。
	// 评分片段应各自连续；仅修正 score，保留原始单轨检测字段。
	void refinePairedQuality(const AudioBuffer& first, const AudioBuffer& second,
		std::vector<SegmentQuality>& a, std::vector<SegmentQuality>& b);
}
