#include "main_window.hpp"
#include "../cli/timeline.hpp"

#include "soundquilt/audio/wav_writer.hpp"
#include "soundquilt/version.hpp"

#include <QAbstractItemView>
#include <QAudioDevice>
#include <QAudioOutput>
#include <QComboBox>
#include <QCloseEvent>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QHash>
#include <QLabel>
#include <QMediaPlayer>
#include <QMediaDevices>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <sstream>
#include <utility>

namespace soundquilt::desktop {
	namespace {
		QTableWidgetItem* labelItem(const QString& text) {
			auto* item = new QTableWidgetItem(text);
			item->setFlags(item->flags() & ~Qt::ItemIsEditable);
			return item;
		}

		QString seconds(double time) {
			return QString::number(time, 'f', 6);
		}
	}

	MainWindow::MainWindow() {
		setWindowTitle(QStringLiteral("SoundQuilt 声织"));
		resize(1120, 770);
		setMinimumSize(760, 600);

		auto* content = new QWidget(this);
		setCentralWidget(content);
		auto* layout = new QVBoxLayout(content);
		layout->setContentsMargins(20, 16, 20, 16);
		layout->setSpacing(10);
		auto* heading = new QLabel(QStringLiteral("SoundQuilt  声织"), content);
		heading->setObjectName(QStringLiteral("heading"));
		auto* titleRow = new QHBoxLayout;
		titleRow->addWidget(heading);
		titleRow->addStretch();
		layout->addLayout(titleRow);

		const auto button = [this, content](QHBoxLayout* row, const QString& text, const char* name, auto action) {
			auto* control = new QPushButton(text, content);
			control->setObjectName(QString::fromLatin1(name));
			connect(control, &QPushButton::clicked, this, action);
			row->addWidget(control);
			return control;
		};
		restore_ = button(titleRow, QStringLiteral("恢复整轨"), "restoreWholeTracks", [this] { restoreWholeTracks(); });
		restore_->setToolTip(QStringLiteral("撤销裁切和时钟校正，按当前列表完整排列所有录音，可双击起点再调整"));
		auto* tools = new QHBoxLayout;
		layout->addLayout(tools);
		import_ = button(tools, QStringLiteral("导入录音"), "import", [this] {
			const auto files = QFileDialog::getOpenFileNames(this, QStringLiteral("导入录音"), {},
				QStringLiteral("音频 (*.wav *.mp3 *.m4a *.aac *.flac *.ogg);;所有文件 (*)"));
			if (!files.isEmpty()) {
				importFiles(files);
			}
		});
		remove_ = button(tools, QStringLiteral("移除所选"), "remove", [this] { removeSelected(); });
		moveUp_ = button(tools, QStringLiteral("↑"), "moveUp", [this] { moveSelected(-1); });
		moveDown_ = button(tools, QStringLiteral("↓"), "moveDown", [this] { moveSelected(1); });
		moveUp_->setToolTip(QStringLiteral("所选轨道上移"));
		moveDown_->setToolTip(QStringLiteral("所选轨道下移"));
		order_ = button(tools, QStringLiteral("按顺序接续"), "inOrder", [this] { joinInOrder(); });
		order_->setToolTip(QStringLiteral("按列表顺序接续，识别到首尾重复时只保留一份"));
		align_ = button(tools, QStringLiteral("自动对齐"), "align", [this] { autoAlign(); });
		tools->addWidget(new QLabel(QStringLiteral("搜索范围 ±"), content));
		search_ = new QDoubleSpinBox(content);
		search_->setObjectName(QStringLiteral("searchRange"));
		search_->setRange(0, 3600);
		search_->setDecimals(2);
		search_->setValue(defaultMaxTimeOffsetSeconds);
		search_->setSuffix(QStringLiteral(" s"));
		tools->addWidget(search_);
		tools->addStretch();
		render_ = button(tools, QStringLiteral("生成拼接"), "render", [this] { makePreview(); });

		auto* splitter = new QSplitter(Qt::Vertical, content);
		layout->addWidget(splitter, 1);
		tracksTable_ = new QTableWidget(0, 5, splitter);
		tracksTable_->setObjectName(QStringLiteral("tracks"));
		tracksTable_->setHorizontalHeaderLabels({
			QStringLiteral("录音"), QStringLiteral("时长 (秒)"), QStringLiteral("起点 (秒，可编辑)"),
			QStringLiteral("均分"), QStringLiteral("异常段数"),
		});
		tracksTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
		tracksTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
		tracksTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
		tracksTable_->setSelectionMode(QAbstractItemView::SingleSelection);
		tracksTable_->setAlternatingRowColors(true);
		tracksTable_->verticalHeader()->setDefaultSectionSize(30);
		connect(tracksTable_, &QTableWidget::itemSelectionChanged, this, [this] { refreshActions(); });
		connect(tracksTable_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) { editStart(item); });

