#pragma once

#include "desktop_audio.hpp"

#include "soundquilt/audio/audio_stitch.hpp"

#include <QWidget>

namespace soundquilt::desktop {
	class WaveformWidget : public QWidget {
	public:
		explicit WaveformWidget(QWidget* parent = nullptr);

		void setTimeline(const std::vector<RecordingView>& tracks,
			const std::vector<std::optional<double>>& starts);
		void setResult(const StitchResult* result, const std::vector<Peak>* peaks);
		void setPlayhead(std::optional<double> position);
		void setZoom(int zoom);

	protected:
		void paintEvent(QPaintEvent* event) override;

	private:
		void updateSize();
		const std::vector<RecordingView>* tracks_ = nullptr;
		const std::vector<std::optional<double>>* starts_ = nullptr;
		const StitchResult* result_ = nullptr;
		const std::vector<Peak>* resultPeaks_ = nullptr;
		std::optional<double> playhead_;
		int zoom_ = 1;
	};
}
