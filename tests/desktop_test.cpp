#include "main_window.hpp"

#include "soundquilt/audio/wav_reader.hpp"
#include "soundquilt/audio/wav_writer.hpp"

#include <QAudioOutput>
#include <QDir>
#include <QFile>
#include <QMediaPlayer>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <cstdint>
#include <vector>

using soundquilt::AudioBuffer;
using soundquilt::desktop::MainWindow;
using soundquilt::desktop::nativePath;

class DesktopTest : public QObject {
	Q_OBJECT
private slots:
	void automaticAndManualWorkflow() {
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		AudioBuffer master{8000, 1, std::vector<float>(18000)};
		std::uint32_t seed = 0x9f159fa8u;
		for (auto& sample : master.samples) {
			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			sample = static_cast<float>(seed & 0xffffu) / 65536.0f - 0.5f;
		}
		const auto first = directory.filePath(QStringLiteral("录音 前.wav"));
		const auto second = directory.filePath(QStringLiteral("录音 后.wav"));
		const auto invalid = directory.filePath(QStringLiteral("不存在.wav"));
		QVERIFY(soundquilt::writeWavePcm16(nativePath(first),
			{8000, 1, {master.samples.begin(), master.samples.begin() + 10000}}));
		QVERIFY(soundquilt::writeWavePcm16(nativePath(second),
			{8000, 1, {master.samples.begin() + 6000, master.samples.end()}}));

		MainWindow window;
		window.setAttribute(Qt::WA_DontShowOnScreen);
		window.show();
		window.importFiles({first, invalid, second, first});
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		auto* tracks = window.findChild<QTableWidget*>(QStringLiteral("tracks"));
		auto* sections = window.findChild<QTableWidget*>(QStringLiteral("sections"));
		auto* render = window.findChild<QPushButton*>(QStringLiteral("render"));
		QVERIFY(tracks && sections && render);
		QCOMPARE(tracks->rowCount(), 2);
		QVERIFY(!render->isEnabled());

		window.autoAlign();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(tracks->item(1, 2)->text().toDouble(), 0.75);
		QVERIFY(render->isEnabled());
		window.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QVERIFY(sections->rowCount() >= 2);
		auto* play = window.findChild<QPushButton*>(QStringLiteral("playResult"));
		QVERIFY(play && play->isEnabled());
		window.findChild<QAudioOutput*>()->setMuted(true);
		play->click();
		QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QMediaPlayer*>()->duration() > 0, 10000);

		const auto output = directory.filePath(QStringLiteral("成品.wav"));
		window.exportWaveFile(output);
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		const auto result = soundquilt::readWavePcm16(nativePath(output));
		QVERIFY(result);
		QCOMPARE(result->frameCount(), master.frameCount());

