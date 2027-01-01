#pragma once

#include <QObject>
#include <QJsonObject>
#include <QProcess>
#include <QVariantMap>
#include <functional>

class CameraScanner;

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy MEMBER busy NOTIFY changed)
    Q_PROPERTY(bool cameraRunning READ cameraRunning NOTIFY changed)
    Q_PROPERTY(QString cameraStatus MEMBER cameraStatus NOTIFY changed)
    Q_PROPERTY(QString message MEMBER message NOTIFY changed)
    Q_PROPERTY(QString qrImage MEMBER qrImage NOTIFY changed)
    Q_PROPERTY(QString payload MEMBER payload NOTIFY changed)
    Q_PROPERTY(QString kind MEMBER kind NOTIFY changed)
    Q_PROPERTY(QString network MEMBER network NOTIFY changed)
    Q_PROPERTY(QString password MEMBER password NOTIFY changed)
    Q_PROPERTY(QVariantMap cameraPreferences READ cameraPreferences CONSTANT)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;
    void retranslate();
    Q_INVOKABLE bool barIconVisible() const;
    Q_INVOKABLE void setBarIconVisible(bool visible);
    Q_INVOKABLE QVariantList cameraDevices() const;
    Q_INVOKABLE void attachCameraPreview(QObject *previewItem);
    QVariantMap cameraPreferences() const;
    Q_INVOKABLE void saveCameraPreferences(const QVariantMap &preferences);
    Q_INVOKABLE void create(const QString &type, const QVariantMap &values);
    Q_INVOKABLE void scan(bool camera, const QString &device,
                          const QString &exposure = QString(),
                          const QString &resolution = QString());
    Q_INVOKABLE void cancelCamera();
    Q_INVOKABLE void share(const QString &uuid = QString());
    Q_INVOKABLE void listSavedWifi();
    Q_INVOKABLE void join();
    Q_INVOKABLE void copy(bool secret = false);
    Q_INVOKABLE void clear();
    Q_INVOKABLE QStringList history(bool scans) const;
    Q_INVOKABLE bool clearHistory(bool scans);
    Q_INVOKABLE void openHistory(bool scans, const QString &value);

signals:
    void changed();
    void barIconSaved(bool success);
    void manualRequested(const QString &ssid, bool hidden);
    void savedWifiListed(const QVariantList &profiles);
    void historyChanged();
    void captureFinished();

private:
    using Completion = std::function<void(int, const QByteArray &, const QString &)>;
    QProcess *run(const QString &program, const QStringList &arguments,
                  const QByteArray &input, Completion complete);
    void generate(const QString &text, bool record = false);
    void remember(bool scans, const QString &value);
    QJsonObject readHistory() const;
    bool updateHistory(bool scans, const QString &value);
    void finish(const QString &status);
    void classify();
    bool cameraRunning() const { return cameraActive; }
    QString helper;
    QString historyPath;
    QProcess *activeProcess = nullptr;
    QProcess *joinProcess = nullptr;
    CameraScanner *scanner = nullptr;
    bool cameraActive = false;
    bool cameraCanceled = false;
    QString cameraDecoded;
    QString cameraError;
    QString cameraStatus;
    bool busy = false;
    QString message, qrImage, payload, kind, network, password;
};
