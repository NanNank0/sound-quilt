#include "main_window.hpp"

#include <QApplication>
#include <QStringList>

int main(int argc, char* argv[]) {
	QApplication app(argc, argv);
	app.setApplicationName(QStringLiteral("SoundQuilt"));
	soundquilt::desktop::MainWindow window;
	window.show();
	const auto files = app.arguments().mid(1);
	if (!files.isEmpty()) {
		window.importFiles(files);
	}
	return app.exec();
}