		tracks->item(1, 2)->setText(QStringLiteral("2"));
		QCOMPARE(sections->rowCount(), 0);
		window.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(sections->rowCount(), 3);
		QCOMPARE(sections->item(1, 2)->text(), QStringLiteral("缺失"));
		const auto timeline = directory.filePath(QStringLiteral("timeline.tsv"));
		window.exportTimeline(timeline);
		QFile report(timeline);
		QVERIFY(report.open(QIODevice::ReadOnly));
		const auto contents = QString::fromUtf8(report.readAll());
		QVERIFY(contents.contains(QStringLiteral("1.250000\t2.000000\t缺失")));
		const auto rows = contents.split(u'\n', Qt::SkipEmptyParts);
		QCOMPARE(rows.size(), 4);
		for (const auto& row : rows) {
			QCOMPARE(row.count(u'\t'), 11);
		}
		QVERIFY(rows.front().startsWith(QStringLiteral("start_s\tend_s\tsource\ttrack_id\tsource_start_s\tsource_end_s")));
		QVERIFY(rows.front().endsWith(QStringLiteral("fade_out_end_s\tdrift_ppm")));
		window.joinInOrder();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(tracks->item(1, 2)->text().toDouble(), 0.75);
		window.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(sections->rowCount(), 2);
		tracks->setCurrentCell(0, 0);
		window.findChild<QPushButton*>(QStringLiteral("moveDown"))->click();
		QCOMPARE(tracks->item(0, 0)->text(), QStringLiteral("录音 后.wav"));
		window.findChild<QPushButton*>(QStringLiteral("moveUp"))->click();
		QCOMPARE(tracks->item(0, 0)->text(), QStringLiteral("录音 前.wav"));
		window.joinInOrder();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		window.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);

		const auto capture = qEnvironmentVariable("SOUNDQUILT_DESKTOP_CAPTURE");
		if (!capture.isEmpty()) {
			QVERIFY(window.grab().save(capture));
		}
	}

	void sameBasenameAndFailedAlignment() {
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		QDir root(directory.path());
		QVERIFY(root.mkdir(QStringLiteral("one")));
		QVERIFY(root.mkdir(QStringLiteral("two")));
		const QString first = root.filePath(QStringLiteral("one/REC001.wav"));
		const QString second = root.filePath(QStringLiteral("two/REC001.wav"));
		const AudioBuffer silence{8000, 1, std::vector<float>(8000, 0.0f)};
		QVERIFY(soundquilt::writeWavePcm16(nativePath(first), silence));
		QVERIFY(soundquilt::writeWavePcm16(nativePath(second), silence));
		MainWindow window;
		window.importFiles({first, second});
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		auto* tracks = window.findChild<QTableWidget*>(QStringLiteral("tracks"));
		auto* sections = window.findChild<QTableWidget*>(QStringLiteral("sections"));
		auto* restore = window.findChild<QPushButton*>(QStringLiteral("restoreWholeTracks"));
		QVERIFY(tracks && sections && restore);
		QCOMPARE(tracks->rowCount(), 2);
		QCOMPARE(tracks->item(0, 0)->text(), QStringLiteral("[1] REC001.wav"));
		QCOMPARE(tracks->item(1, 0)->text(), QStringLiteral("[2] REC001.wav"));
		window.joinInOrder();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		window.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(sections->rowCount(), 2);
		window.autoAlign();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(sections->rowCount(), 2);
		QCOMPARE(tracks->item(1, 2)->text().toDouble(), 1.0);
		const auto tsv = root.filePath(QStringLiteral("timeline.tsv"));
		window.exportTimeline(tsv);
		QFile report(tsv);
		QVERIFY(report.open(QIODevice::ReadOnly));
		const auto data = report.readAll();
		QVERIFY(data.contains("\t[1] REC001.wav\t1\t"));
		QVERIFY(data.contains("\t[2] REC001.wav\t2\t"));
		tracks->item(1, 2)->setText(QStringLiteral("3.5"));
		restore->click();
		QCOMPARE(tracks->item(1, 2)->text().toDouble(), 1.0);
		QCOMPARE(sections->rowCount(), 0);
	}

	void realCompressedRecordings() {
		const auto root = qEnvironmentVariable("SOUNDQUILT_REAL_RECORDINGS");
		if (root.isEmpty()) {
			QSKIP("Local recordings were not supplied");
		}
		const QDir inputs(root);
		QTemporaryDir output;
		QVERIFY(output.isValid());

		MainWindow sequential;
		sequential.importFiles({inputs.filePath(QStringLiteral("分段-前.mp3")),
			inputs.filePath(QStringLiteral("分段-后.mp3"))});
		QTRY_VERIFY_WITH_TIMEOUT(!sequential.busy(), 45000);
		auto* tracks = sequential.findChild<QTableWidget*>(QStringLiteral("tracks"));
		QCOMPARE(tracks->rowCount(), 2);
		auto* order = sequential.findChild<QPushButton*>(QStringLiteral("inOrder"));
		QVERIFY(order && order->isEnabled());
		order->click();
		QTRY_VERIFY_WITH_TIMEOUT(!sequential.busy(), 15000);
		const auto start = tracks->item(1, 2)->text().toDouble();
		QVERIFY2(start > 1.0 && start < 1.2, qPrintable(QString::number(start)));
		sequential.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!sequential.busy(), 15000);
		auto* sections = sequential.findChild<QTableWidget*>(QStringLiteral("sections"));
		QCOMPARE(sections->rowCount(), 2);
		const auto cut = sections->item(1, 0)->text().toDouble();
		QVERIFY(cut > 1.65 && cut < 1.75);
		QVERIFY(cut - start > 0.59 && cut - start < 0.70);
		const auto sourceIn = sections->item(1, 3)->text().toDouble();
		QVERIFY(std::abs(sourceIn - (cut - start)) < 0.001);
		sequential.autoAlign();
		QTRY_VERIFY_WITH_TIMEOUT(!sequential.busy(), 15000);
		QCOMPARE(sections->rowCount(), 2);
		QCOMPARE(tracks->item(1, 2)->text().toDouble(), start);
		QCOMPARE(sections->item(1, 0)->text().toDouble(), cut);
		sequential.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!sequential.busy(), 15000);
		QCOMPARE(sections->rowCount(), 2);
		QCOMPARE(sections->item(1, 3)->text().toDouble(), sourceIn);
		const auto first = output.filePath(QStringLiteral("分段成品.wav"));
		sequential.exportWaveFile(first);
		QTRY_VERIFY_WITH_TIMEOUT(!sequential.busy(), 15000);
		const auto sequence = soundquilt::readWavePcm16(nativePath(first));
		QVERIFY(sequence);
		QVERIFY(sequence->durationSeconds() > 2.7 && sequence->durationSeconds() < 3.0);

		MainWindow distances;
		distances.importFiles({inputs.filePath(QStringLiteral("同一人-中.m4a")),
			inputs.filePath(QStringLiteral("同一人-近.mp3")), inputs.filePath(QStringLiteral("同一人-远.mp3"))});
		QTRY_VERIFY_WITH_TIMEOUT(!distances.busy(), 45000);
		tracks = distances.findChild<QTableWidget*>(QStringLiteral("tracks"));
		QCOMPARE(tracks->rowCount(), 3);
		distances.autoAlign();
		QTRY_VERIFY_WITH_TIMEOUT(!distances.busy(), 15000);
		bool nearLocated = false;
		bool farLocated = false;
		const auto nearStart = tracks->item(1, 2)->text().toDouble(&nearLocated);
		const auto farStart = tracks->item(2, 2)->text().toDouble(&farLocated);
		QVERIFY2(nearLocated && farLocated, qPrintable(
			QStringLiteral("near=%1 far=%2").arg(tracks->item(1, 2)->text(), tracks->item(2, 2)->text())));
		QVERIFY(std::abs(nearStart - 0.07177) < 0.002);
		QVERIFY(std::abs(farStart - 0.50069) < 0.002);
		distances.makePreview();
		QTRY_VERIFY_WITH_TIMEOUT(!distances.busy(), 15000);
		const auto second = output.filePath(QStringLiteral("远近成品.wav"));
		distances.exportWaveFile(second);
		QTRY_VERIFY_WITH_TIMEOUT(!distances.busy(), 15000);
		const auto mix = soundquilt::readWavePcm16(nativePath(second));
		QVERIFY(mix);
		QVERIFY(mix->durationSeconds() > 3.8 && mix->durationSeconds() < 4.2);
	}
};

QTEST_MAIN(DesktopTest)
#include "desktop_test.moc"
