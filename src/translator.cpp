#include "translator.h"

#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <QStandardPaths>

Translator::Translator(QObject *parent) : QTranslator(parent)
{
    refresh.setSingleShot(true);
    refresh.setInterval(100);
    const auto schedule = [this] { refresh.start(); };
    connect(&watcher, &QFileSystemWatcher::fileChanged, this, schedule);
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, schedule);
    connect(&refresh, &QTimer::timeout, this, &Translator::reload);
    reload();
}

QString Translator::translate(const char *, const char *source, const char *, int) const
{
    return strings.value(QString::fromUtf8(source)).toString();
}

void Translator::reload()
{
    const QString config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString folder = config + "/omarchy";
    const QString path = folder + "/language";
    const QStringList paths = watcher.files() + watcher.directories();
    if (!paths.isEmpty())
        watcher.removePaths(paths);
    for (const auto &entry : {config, folder, path}) {
        if (QFileInfo::exists(entry))
            watcher.addPath(entry);
    }

    QFile preference(path);
    QString selected = "en";
    if (preference.open(QIODevice::ReadOnly)) {
        const QString value = QString::fromUtf8(preference.readLine()).trimmed();
        static const QRegularExpression languageCode("^[a-z]{2,3}(-[A-Za-z]{2})?$");
        if (languageCode.match(value).hasMatch())
            selected = value;
    }
    if (selected == language)
        return;

    QStringList catalogNames{selected.section('-', 0, 0), selected};
    catalogNames.removeDuplicates();
    strings = {};
    for (const auto &name : catalogNames) {
        QFile catalog(":/i18n/" + name + ".json");
        if (catalog.open(QIODevice::ReadOnly)) {
            const auto translations = QJsonDocument::fromJson(catalog.readAll()).object();
            for (auto it = translations.begin(); it != translations.end(); ++it)
                strings.insert(it.key(), it.value());
        }
    }

    language = selected;
    const QLocale locale(language);
    QLocale::setDefault(locale);
    QGuiApplication::setLayoutDirection(locale.textDirection());
    emit changed();
}
