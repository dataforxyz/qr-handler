#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor accent MEMBER accent NOTIFY changed)
    Q_PROPERTY(QColor background MEMBER background NOTIFY changed)
    Q_PROPERTY(QColor foreground MEMBER foreground NOTIFY changed)
    Q_PROPERTY(int radius MEMBER radius NOTIFY changed)

public:
    explicit Theme(QObject *parent = nullptr);

signals:
    void changed();

private:
    void reload();
    QFileSystemWatcher watcher;
    QTimer refresh;
    QColor accent, background, foreground;
    int radius = 0;
};
