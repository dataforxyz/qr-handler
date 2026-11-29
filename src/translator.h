#pragma once

#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QTimer>
#include <QTranslator>

class Translator : public QTranslator {
    Q_OBJECT

public:
    explicit Translator(QObject *parent = nullptr);
    QString translate(const char *context, const char *source, const char *disambiguation,
                      int count) const override;

signals:
    void changed();

private:
    void reload();
    QFileSystemWatcher watcher;
    QTimer refresh;
    QJsonObject strings;
    QString language;
};
