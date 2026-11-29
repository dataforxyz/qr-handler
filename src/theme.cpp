#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

Theme::Theme(QObject *parent) : QObject(parent)
{
    refresh.setSingleShot(true);
    refresh.setInterval(120);
    const auto schedule = [this] { refresh.start(); };
    connect(&watcher, &QFileSystemWatcher::fileChanged, this, schedule);
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, schedule);
    connect(&refresh, &QTimer::timeout, this, &Theme::reload);
    reload();
}

void Theme::reload()
{
    const QString state = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
    const QString omarchy = state + "/omarchy";
    const QString themePath = omarchy + "/current/theme";
    const QString colors = themePath + "/colors.toml";
    const QString hypr = QDir::homePath() + "/.config/hypr";
    const auto watched = watcher.files() + watcher.directories();
    if (!watched.isEmpty())
        watcher.removePaths(watched);
    for (const auto &path : {omarchy, omarchy + "/current", themePath, colors,
                             hypr, hypr + "/looknfeel.conf"}) {
        if (QFileInfo::exists(path))
            watcher.addPath(path);
    }

    QFile file(colors);
    QString contents;
    if (file.open(QIODevice::ReadOnly))
        contents = QString::fromUtf8(file.readAll());
    const auto color = [&contents](const QString &key, const QColor &fallback) {
        const QRegularExpression pattern("(?m)^\\s*" + key + "\\s*=\\s*[\"\x27](#[0-9a-fA-F]{6})[\"\x27]");
        const QColor value(pattern.match(contents).captured(1));
        return value.isValid() ? value : fallback;
    };
    accent = color("accent", QColor("#ffd60a"));
    background = color("background", QColor("#171917"));
    foreground = color("foreground", QColor("#f0f1ec"));

    if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE")) {
        auto *hyprctl = new QProcess(this);
        connect(hyprctl, &QProcess::finished, this, [this, hyprctl](int code, QProcess::ExitStatus status) {
            const auto option = QJsonDocument::fromJson(hyprctl->readAllStandardOutput()).object();
            if (status == QProcess::NormalExit && code == 0 && option.value("int").isDouble()) {
                radius = qMax(0, option.value("int").toInt());
                emit changed();
            }
            hyprctl->deleteLater();
        });
        connect(hyprctl, &QProcess::errorOccurred, hyprctl, [hyprctl](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                hyprctl->deleteLater();
        });
        hyprctl->start("hyprctl", {"-j", "getoption", "decoration:rounding"});
    }
    emit changed();
}
