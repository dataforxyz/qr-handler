#pragma once

#include <QImage>
#include <QObject>
#include <QQuickPaintedItem>
#include <QString>
#include <QVariantList>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

class CameraPreviewItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(bool mirrored READ mirrored WRITE setMirrored NOTIFY mirroredChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)

public:
    explicit CameraPreviewItem(QQuickItem *parent = nullptr);
    void paint(QPainter *painter) override;

    bool mirrored() const { return m_mirrored; }
    void setMirrored(bool value);
    bool hasFrame() const { return !m_frame.isNull(); }

    Q_INVOKABLE void clear();

public slots:
    void setFrame(const QImage &frame);

signals:
    void mirroredChanged();
    void hasFrameChanged();

private:
    QImage m_frame;
    bool m_mirrored = true;
};

class CameraScanner : public QObject {
    Q_OBJECT

public:
    explicit CameraScanner(QObject *parent = nullptr);
    ~CameraScanner() override;

    // Enumerate usable cameras in priority order:
    // 1. Direct V4L2 hardware cameras (non-MC, non-loopback, e.g. USB UVC)
    // 2. Direct libcamera cameras (MIPI-CSI / ISP cameras)
    // 3. v4l2loopback devices (e.g. Front Camera relay or OBS virtual camera)
    // Raw V4L2_CAP_IO_MC pipeline nodes are excluded.
    static QVariantList devices();

    bool isRunning() const { return m_running.load(); }
    void start(const QString &device, const QString &exposure, const QString &resolution);
    void requestStop();
    void stop();

signals:
    void frameReady(const QImage &frame);
    void statusChanged(const QString &status);
    void decoded(const QString &payload);
    void failed(const QString &error);
    void stopped();

private:
    struct PendingFrame {
        std::vector<uint8_t> gray;
        int width = 0;
        int height = 0;
        uint64_t seq = 0;
    };

    void runCapture(QString device, QString exposure, QString resolution);
    void runDecoder();
    void submitFrame(std::vector<uint8_t> &&gray, int width, int height, const QImage &preview);
    bool runLibcamera(const QString &cameraId, const QString &exposure,
                      int reqW, int reqH, QString &error, bool &busyError);
    bool runV4l2(const QString &devicePath, const QString &exposure,
                 int reqW, int reqH, QString &error);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_foundResult{false};

    std::thread m_captureThread;
    std::thread m_decodeThread;

    std::mutex m_frameMutex;
    std::condition_variable m_frameCv;
    PendingFrame m_pending;
    uint64_t m_nextSeq = 0;

    std::chrono::steady_clock::time_point m_lastPreviewTime{};
};
