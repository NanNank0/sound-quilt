#pragma once

#include "soundquilt/audio/audio_buffer.hpp"

#include <QString>

#include <filesystem>
#include <optional>
#include <vector>

namespace soundquilt::desktop {
	struct Peak {
		float minimum;
		float maximum;
	};

	struct RecordingView {
		QString file;
		double duration;
		std::vector<Peak> peaks;
		double meanScore;
		std::size_t flaggedSegments;
		QString displayName;
		double driftPpm = 0.0;
	};

	std::filesystem::path nativePath(const QString& file);
	std::optional<AudioBuffer> loadRecording(const QString& file, QString& error);
	std::vector<Peak> waveformPeaks(const AudioBuffer& audio);
	RecordingView describeRecording(const QString& file, const AudioBuffer& audio);
}