		auto* scroll = new QScrollArea(splitter);
		scroll->setWidgetResizable(true);
		waveform_ = new WaveformWidget;
		waveform_->setTimeline(tracks_, plan_.starts);
		scroll->setWidget(waveform_);
		sectionsTable_ = new QTableWidget(0, 5, splitter);
		sectionsTable_->setObjectName(QStringLiteral("sections"));
		sectionsTable_->setHorizontalHeaderLabels({
			QStringLiteral("成品起点 (秒)"), QStringLiteral("成品终点 (秒)"), QStringLiteral("主要来源"),
			QStringLiteral("原轨入点 (秒)"), QStringLiteral("原轨出点 (秒)"),
		});
		sectionsTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
		sectionsTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
		sectionsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
		sectionsTable_->setAlternatingRowColors(true);
		sectionsTable_->verticalHeader()->setDefaultSectionSize(27);
		splitter->setStretchFactor(1, 1);
		splitter->setSizes({145, 310, 128});

		auto* transport = new QHBoxLayout;
		layout->addLayout(transport);
		playTrack_ = button(transport, QStringLiteral("试听所选"), "playTrack", [this] { playSelected(); });
		playResult_ = button(transport, QStringLiteral("试听成品"), "playResult", [this] {
			if (!rendered_.previewPath.isEmpty()) {
				playFile(rendered_.previewPath, rendered_.result->timelineStartSeconds);
			}
		});
		stop_ = button(transport, QStringLiteral("停止"), "stop", [this] { player_->stop(); });
		seek_ = new QSlider(Qt::Horizontal, content);
		seek_->setRange(0, 0);
		seek_->setToolTip(QStringLiteral("播放位置"));
		transport->addWidget(seek_, 1);
		auto* devices = new QComboBox(content);
		devices->setObjectName(QStringLiteral("audioDevice"));
		devices->setAccessibleName(QStringLiteral("试听输出设备"));
		devices->setMaximumWidth(230);
		devices->setMinimumContentsLength(10);
		devices->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		transport->addWidget(devices);
		transport->addWidget(new QLabel(QStringLiteral("缩放"), content));
		auto* zoom = new QSlider(Qt::Horizontal, content);
		zoom->setRange(1, 8);
		zoom->setFixedWidth(84);
		transport->addWidget(zoom);
		connect(zoom, &QSlider::valueChanged, waveform_, &WaveformWidget::setZoom);
		saveTimeline_ = button(transport, QStringLiteral("导出时间表"), "saveTimeline", [this] {
			const auto path = QFileDialog::getSaveFileName(this, QStringLiteral("导出时间表"), QStringLiteral("SoundQuilt.tsv"),
				QStringLiteral("制表符分隔表 (*.tsv)"), nullptr, QFileDialog::DontConfirmOverwrite);
			if (!path.isEmpty()) {
				exportTimeline(path);
			}
		});
		save_ = button(transport, QStringLiteral("导出 WAV"), "save", [this] {
			const auto path = QFileDialog::getSaveFileName(this, QStringLiteral("导出成品"), QStringLiteral("SoundQuilt.wav"),
				QStringLiteral("PCM WAV (*.wav)"), nullptr, QFileDialog::DontConfirmOverwrite);
			if (!path.isEmpty()) {
				exportWaveFile(path);
			}
		});

