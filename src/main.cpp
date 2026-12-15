#include <QtWidgets>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

#include "main_window.h"

#ifndef SQA_WIDGET_TEST
int main(int argc, char** argv) {
#ifdef _WIN32
    SetCurrentProcessExplicitAppUserModelID(L"SQA.SVAC3.BitstreamAnalyzer");
#endif
    QApplication app(argc, argv);
    app.setOrganizationName("SQA");
    app.setApplicationName("SQA");
    app.setStyle("Fusion");

    QString bitstreamPath;
    QString snapshotDir;
    bool snapshotMode = false;

    for (int i = 1; i < argc; ++i) {
        QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.startsWith("--snapshot-dir=")) {
            snapshotDir = arg.mid(15);
            snapshotMode = true;
        } else if (arg == "--snapshot") {
            snapshotDir = "snapshots";
            snapshotMode = true;
        } else if (!arg.startsWith("-")) {
            bitstreamPath = arg;
        }
    }

    MainWindow w;
    w.show();

    if (snapshotMode) {
        if (bitstreamPath.isEmpty()) {
            bitstreamPath = "tests/data/bqsquare-two-frames.bin";
        }
        w.runAutomatedSnapshot(bitstreamPath, snapshotDir);
        return 0;
    }

    if (!bitstreamPath.isEmpty()) {
        w.openFile(bitstreamPath);
    }
    return app.exec();
}
#endif
