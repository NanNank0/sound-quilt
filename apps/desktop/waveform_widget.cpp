#include "waveform_widget.hpp"

#include <QFileInfo>
#include <QFontMetrics>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>

namespace soundquilt::desktop {
	namespace {
		constexpr int headerHeight = 32;
		constexpr int trackHeight = 65;
		constexpr int labelWidth = 152;
		const std::array<QColor, 5> trackColors{
			QColor("#59d8bb"), QColor("#a7a6ff"), QColor("#79b8ff"), QColor("#eed092"), QColor("#e39bb8"),
		};
	}

	WaveformWidget::WaveformWidget(QWidget* parent) : QWidget(parent) {
		setObjectName(QStringLiteral("waveform"));
		updateSize();
	}

	void WaveformWidget::setTimeline(const std::vector<RecordingView>& tracks,
		const std::vector<std::optional<double>>& starts) {
		tracks_ = &tracks;
		starts_ = &starts;
		updateSize();
	}

	void WaveformWidget::setResult(const StitchResult* result, const std::vector<Peak>* peaks) {
		result_ = result;
		resultPeaks_ = peaks;
		updateSize();
	}

	void WaveformWidget::setPlayhead(std::optional<double> position) {
		playhead_ = position;
		update();
	}

	void WaveformWidget::setZoom(int zoom) {
		zoom_ = zoom;
		updateSize();
	}

	void WaveformWidget::updateSize() {
		const auto rows = tracks_ ? static_cast<int>(tracks_->size()) : 0;
		setMinimumSize(660 * zoom_, headerHeight + std::max(2, rows + (result_ ? 1 : 0)) * trackHeight);
		update();
	}

	void WaveformWidget::paintEvent(QPaintEvent* event) {
		Q_UNUSED(event);
		QPainter painter(this);
		painter.fillRect(rect(), QColor("#111821"));
		if (!tracks_ || tracks_->empty()) {
			painter.setPen(QColor("#98a9bc"));
			painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("导入录音后在这里查看多轨波形"));
			return;
		}

		double earliest = 0.0;
		double latest = 0.0;
		for (std::size_t index = 0; index < tracks_->size(); index++) {
			const auto start = (*starts_)[index].value_or(0.0);
			earliest = std::min(earliest, start);
			const auto& track = (*tracks_)[index];
			latest = std::max(latest, start + track.duration / (1.0 + track.driftPpm * 1e-6));
		}
		const auto span = std::max(latest - earliest, 0.01);
		const auto plotWidth = std::max(1, width() - labelWidth - 18);
		// 轨道、刻度和播放线都用这套换算，把时间轴上的秒数变成横坐标
		const auto x = [&](double seconds) { return labelWidth + (seconds - earliest) / span * plotWidth; };
		const auto row = [&](int index, const QString& name, double start, double length,
			const std::vector<Peak>& peaks, const QColor& color, bool placed) {
			const auto top = headerHeight + index * trackHeight;
			painter.fillRect(QRect(0, top, width(), trackHeight - 1), QColor(index % 2 == 0 ? "#18222e" : "#151f2b"));
			painter.setPen(QColor("#e1eaf4"));
			const auto label = painter.fontMetrics().elidedText(name, Qt::ElideRight, labelWidth - 20);
			painter.drawText(QRect(12, top + 9, labelWidth - 20, 19), Qt::AlignVCenter, label);
			painter.setPen(QColor("#95a8bb"));
			painter.drawText(QRect(12, top + 31, labelWidth - 20, 18), Qt::AlignVCenter,
				placed ? QStringLiteral("%1 s").arg(start, 0, 'f', 3) : QStringLiteral("未定位"));
			const auto left = x(start);
			const auto right = x(start + length);
			const auto middle = top + trackHeight / 2;
			QColor fill(color);
			fill.setAlpha(placed ? 40 : 20);
			painter.fillRect(QRectF(left, top + 5, std::max(1.0, right - left), trackHeight - 11), fill);
			QColor ink(color);
			ink.setAlpha(placed ? 220 : 105);
			painter.setPen(ink);
			const auto count = static_cast<double>(peaks.size());
			for (std::size_t index = 0; index < peaks.size(); index++) {
				const auto column = left + (right - left) * (index + 0.5) / count;
				painter.drawLine(QPointF(column, middle - peaks[index].maximum * 24.0),
					QPointF(column, middle - peaks[index].minimum * 24.0));
			}
		};

		for (std::size_t index = 0; index < tracks_->size(); index++) {
			const auto& track = (*tracks_)[index];
			const auto start = (*starts_)[index];
			// 未定位的轨道先画在 0 秒处，真正的起始位置仍然留空
			row(static_cast<int>(index), track.displayName, start.value_or(0.0), track.duration / (1.0 + track.driftPpm * 1e-6),
				track.peaks, trackColors[index % trackColors.size()], start.has_value());
		}
		if (result_ && resultPeaks_) {
			const auto index = static_cast<int>(tracks_->size());
			row(index, QStringLiteral("拼接预览"), result_->timelineStartSeconds, result_->audio.durationSeconds(),
				*resultPeaks_, QColor("#83e2c9"), true);
			const auto bottom = headerHeight + (index + 1) * trackHeight - 3;
			const auto rate = static_cast<double>(result_->audio.sampleRate);
			for (const auto& section : result_->sections) {
				// 选段记录的是成品内的帧数，加上成品起点才能画回共同时间轴
				const auto start = result_->timelineStartSeconds + section.startFrame / rate;
				const auto end = start + section.frameCount / rate;
				const auto color = section.source ? trackColors[*section.source % trackColors.size()] : QColor("#ec937d");
				painter.fillRect(QRectF(x(start), bottom - 4, std::max(1.0, x(end) - x(start)), 4), color);
			}
		}

		const auto approximate = span / std::max(2, plotWidth / 120);
		const auto unit = std::pow(10.0, std::floor(std::log10(approximate)));
		const auto ratio = approximate / unit;
		const auto tick = unit * (ratio <= 1.0 ? 1.0 : ratio <= 2.0 ? 2.0 : ratio <= 5.0 ? 5.0 : 10.0);
		for (auto time = std::ceil(earliest / tick) * tick; time - earliest <= span; time += tick) {
			const auto column = x(time);
			painter.setPen(QColor(98, 119, 142, 60));
			painter.drawLine(QPointF(column, headerHeight), QPointF(column, height()));
			painter.setPen(QColor("#b2c2d4"));
			painter.drawText(QPointF(column + 4, 21), QStringLiteral("%1 s").arg(time, 0, 'g', 5));
		}
		if (playhead_ && *playhead_ >= earliest && *playhead_ <= latest) {
			painter.setPen(QPen(QColor("#f2dd92"), 2));
			painter.drawLine(QPointF(x(*playhead_), headerHeight), QPointF(x(*playhead_), height()));
		}
	}
}