		auto* footer = new QHBoxLayout;
		layout->addLayout(footer);
		status_ = new QLabel(QStringLiteral("添加录音后，双击起点可以手动定位"), content);
		status_->setObjectName(QStringLiteral("status"));
		status_->setWordWrap(true);
		footer->addWidget(status_, 1);
		progress_ = new QProgressBar(content);
		progress_->setObjectName(QStringLiteral("progress"));
		progress_->setFixedWidth(170);
		progress_->hide();
		footer->addWidget(progress_);
		connect(&watcher_, &QFutureWatcher<TaskResult>::progressValueChanged, progress_, &QProgressBar::setValue);
		connect(&watcher_, &QFutureWatcher<TaskResult>::finished, this, [this] { finishTask(); });

		player_ = new QMediaPlayer(this);
		output_ = new QAudioOutput(this);
		player_->setAudioOutput(output_);
		auto* mediaDevices = new QMediaDevices(this);
		const auto applyDevice = [this, devices] {
			const auto device = devices->currentIndex() > 0
				? devices->currentData().value<QAudioDevice>() : QMediaDevices::defaultAudioOutput();
			output_->setDevice(device);
			devices->setToolTip(QStringLiteral("试听输出设备：%1").arg(device.description()));
		};
		const auto refreshDevices = [devices, applyDevice] {
			const auto selected = devices->currentData().value<QAudioDevice>().id();
			const QSignalBlocker blocker(devices);
			devices->clear();
			const auto current = QMediaDevices::defaultAudioOutput();
			devices->addItem(current.isNull() ? QStringLiteral("无可用输出设备")
				: QStringLiteral("默认：%1").arg(current.description()));
			for (const auto& device : QMediaDevices::audioOutputs()) {
				devices->addItem(device.description(), QVariant::fromValue(device));
				if (device.id() == selected) {
					devices->setCurrentIndex(devices->count() - 1);
				}
			}
			applyDevice();
		};
		connect(mediaDevices, &QMediaDevices::audioOutputsChanged, this, refreshDevices);
		connect(devices, &QComboBox::currentIndexChanged, this, applyDevice);
		refreshDevices();
		connect(player_, &QMediaPlayer::durationChanged, this, [this](qint64 duration) {
			seek_->setMaximum(static_cast<int>(std::clamp<qint64>(duration, 0, std::numeric_limits<int>::max())));
			refreshActions();
		});
		connect(player_, &QMediaPlayer::positionChanged, this, [this](qint64 position) {
			if (!seek_->isSliderDown()) {
				seek_->setValue(static_cast<int>(std::clamp<qint64>(position, 0, seek_->maximum())));
			}
			// 播放器给的是文件内的毫秒数，加上这份文件的起始秒数才是时间轴上的位置
			waveform_->setPlayhead(player_->source().isEmpty()
				? std::nullopt : std::optional{playerOrigin_ + position / (1000.0 * playerRate_)});
		});
		connect(seek_, &QSlider::sliderMoved, this, [this](int position) { player_->setPosition(position); });
		connect(player_, &QMediaPlayer::playbackStateChanged, this, [this] { refreshActions(); });
		connect(player_, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString& error) {
			if (!busy_) {
				status_->setText(QStringLiteral("试听失败，%1").arg(error));
			}
		});

		setStyleSheet(QStringLiteral(R"(
			QMainWindow, QWidget { background: #18212c; color: #dce7f3; }
			QLabel#heading { font-size: 23px; font-weight: 700; color: #f0f6ff; padding: 1px 0 7px; }
			QLabel#status { color: #a9bbce; padding: 3px 0; }
			QPushButton, QDoubleSpinBox { background: #263548; border: 1px solid #3c5067; border-radius: 5px; padding: 6px 10px; }
			QPushButton:hover { background: #314763; }
			QPushButton:disabled { color: #718297; background: #1f2a38; border-color: #2a3a4d; }
			QPushButton#render:enabled, QPushButton#save:enabled { background: #71dfc2; border-color: #71dfc2; color: #102b2b; font-weight: 700; }
			QTableWidget { background: #17222f; alternate-background-color: #1e2b3a; gridline-color: #304054; border: 1px solid #34465b; selection-background-color: #345472; }
			QHeaderView::section { background: #25364a; color: #dce7f3; border: none; padding: 6px; }
			QScrollArea { border: 1px solid #34465b; }
			QSplitter::handle { background: #18212c; }
			QProgressBar { border: 1px solid #3c5067; border-radius: 4px; text-align: center; }
			QProgressBar::chunk { background: #4cbda7; }
		)"));
		refreshActions();
	}

	MainWindow::~MainWindow() {
		player_->stop();
		player_->setSource({});
		watcher_.waitForFinished();
	}

	void MainWindow::closeEvent(QCloseEvent* event) {
		if (busy()) {
			status_->setText(QStringLiteral("后台任务仍在运行，完成后可以关闭窗口"));
			event->ignore();
			return;
		}
		QMainWindow::closeEvent(event);
	}

	void MainWindow::startTask(const QString& status, int steps, Task task) {
		if (busy_) {
			return;
		}
		busy_ = true;
		status_->setText(status);
		// 导入能按文件数更新进度，暂时算不出完成比例的任务传 0 显示滚动进度条
		progress_->setRange(0, steps);
		progress_->setValue(0);
		progress_->show();
		refreshActions();

		// 工作线程只读录音数据，界面更新统一交给完成信号
		watcher_.setFuture(QtConcurrent::run([task = std::move(task), steps](QPromise<TaskResult>& promise) {
			if (steps > 0) {
				promise.setProgressRange(0, steps);
			}
			try {
				promise.addResult(task(promise));
			} catch (const std::exception& error) {
				promise.addResult(TaskResult{QStringLiteral("任务失败，%1").arg(QString::fromLocal8Bit(error.what()))});
			}
		}));
	}

	void MainWindow::finishTask() {
		auto completed = watcher_.future().takeResult();
		busy_ = false;
		progress_->hide();
		if (auto* imported = std::get_if<std::vector<LoadedTrack>>(&completed.value)) {
			if (!imported->empty()) {
				audio_->reserve(audio_->size() + imported->size());
				tracks_.reserve(tracks_.size() + imported->size());
				invalidateResult();
				for (auto& recording : *imported) {
					tracks_.push_back(std::move(recording.view));
					audio_->push_back(std::move(recording.audio));
				}
				plan_.append(*audio_);
				listChanged(completed.status);
				return;
			}
		} else if (auto* plan = std::get_if<AlignmentPlan>(&completed.value)) {
			if (canUseAlignment(*plan, plan_.starts, plan_.ranges)) {
				invalidateResult();
				plan_.align(std::move(*plan));
				if (std::ranges::any_of(plan_.starts, [](const auto& start) { return !start; })) {
					completed.status += QStringLiteral("，请双击未定位的轨道起点进行手动定位");
				}
				if (std::ranges::any_of(plan_.driftPpm, [](double ppm) { return ppm != 0.0; })) {
					completed.status += QStringLiteral("，已校正时钟偏差");
				}
				rebuildTrackTable();
			} else {
				completed.status += QStringLiteral("，定位不完整，已保留原方案。可选择“恢复整轨”后手动调整");
			}
		} else if (auto* plan = std::get_if<OrderedStitchPlan>(&completed.value)) {
			invalidateResult();
			if (plan_.pending()) {
				completed.status = rejoinReason_ + QStringLiteral("。") + completed.status;
				if (plan_.hasPins()) {
					completed.status += QStringLiteral("。手动起点已保留，请回听。可点“按顺序接续”重新定位全部录音");
				}
			}
			plan_.join(std::move(*plan));
			rebuildTrackTable();
		} else if (auto* render = std::get_if<Rendered>(&completed.value)) {
			invalidateResult();
			rendered_ = std::move(*render);
			waveform_->setResult(rendered_.result.get(), &rendered_.peaks);
			rebuildSections();
		} else if (plan_.pending()) {
			plan_.cancelRejoin();
			completed.status += QStringLiteral("。原裁切已清除，请重新接续或选择“恢复整轨”");
			rebuildTrackTable();
		}
		status_->setText(completed.status);
		refreshActions();
	}

	void MainWindow::refreshActions() {
		const auto enabled = !busy();
		const auto row = tracksTable_->currentRow();
		const auto selected = row >= 0;
		import_->setEnabled(enabled);
		remove_->setEnabled(!busy_ && selected);
		moveUp_->setEnabled(!busy_ && row > 0);
		moveDown_->setEnabled(!busy_ && selected && row + 1 < tracksTable_->rowCount());
		order_->setEnabled(enabled && tracks_.size() >= 2);
		restore_->setEnabled(enabled && !tracks_.empty());
		align_->setEnabled(enabled && tracks_.size() >= 2);
		render_->setEnabled(enabled && plan_.ready());
		tracksTable_->setEnabled(enabled);
		search_->setEnabled(enabled);
		playTrack_->setEnabled(enabled && selected);
		playResult_->setEnabled(enabled && !rendered_.previewPath.isEmpty());
		save_->setEnabled(enabled && rendered_.result != nullptr);
		saveTimeline_->setEnabled(enabled && rendered_.result != nullptr);
		stop_->setEnabled(player_ && player_->playbackState() != QMediaPlayer::StoppedState);
		seek_->setEnabled(enabled && seek_->maximum() > 0);
	}

	void MainWindow::rebuildTrackTable() {
		const QSignalBlocker locked(tracksTable_);
		const int selected = tracksTable_->currentRow();
		tracksTable_->setRowCount(static_cast<int>(tracks_.size()));
		QHash<QString, int> names;
		for (const auto& track : tracks_) {
			++names[QFileInfo(track.file).fileName().toCaseFolded()];
		}
		for (int row = 0; row < tracksTable_->rowCount(); row++) {
			const auto index = static_cast<std::size_t>(row);
			auto& view = tracks_[index];
			view.driftPpm = plan_.driftPpm[index];
			const auto base = QFileInfo(view.file).fileName();
			view.displayName = names.value(base.toCaseFolded()) > 1
				? QStringLiteral("[%1] ").arg(row + 1) + base : base;
			auto* name = labelItem(view.displayName);
			name->setToolTip(view.file);
			if (!plan_.ranges.empty()) {
				const auto& audio = (*audio_)[index];
				const auto range = plan_.ranges[index];
				if (range.firstFrame != 0 || range.endFrame != audio.frameCount()) {
					name->setToolTip(view.file + QStringLiteral("\n成品使用原录音的 %1 到 %2 秒")
						.arg(static_cast<double>(range.firstFrame) / audio.sampleRate, 0, 'f', 3)
						.arg(static_cast<double>(range.endFrame) / audio.sampleRate, 0, 'f', 3));
				}
			}
			tracksTable_->setItem(row, 0, name);
			tracksTable_->setItem(row, 1, labelItem(QString::number(view.duration, 'f', 3)));
			auto* start = new QTableWidgetItem(plan_.starts[index] ? seconds(*plan_.starts[index]) : QStringLiteral("未定位"));
			start->setToolTip(QStringLiteral("输入公共时间轴上的起点秒数，也可以留空。时钟偏差 %1 ppm")
				.arg(view.driftPpm, 0, 'f', 2));
			tracksTable_->setItem(row, 2, start);
			tracksTable_->setItem(row, 3, labelItem(QString::number(view.meanScore, 'f', 1)));
			tracksTable_->setItem(row, 4, labelItem(QString::number(view.flaggedSegments)));
		}
		if (!tracks_.empty()) {
			tracksTable_->selectRow(std::clamp(selected, 0, tracksTable_->rowCount() - 1));
		}
		waveform_->setTimeline(tracks_, plan_.starts);
		refreshActions();
	}

	QString MainWindow::sourceName(std::optional<std::size_t> source) const {
		return source ? tracks_[*source].displayName : QStringLiteral("缺失");
	}

	void MainWindow::rebuildSections() {
		sectionsTable_->setRowCount(0);
		if (!rendered_.result) {
			return;
		}
		const auto& result = *rendered_.result;
		const auto rate = static_cast<double>(result.audio.sampleRate);
		sectionsTable_->setRowCount(static_cast<int>(result.sections.size()));
		for (int row = 0; row < sectionsTable_->rowCount(); row++) {
			const auto& part = result.sections[static_cast<std::size_t>(row)];
			sectionsTable_->setItem(row, 0, labelItem(seconds(part.startFrame / rate)));
			sectionsTable_->setItem(row, 1, labelItem(seconds((part.startFrame + part.frameCount) / rate)));
			auto* source = labelItem(sourceName(part.source));
			if (!part.source) {
				source->setForeground(QColor("#ec937d"));
			} else {
				source->setToolTip(tracks_[*part.source].file);
			}
			sectionsTable_->setItem(row, 2, source);
			sectionsTable_->setItem(row, 3, labelItem(part.source ? seconds(part.sourceStartSeconds) : QString{}));
			sectionsTable_->setItem(row, 4, labelItem(part.source ? seconds(part.sourceEndSeconds) : QString{}));
		}
	}

	void MainWindow::editStart(QTableWidgetItem* item) {
		if (!item || item->column() != 2 || busy()) {
			return;
		}
		const auto index = static_cast<std::size_t>(item->row());
		const auto text = item->text().trimmed();
		bool okay = false;
		const auto start = text.toDouble(&okay);
		const QSignalBlocker locked(tracksTable_);
		if (text.isEmpty() || text == QStringLiteral("未定位")) {
			plan_.editStart(index, std::nullopt);
		} else if (okay && std::isfinite(start) && std::abs(start) <= 86400.0) {
			plan_.editStart(index, start);
		} else {
			item->setText(plan_.starts[index] ? seconds(*plan_.starts[index]) : QStringLiteral("未定位"));
			status_->setText(QStringLiteral("请输入正负一天内的秒数"));
			return;
		}
		item->setText(plan_.starts[index] ? seconds(*plan_.starts[index]) : QStringLiteral("未定位"));
		invalidateResult();
		waveform_->setTimeline(tracks_, plan_.starts);
		status_->setText(plan_.ranges.empty() ? QStringLiteral("已更新轨道起点")
			: QStringLiteral("已更新起点并保留现有裁切。要撤销裁切，请选择“恢复整轨”"));
		refreshActions();
	}

	void MainWindow::restoreWholeTracks() {
		if (busy() || tracks_.empty()) {
			return;
		}
		invalidateResult();
		plan_.restore(*audio_);
		rebuildTrackTable();
		status_->setText(QStringLiteral("已按当前顺序恢复全部原声。双击起点可手动调整"));
	}

	void MainWindow::removeSelected() {
		const auto row = tracksTable_->currentRow();
		if (busy_ || row < 0) {
			return;
		}
		invalidateResult();
		audio_->erase(audio_->begin() + row);
		tracks_.erase(tracks_.begin() + row);
		plan_.erase(row, *audio_);
		listChanged(QStringLiteral("已移除所选轨道"));
	}

	void MainWindow::moveSelected(int offset) {
		const auto row = tracksTable_->currentRow();
		const auto next = row + offset;
		if (busy_ || row < 0 || next < 0 || next >= tracksTable_->rowCount()) {
			return;
		}
		invalidateResult();
		std::swap((*audio_)[row], (*audio_)[next]);
		std::swap(tracks_[row], tracks_[next]);
		plan_.swapRows(row, next, *audio_);
		tracksTable_->setCurrentCell(next, 0);
		listChanged(QStringLiteral("已调整轨道顺序"));
	}

	void MainWindow::listChanged(const QString& status) {
		rebuildTrackTable();
		status_->setText(status);
		if (!plan_.pending()) return;
		rejoinReason_ = status;
		// Apply consecutive list edits to the latest order, then run the normal
		// worker outside the import completion callback. Old cuts are gone.
		QTimer::singleShot(0, this, [this] {
			if (plan_.pending() && !busy_) joinInOrder();
		});
	}

	// 轨道或位置改动后，上一版拼接已经对不上当前时间轴，先停播再清掉预览
	void MainWindow::invalidateResult() {
		player_->stop();
		player_->setSource({});
		seek_->setRange(0, 0);
		waveform_->setPlayhead(std::nullopt);
		waveform_->setResult(nullptr, nullptr);
		if (!rendered_.previewPath.isEmpty()) {
			QFile::remove(rendered_.previewPath);
		}
		rendered_ = {};
		rebuildSections();
	}

	void MainWindow::importFiles(const QStringList& files) {
		if (busy()) return;
		QStringList paths;
		for (const auto& file : files) {
			const auto path = QFileInfo(file).absoluteFilePath();
			if (!paths.contains(path) && std::ranges::none_of(tracks_, [&](const RecordingView& track) {
				return track.file == path;
			})) {
				paths.push_back(path);
			}
		}
		if (paths.isEmpty()) {
			return;
		}
		startTask(QStringLiteral("正在读入录音并分析质量"), static_cast<int>(paths.size()),
			[paths](QPromise<TaskResult>& promise) {
				std::vector<LoadedTrack> loaded;
				QString firstError;
				for (qsizetype index = 0; index < paths.size(); index++) {
					QString error;
					if (auto audio = loadRecording(paths[index], error)) {
						auto view = describeRecording(paths[index], *audio);
						loaded.push_back({std::move(*audio), std::move(view)});
					} else if (firstError.isEmpty()) {
						firstError = QFileInfo(paths[index]).fileName() + QStringLiteral("，") + error;
					}
					promise.setProgressValue(static_cast<int>(index + 1));
				}
				auto status = QStringLiteral("已导入 %1 份录音").arg(loaded.size());
				if (!firstError.isEmpty()) {
					status += QStringLiteral("，%1 份失败，%2").arg(paths.size() - static_cast<qsizetype>(loaded.size())).arg(firstError);
				}
				return TaskResult{status, std::move(loaded)};
			});
	}

	void MainWindow::autoAlign() {
		if (busy() || tracks_.size() < 2) {
			return;
		}
		const auto audio = std::shared_ptr<const std::vector<AudioBuffer>>(audio_);
		const auto range = search_->value();
		startTask(QStringLiteral("正在搜索录音之间的共同波形"), 0,
			[audio, range](QPromise<TaskResult>&) {
				auto plan = planAlignment(*audio, range);
				const auto found = std::ranges::count_if(plan.positions, [](const auto& start) { return start.has_value(); });
				const auto status = QStringLiteral("已定位 %1/%2 轨").arg(found).arg(plan.positions.size());
				return TaskResult{status, std::move(plan)};
			});
	}

	void MainWindow::joinInOrder() {
		if (busy_ || tracks_.size() < 2) {
			return;
		}
		const auto audio = std::shared_ptr<const std::vector<AudioBuffer>>(audio_);
		startTask(QStringLiteral("正在检查相邻录音首尾是否有重复"), 0,
			[audio](QPromise<TaskResult>&) {
				auto plan = planOrderedStitch(*audio);
				if (!plan) {
					return TaskResult{QStringLiteral("接续失败，请检查输入录音")};
				}
				const auto remaining = audio->size() - 1 - plan->matchedBoundaries;
				auto status = QStringLiteral("已按列表顺序接续，去重 %1 处，直接接续 %2 处")
					.arg(plan->matchedBoundaries).arg(remaining);
				if (plan->conflictingBoundaries) {
					status += QStringLiteral("，其中 %1 处切点冲突，保留原声，请回听接缝").arg(plan->conflictingBoundaries);
				}
				return TaskResult{status, std::move(*plan)};
			});
	}

	void MainWindow::makePreview() {
		if (busy() || !render_->isEnabled()) {
			return;
		}
		std::vector<double> starts;
		for (const auto& start : plan_.starts) {
			starts.push_back(*start);
		}
		const auto audio = std::shared_ptr<const std::vector<AudioBuffer>>(audio_);
		const auto previewName = temporary_.isValid()
			? temporary_.filePath(QStringLiteral("preview-%1.wav").arg(previewSerial_++)) : QString{};
		startTask(QStringLiteral("正在按轨道位置生成拼接"), 0,
			[audio, starts = std::move(starts), ranges = plan_.ranges, drift = plan_.driftPpm, previewName](QPromise<TaskResult>&) {
				auto result = stitchAligned(*audio, starts, ranges, drift);
				if (!result) {
					return TaskResult{QStringLiteral("拼接失败，请核对轨道位置和录音长度")};
				}
				auto peaks = waveformPeaks(result->audio);
				// 先写一份临时 WAV 交给播放器，导出时仍然用内存里的拼接结果
				const auto ready = !previewName.isEmpty() && writeWavePcm16(nativePath(previewName), result->audio);
				auto status = QStringLiteral("已生成 %1 秒的成品").arg(result->audio.durationSeconds(), 0, 'f', 3);
				if (!ready) {
					status += QStringLiteral("，试听缓存不可用，仍可导出");
				}
				return TaskResult{status, Rendered{std::make_shared<StitchResult>(std::move(*result)),
					std::move(peaks), ready ? previewName : QString{}}};
			});
	}

	void MainWindow::playFile(const QString& path, double timelineStart, double driftPpm) {
		if (busy_) {
			return;
		}
		playerOrigin_ = timelineStart;
		playerRate_ = 1.0 + driftPpm * 1e-6;
		status_->setText(output_->device().isNull()
			? QStringLiteral("没有可用的音频输出，请连接耳机或扬声器并选择试听设备")
			: QStringLiteral("试听 %1 → %2").arg(QFileInfo(path).fileName(), output_->device().description()));
		player_->setSource(QUrl::fromLocalFile(path));
		player_->setPosition(0);
		player_->play();
	}

	void MainWindow::playSelected() {
		const auto row = tracksTable_->currentRow();
		if (row >= 0) {
			const auto index = static_cast<std::size_t>(row);
			playFile(tracks_[index].file, plan_.starts[index].value_or(0.0), plan_.driftPpm[index]);
		}
	}

	void MainWindow::exportWaveFile(const QString& path) {
		if (!rendered_.result) {
			return;
		}
		const auto result = rendered_.result;
		startTask(QStringLiteral("正在写入 WAV"), 0, [result, path](QPromise<TaskResult>&) {
			const auto saved = writeWavePcm16(nativePath(path), result->audio);
			return TaskResult{saved ? QStringLiteral("已导出 %1").arg(QFileInfo(path).fileName())
				: QStringLiteral("导出失败，请选择可写目录和新文件名")};
		});
	}

	void MainWindow::exportTimeline(const QString& path) {
		if (!rendered_.result) {
			return;
		}
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
			status_->setText(QStringLiteral("导出失败，请选择可写目录和新文件名"));
			return;
		}
		std::ostringstream stream;
		writeTimeline(stream, *rendered_.result, true, [this](std::optional<std::size_t> source) {
			auto name = sourceName(source);
			name.replace(u'\t', u' ').replace(u'\n', u' ').replace(u'\r', u' ');
			return name.toUtf8().toStdString();
		});
		const auto text = std::move(stream).str();
		const auto size = static_cast<qint64>(text.size());
		const auto okay = file.write(text.data(), size) == size && file.flush();
		file.close();
		if (!okay) {
			QFile::remove(path);
		}
		status_->setText(okay ? QStringLiteral("已导出时间表") : QStringLiteral("写入时间表失败"));
	}
}
