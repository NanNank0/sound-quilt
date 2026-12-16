#pragma once

#include "session_plan.hpp"
#include "waveform_widget.hpp"

#include <QFutureWatcher>
#include <QMainWindow>
#include <QPromise>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>
#include <memory>
#include <variant>

class QAudioOutput;
class QCloseEvent;
class QDoubleSpinBox;
class QLabel;
class QMediaPlayer;
class QProgressBar;
class QPushButton;
class QSlider;
class QTableWidget;
class QTableWidgetItem;

namespace soundquilt::desktop {
	class MainWindow : public QMainWindow {
	public:
		MainWindow();
		~MainWindow() override;

		void importFiles(const QStringList& files);
		void autoAlign();
		void joinInOrder();
		void makePreview();
		void exportWaveFile(const QString& path);
		void exportTimeline(const QString& path);
		bool busy() const noexcept { return busy_ || plan_.pending(); }

	protected:
		void closeEvent(QCloseEvent* event) override;

	private:
		struct LoadedTrack {
			AudioBuffer audio;
			RecordingView view;
		};
		struct Rendered {
			std::shared_ptr<const StitchResult> result;
			std::vector<Peak> peaks;
			QString previewPath;
		};
		struct TaskResult {
			QString status;
			std::variant<std::monostate, std::vector<LoadedTrack>, AlignmentPlan, OrderedStitchPlan, Rendered> value{};
		};
		using Task = std::function<TaskResult(QPromise<TaskResult>&)>;

		void startTask(const QString& status, int steps, Task task);
		void finishTask();
		void refreshActions();
		void rebuildTrackTable();
		void rebuildSections();
		void editStart(QTableWidgetItem* item);
		void restoreWholeTracks();
		void removeSelected();
		void moveSelected(int offset);
		void listChanged(const QString& status);
		void invalidateResult();
		void playFile(const QString& path, double timelineStart, double driftPpm = 0.0);
		void playSelected();
		QString sourceName(std::optional<std::size_t> source) const;

		// 手调起点跟随文件。接缝由当前列表的相邻关系决定。
		std::shared_ptr<std::vector<AudioBuffer>> audio_ = std::make_shared<std::vector<AudioBuffer>>();
		std::vector<RecordingView> tracks_;
		SessionPlan plan_;
		QString rejoinReason_;
		QFutureWatcher<TaskResult> watcher_;
		QTemporaryDir temporary_;
		Rendered rendered_;
		unsigned previewSerial_ = 0;
		bool busy_ = false;
		double playerOrigin_ = 0.0;
		double playerRate_ = 1.0;

		WaveformWidget* waveform_ = nullptr;
		QTableWidget* tracksTable_ = nullptr;
		QTableWidget* sectionsTable_ = nullptr;
		QLabel* status_ = nullptr;
		QProgressBar* progress_ = nullptr;
		QDoubleSpinBox* search_ = nullptr;
		QMediaPlayer* player_ = nullptr;
		QAudioOutput* output_ = nullptr;
		QSlider* seek_ = nullptr;
		QPushButton* import_ = nullptr;
		QPushButton* remove_ = nullptr;
		QPushButton* moveUp_ = nullptr;
		QPushButton* moveDown_ = nullptr;
		QPushButton* order_ = nullptr;
		QPushButton* restore_ = nullptr;
		QPushButton* align_ = nullptr;
		QPushButton* render_ = nullptr;
		QPushButton* playTrack_ = nullptr;
		QPushButton* playResult_ = nullptr;
		QPushButton* stop_ = nullptr;
		QPushButton* save_ = nullptr;
		QPushButton* saveTimeline_ = nullptr;
	};
}
