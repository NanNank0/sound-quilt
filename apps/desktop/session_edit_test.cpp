#include "main_window.hpp"

#include "soundquilt/audio/wav_writer.hpp"

#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <cstdint>
#include <vector>

using namespace soundquilt;
using namespace soundquilt::desktop;

class SessionEditTest : public QObject {
	Q_OBJECT
private slots:
	void rejoinOnListEdits() {
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		std::vector<float> samples(16000);
		std::uint32_t state = 0x73c1f5deu;
		for (auto& x : samples) {
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			x = static_cast<float>(state & 0xffffu) / 65536.0f - 0.5f;
		}
		QStringList files;
		for (int n = 0; n < 3; ++n) {
			const auto first = samples.begin() + n * 4000;
			const auto path = dir.filePath(QStringLiteral("track%1.wav").arg(n));
			QVERIFY(writeWavePcm16(nativePath(path), {8000, 1, {first, first + 8000}}));
			files.push_back(path);
		}

		MainWindow window;
		auto* tracks = window.findChild<QTableWidget*>(QStringLiteral("tracks"));
		auto* sections = window.findChild<QTableWidget*>(QStringLiteral("sections"));
		auto* render = window.findChild<QPushButton*>(QStringLiteral("render"));
		auto* remove = window.findChild<QPushButton*>(QStringLiteral("remove"));
		auto* up = window.findChild<QPushButton*>(QStringLiteral("moveUp"));
		auto* restore = window.findChild<QPushButton*>(QStringLiteral("restoreWholeTracks"));
		auto* save = window.findChild<QPushButton*>(QStringLiteral("save"));
		QVERIFY(tracks && sections && render && remove && up && restore && save);

		window.importFiles({files[0], files[1]});
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		window.joinInOrder();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(tracks->item(1, 2)->text().toDouble(), 0.5);
		window.importFiles({files[2]});
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QVERIFY(render->isEnabled());
		QCOMPARE(tracks->item(2, 2)->text().toDouble(), 1.0);
		render->click();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(sections->rowCount(), 3);
		QVERIFY(save->isEnabled());

		tracks->setCurrentCell(1, 0);
		remove->click();
		QVERIFY(!save->isEnabled() && !render->isEnabled());
		QCOMPARE(sections->rowCount(), 0);
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QVERIFY(render->isEnabled());
		render->click();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(sections->rowCount(), 2);
		QCOMPARE(sections->item(1, 0)->text().toDouble(), 1.0);
		QCOMPARE(sections->item(1, 2)->text(), QStringLiteral("track2.wav"));
		QCOMPARE(sections->item(1, 3)->text(), QStringLiteral("0.000000"));

		tracks->setCurrentCell(1, 0);
		up->click();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(tracks->item(0, 0)->text(), QStringLiteral("track2.wav"));
		QCOMPARE(tracks->item(0, 2)->text(), QStringLiteral("0.000000"));
		QCOMPARE(tracks->item(1, 2)->text(), QStringLiteral("1.000000"));
		tracks->item(1, 2)->setText(QStringLiteral("1.25"));
		tracks->setCurrentCell(1, 0);
		up->click();
		QTRY_VERIFY_WITH_TIMEOUT(!window.busy(), 15000);
		QCOMPARE(tracks->item(0, 2)->text(), QStringLiteral("1.250000"));
		restore->click();
		QCOMPARE(tracks->item(0, 2)->text(), QStringLiteral("0.000000"));
		QCOMPARE(tracks->item(1, 2)->text(), QStringLiteral("1.000000"));
	}
};

QTEST_MAIN(SessionEditTest)
#include "session_edit_test.moc"
