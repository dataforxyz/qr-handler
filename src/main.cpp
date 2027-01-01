#include "backend.h"
#include "camerascanner.h"
#include "qrdecoder.h"
#include "theme.h"
#include "translator.h"
#include "wifijoin.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <cstdlib>
#include <unistd.h>

int main(int argc, char **argv)
{
    const QString action = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    if (action == "_wifi-join")
        return wifiJoinMain();
    if (action == "_decode-image")
        return QrDecoder::decodeImageFileMain(argc, argv);
    if (!action.isEmpty() && action != "menu" && action != "open") {
        const QString self = QFile::symLinkTarget("/proc/self/exe");
        const QDir bin = QFileInfo(self).absoluteDir();
        // The command backend joins Wi-Fi through this binary.
        setenv("QR_HANDLER_APP", QFile::encodeName(self).constData(), 1);
        QString legacy = bin.absoluteFilePath("../lib/qr-handler/legacy");
        if (!QFileInfo::exists(legacy))
            legacy = bin.absoluteFilePath("../qr-handler");
        const QByteArray path = QFile::encodeName(legacy);
        execv(path.constData(), argv);
        qCritical("Could not launch the QR Handler command backend.");
        return 1;
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("QR Handler");
    app.setDesktopFileName("qr-handler");
    QQuickStyle::setStyle("Material");

    qmlRegisterType<CameraPreviewItem>("QrHandler", 1, 0, "CameraPreview");

    Theme theme;
    Translator translator;
    app.installTranslator(&translator);
    Backend backend;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    if (action == "open" && argc > 2)
        engine.setInitialProperties({{"startupAction", QString::fromLocal8Bit(argv[2])}});
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlApplicationEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
    engine.load(QUrl("qrc:/Main.qml"));
    return engine.rootObjects().isEmpty() ? 1 : app.exec();
}
