#include "camerascanner.h"
#include "qrdecoder.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef HAVE_LIBCAMERA
#pragma push_macro("slots")
#pragma push_macro("emit")
#undef slots
#undef emit
#include <libcamera/libcamera.h>
#pragma pop_macro("emit")
#pragma pop_macro("slots")
#endif

namespace {

using Clock = std::chrono::steady_clock;

int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do {
        r = ::ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

bool parseResolution(const QString &resolution, int &w, int &h)
{
    static const QRegularExpression re(R"(^([0-9]{2,4})x([0-9]{2,4})$)");
    const auto m = re.match(resolution.trimmed());
    if (!m.hasMatch())
        return false;
    w = m.captured(1).toInt();
    h = m.captured(2).toInt();
    return w >= 160 && h >= 120;
}

struct V4l2CtrlRange {
    bool available = false;
    int32_t min = 0;
    int32_t max = 0;
    int32_t step = 1;
    int32_t saved = 0;
};

V4l2CtrlRange queryCtrl(int fd, uint32_t id)
{
    V4l2CtrlRange r;
    v4l2_queryctrl q{};
    q.id = id;
    if (xioctl(fd, VIDIOC_QUERYCTRL, &q) != 0)
        return r;
    if (q.flags & (V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY))
        return r;
    v4l2_control c{};
    c.id = id;
    if (xioctl(fd, VIDIOC_G_CTRL, &c) != 0)
        return r;
    r.available = true;
    r.min = q.minimum;
    r.max = q.maximum;
    r.step = q.step > 0 ? q.step : 1;
    r.saved = c.value;
    return r;
}

bool setCtrl(int fd, uint32_t id, int32_t value)
{
    v4l2_control c{};
    c.id = id;
    c.value = value;
    return xioctl(fd, VIDIOC_S_CTRL, &c) == 0;
}

int32_t clampStep(const V4l2CtrlRange &r, int32_t value)
{
    value = std::clamp(value, r.min, r.max);
    return r.min + ((value - r.min) / r.step) * r.step;
}

inline uint8_t clampByte(int v)
{
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Downscaled RGB preview from NV12 / YU12 / YV12 (using limited-range YUV expansion
// so loopback feeds don't look grey/washed out in the viewfinder).
QImage yuv420ToPreview(const uint8_t *yPlane, const uint8_t *uPlane, const uint8_t *vPlane,
                       int w, int h, int yStride, int uvStride, bool nv12)
{
    const int scale = (w > 960) ? 2 : 1;
    const int pw = w / scale;
    const int ph = h / scale;
    QImage img(pw, ph, QImage::Format_RGB888);
    for (int py = 0; py < ph; ++py) {
        const int sy = py * scale;
        const uint8_t *yRow = yPlane + static_cast<size_t>(sy) * static_cast<size_t>(yStride);
        const int cy = sy >> 1;
        const uint8_t *uvRow = uPlane + static_cast<size_t>(cy) * static_cast<size_t>(uvStride);
        const uint8_t *vRow = vPlane ? (vPlane + static_cast<size_t>(cy) * static_cast<size_t>(uvStride)) : nullptr;
        uint8_t *dst = img.scanLine(py);
        for (int px = 0; px < pw; ++px) {
            const int sx = px * scale;
            const int yVal = yRow[sx];
            int uVal, vVal;
            if (nv12) {
                const int cx = (sx >> 1) * 2;
                uVal = uvRow[cx] - 128;
                vVal = uvRow[cx + 1] - 128;
            } else {
                const int cx = sx >> 1;
                uVal = uvRow[cx] - 128;
                vVal = vRow[cx] - 128;
            }
            const int c = 298 * (yVal - 16);
            dst[px * 3 + 0] = clampByte((c + 409 * vVal + 128) >> 8);
            dst[px * 3 + 1] = clampByte((c - 100 * uVal - 208 * vVal + 128) >> 8);
            dst[px * 3 + 2] = clampByte((c + 516 * uVal + 128) >> 8);
        }
    }
    return img;
}

void yuyvToGrayAndPreview(const uint8_t *src, int w, int h, int stride,
                          std::vector<uint8_t> &gray, QImage &preview, bool makePreview)
{
    gray.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    const int scale = (w > 960) ? 2 : 1;
    const int pw = w / scale;
    const int ph = h / scale;
    if (makePreview)
        preview = QImage(pw, ph, QImage::Format_RGB888);

    for (int y = 0; y < h; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
        uint8_t *gRow = gray.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w; ++x)
            gRow[x] = row[x * 2];

        if (makePreview && (y % scale) == 0) {
            const int py = y / scale;
            if (py < ph) {
                uint8_t *dst = preview.scanLine(py);
                for (int px = 0; px < pw; ++px) {
                    const int sx = px * scale;
                    const int pair = (sx & ~1) * 2;
                    const int yVal = row[sx * 2];
                    const int uVal = row[pair + 1] - 128;
                    const int vVal = row[pair + 3] - 128;
                    const int c = 298 * (yVal - 16);
                    dst[px * 3 + 0] = clampByte((c + 409 * vVal + 128) >> 8);
                    dst[px * 3 + 1] = clampByte((c - 100 * uVal - 208 * vVal + 128) >> 8);
                    dst[px * 3 + 2] = clampByte((c + 516 * uVal + 128) >> 8);
                }
            }
        }
    }
}

void rgbxToGrayAndPreview(const uint8_t *src, int w, int h, int stride,
                          int bpp, int rOff, int gOff, int bOff,
                          std::vector<uint8_t> &gray, QImage &preview, bool makePreview)
{
    gray.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    const int scale = (w > 960) ? 2 : 1;
    const int pw = w / scale;
    const int ph = h / scale;
    if (makePreview)
        preview = QImage(pw, ph, QImage::Format_RGB888);

    for (int y = 0; y < h; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
        uint8_t *gRow = gray.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = 0; x < w; ++x) {
            const uint8_t *p = row + x * bpp;
            gRow[x] = static_cast<uint8_t>((77 * p[rOff] + 150 * p[gOff] + 29 * p[bOff]) >> 8);
        }
        if (makePreview && (y % scale) == 0) {
            const int py = y / scale;
            if (py < ph) {
                uint8_t *dst = preview.scanLine(py);
                for (int px = 0; px < pw; ++px) {
                    const uint8_t *p = row + (px * scale) * bpp;
                    dst[px * 3 + 0] = p[rOff];
                    dst[px * 3 + 1] = p[gOff];
                    dst[px * 3 + 2] = p[bOff];
                }
            }
        }
    }
}

#ifdef HAVE_LIBCAMERA
void ensureSoftIspCpuMode()
{
    // Avoid the libcamera 0.7.x SoftISP GPU EGL context CMA leak on repeated opens.
    if (!std::getenv("LIBCAMERA_SOFTISP_MODE"))
        setenv("LIBCAMERA_SOFTISP_MODE", "cpu", 0);
}

QString findSensorSubdevPath(const QString &model)
{
    if (model.isEmpty())
        return {};
    const QDir sysfs("/sys/class/video4linux");
    const auto entries = sysfs.entryList({"v4l-subdev*"}, QDir::Dirs | QDir::NoDotAndDotDot);
    const QString prefix = model + " ";
    for (const auto &entry : entries) {
        QFile f(sysfs.filePath(entry + "/name"));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QString name = QString::fromUtf8(f.readAll()).trimmed();
        if (name == model || name.startsWith(prefix)) {
            const QString devPath = "/dev/" + entry;
            const int fd = ::open(QFile::encodeName(devPath).constData(), O_RDWR | O_CLOEXEC);
            if (fd != -1) {
                const auto exp = queryCtrl(fd, V4L2_CID_EXPOSURE);
                const auto gain = queryCtrl(fd, V4L2_CID_ANALOGUE_GAIN);
                ::close(fd);
                if (exp.available && gain.available)
                    return devPath;
            }
        }
    }
    return {};
}

// Create a temporary SoftISP tuning file based on the system tuning file for
// `model` with the `Agc` algorithm removed, allowing clean manual exposure and
// gain bracketing on libcamera SoftISP sensors.
bool writeManualSoftIspTuning(const QString &dirPath, const QString &model)
{
    if (model.isEmpty())
        return false;
    QString srcPath = QString("/usr/share/libcamera/ipa/simple/%1.yaml").arg(model);
    if (!QFileInfo::exists(srcPath))
        srcPath = "/usr/share/libcamera/ipa/simple/uncalibrated.yaml";
    QFile src(srcPath);
    if (!src.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;

    const QString simpleDir = dirPath + "/simple";
    if (!QDir().mkpath(simpleDir))
        return false;
    QFile dst(simpleDir + "/" + model + ".yaml");
    if (!dst.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;

    QTextStream in(&src);
    QTextStream out(&dst);
    bool skippingAgc = false;
    int agcIndent = -1;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        int indent = 0;
        while (indent < line.size() && line[indent] == ' ')
            ++indent;
        const QString trimmed = line.mid(indent);
        if (skippingAgc) {
            if (!trimmed.isEmpty() && !trimmed.startsWith('#') && indent <= agcIndent)
                skippingAgc = false;
            else
                continue;
        }
        if (trimmed.startsWith("- Agc:") || trimmed == "- Agc") {
            skippingAgc = true;
            agcIndent = indent;
            continue;
        }
        out << line << '\n';
    }
    return dst.flush();
}
#endif

} // namespace

// ---- CameraPreviewItem ------------------------------------------------------

CameraPreviewItem::CameraPreviewItem(QQuickItem *parent) : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    setOpaquePainting(true);
}

void CameraPreviewItem::setMirrored(bool value)
{
    if (m_mirrored == value)
        return;
    m_mirrored = value;
    emit mirroredChanged();
    update();
}

void CameraPreviewItem::clear()
{
    if (m_frame.isNull())
        return;
    m_frame = QImage();
    emit hasFrameChanged();
    update();
}

void CameraPreviewItem::setFrame(const QImage &frame)
{
    const bool hadFrame = !m_frame.isNull();
    m_frame = frame;
    if (hadFrame != !m_frame.isNull())
        emit hasFrameChanged();
    update();
}

void CameraPreviewItem::paint(QPainter *painter)
{
    const QRectF bounds = boundingRect();
    painter->fillRect(bounds, Qt::black);
    if (m_frame.isNull() || bounds.width() <= 0 || bounds.height() <= 0)
        return;

    const QSizeF imgSize = m_frame.size();
    const qreal scale = std::min(bounds.width() / imgSize.width(),
                                 bounds.height() / imgSize.height());
    const qreal drawW = imgSize.width() * scale;
    const qreal drawH = imgSize.height() * scale;
    const QRectF target((bounds.width() - drawW) / 2.0,
                        (bounds.height() - drawH) / 2.0,
                        drawW, drawH);

    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (m_mirrored) {
        painter->save();
        painter->translate(target.left() + target.right(), 0);
        painter->scale(-1.0, 1.0);
        painter->drawImage(target, m_frame);
        painter->restore();
    } else {
        painter->drawImage(target, m_frame);
    }
}

// ---- CameraScanner ----------------------------------------------------------

CameraScanner::CameraScanner(QObject *parent) : QObject(parent)
{
}

CameraScanner::~CameraScanner()
{
    stop();
}

QVariantList CameraScanner::devices()
{
    QVariantList directV4l2;
    QVariantList libcameraList;
    QVariantList loopbackV4l2;

    const QDir devDir("/dev");
    QStringList entries = devDir.entryList({"video*"}, QDir::System);
    QCollator collator;
    collator.setNumericMode(true);
    std::sort(entries.begin(), entries.end(), collator);

    for (const auto &entry : entries) {
        const QString path = devDir.filePath(entry);
        const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd == -1)
            continue;
        v4l2_capability cap{};
        const int rc = xioctl(fd, VIDIOC_QUERYCAP, &cap);
        ::close(fd);
        if (rc != 0)
            continue;
        const auto flags = (cap.capabilities & V4L2_CAP_DEVICE_CAPS)
            ? cap.device_caps : cap.capabilities;
        // Skip raw Media Controller ISP/CSI nodes (e.g., qcom-camss, ipu6) that
        // cannot be opened directly as standalone V4L2 webcams.
        if ((flags & V4L2_CAP_IO_MC) || !(flags & V4L2_CAP_VIDEO_CAPTURE))
            continue;
        const QString driver = QString::fromUtf8(reinterpret_cast<const char *>(cap.driver),
                                                 strnlen(reinterpret_cast<const char *>(cap.driver),
                                                         sizeof cap.driver));
        const QString card = QString::fromUtf8(reinterpret_cast<const char *>(cap.card),
                                               strnlen(reinterpret_cast<const char *>(cap.card),
                                                       sizeof cap.card));
        const QVariantMap item{
            {"label", card.isEmpty() ? path : QString("%1 (%2)").arg(card, path)},
            {"value", path}
        };
        if (driver.contains("loopback", Qt::CaseInsensitive))
            loopbackV4l2.append(item);
        else
            directV4l2.append(item);
    }

#ifdef HAVE_LIBCAMERA
    ensureSoftIspCpuMode();
    {
        auto cm = std::make_unique<libcamera::CameraManager>();
        if (cm->start() == 0) {
            for (const auto &cam : cm->cameras()) {
                const QString id = QString::fromStdString(cam->id());
                // UVC USB cameras are already exposed directly via V4L2 above.
                if (id.contains("/usb", Qt::CaseInsensitive))
                    continue;
                QString baseName = QCoreApplication::translate("Backend", "Camera");
                if (const auto loc = cam->properties().get(libcamera::properties::Location)) {
                    if (*loc == libcamera::properties::CameraLocationFront)
                        baseName = QCoreApplication::translate("Backend", "Front Camera");
                    else if (*loc == libcamera::properties::CameraLocationBack)
                        baseName = QCoreApplication::translate("Backend", "Back Camera");
                    else if (*loc == libcamera::properties::CameraLocationExternal)
                        baseName = QCoreApplication::translate("Backend", "External Camera");
                }
                libcameraList.append(QVariantMap{
                    {"label", QString("%1 (libcamera)").arg(baseName)},
                    {"value", QString("libcamera:%1").arg(id)}
                });
            }
            cm->stop();
        }
    }
#endif

    QVariantList all;
    all.append(directV4l2);
    all.append(libcameraList);
    all.append(loopbackV4l2);
    return all;
}

void CameraScanner::start(const QString &device, const QString &exposure, const QString &resolution)
{
    stop();
    m_stopRequested.store(false);
    m_foundResult.store(false);
    m_running.store(true);
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_pending = PendingFrame{};
        m_nextSeq = 0;
    }
    m_lastPreviewTime = Clock::time_point{};

    m_captureThread = std::thread(&CameraScanner::runCapture, this, device, exposure, resolution);
}

void CameraScanner::requestStop()
{
    m_stopRequested.store(true);
    m_frameCv.notify_all();
}

void CameraScanner::stop()
{
    m_stopRequested.store(true);
    m_frameCv.notify_all();
    if (m_captureThread.joinable())
        m_captureThread.join();
    m_running.store(false);
}

void CameraScanner::submitFrame(std::vector<uint8_t> &&gray, int width, int height,
                                const QImage &preview)
{
    if (m_stopRequested.load() || m_foundResult.load())
        return;

    if (!preview.isNull())
        emit frameReady(preview);

    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_pending.gray = std::move(gray);
        m_pending.width = width;
        m_pending.height = height;
        m_pending.seq = ++m_nextSeq;
    }
    m_frameCv.notify_one();
}

void CameraScanner::runDecoder()
{
    uint64_t lastProcessed = 0;
    while (!m_stopRequested.load()) {
        std::vector<uint8_t> gray;
        int w = 0, h = 0;
        {
            std::unique_lock<std::mutex> lock(m_frameMutex);
            m_frameCv.wait(lock, [this, lastProcessed] {
                return m_stopRequested.load() || m_pending.seq > lastProcessed;
            });
            if (m_stopRequested.load())
                break;
            gray = std::move(m_pending.gray);
            w = m_pending.width;
            h = m_pending.height;
            lastProcessed = m_pending.seq;
        }
        if (gray.empty() || w < 16 || h < 16)
            continue;

        const QrDecodeResult res = QrDecoder::decodeGrayscale(gray.data(), w, h, w);
        if (res.found && !m_stopRequested.load()) {
            m_foundResult.store(true);
            if (res.binary)
                emit failed(QCoreApplication::translate("Backend", "This QR code contains binary data."));
            else
                emit decoded(res.text);
            m_stopRequested.store(true);
            break;
        }
    }
}

void CameraScanner::runCapture(QString device, QString exposure, QString resolution)
{
    const QString effectiveExposure = exposure.isEmpty() ? QStringLiteral("adaptive") : exposure;
    int reqW = 0, reqH = 0;
    parseResolution(resolution, reqW, reqH);

    emit statusChanged(QCoreApplication::translate("Backend", "Starting camera…"));

    const bool autoSelect = device.isEmpty();
    QStringList candidates;
    if (autoSelect) {
        for (const auto &entry : devices())
            candidates.append(entry.toMap().value("value").toString());
    } else {
        candidates.append(device);
    }

    if (candidates.isEmpty()) {
        m_stopRequested.store(true);
        m_frameCv.notify_all();
        m_running.store(false);
        emit failed(QCoreApplication::translate("Backend", "No cameras detected."));
        emit stopped();
        return;
    }

    std::thread decodeThread(&CameraScanner::runDecoder, this);

    QString lastError;
    bool ranOk = false;

    for (const QString &candidate : candidates) {
        if (m_stopRequested.load())
            break;

        if (candidate.startsWith("libcamera:")) {
            bool busyError = false;
            const QString camId = candidate.mid(10);
            if (runLibcamera(camId, autoSelect, effectiveExposure, reqW, reqH, lastError, busyError)) {
                ranOk = true;
                break;
            }
            // If libcamera is busy (e.g. v4l2-relayd is serving another app),
            // let Automatic mode fall through to the next candidate (/dev/video50).
            if (autoSelect && busyError)
                continue;
            if (!autoSelect)
                break;
        } else {
            if (runV4l2(candidate, effectiveExposure, reqW, reqH, lastError)) {
                ranOk = true;
                break;
            }
            if (!autoSelect)
                break;
        }
    }

    m_stopRequested.store(true);
    m_frameCv.notify_all();
    // Wait for the decoder thread to finish emitting any queued decoded()/failed()
    // signal before emitting stopped(), so the UI receives results strictly in order.
    if (decodeThread.joinable())
        decodeThread.join();
    m_running.store(false);

    if (!m_foundResult.load() && !ranOk && !lastError.isEmpty())
        emit failed(lastError);
    emit stopped();
}

bool CameraScanner::runLibcamera(const QString &cameraId, bool allowFallback, const QString &exposure,
                                 int reqW, int reqH, QString &error, bool &busyError)
{
    busyError = false;
#ifndef HAVE_LIBCAMERA
    Q_UNUSED(cameraId);
    Q_UNUSED(allowFallback);
    Q_UNUSED(exposure);
    Q_UNUSED(reqW);
    Q_UNUSED(reqH);
    error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
    return false;
#else
    using namespace libcamera;
    ensureSoftIspCpuMode();

    if (!allowFallback && cameraId.isEmpty()) {
        error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(cameraId);
        return false;
    }

    // First probe the camera model & controls so we know whether it supports
    // native libcamera exposure controls or SoftISP subdev exposure bracketing.
    QString model;
    bool hasNativeExposureValue = false;
    bool hasNativeContrast = false;
    bool hasNativeGamma = false;
    {
        auto probeCm = std::make_unique<CameraManager>();
        if (probeCm->start() != 0) {
            error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
            return false;
        }
        std::shared_ptr<Camera> probeCam = probeCm->get(cameraId.toStdString());
        if (!probeCam && allowFallback && !probeCm->cameras().empty())
            probeCam = probeCm->cameras().front();
        if (!probeCam) {
            probeCm->stop();
            error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(cameraId);
            return false;
        }
        if (const auto m = probeCam->properties().get(properties::Model))
            model = QString::fromUtf8(m->data(), static_cast<qsizetype>(m->size()));
        hasNativeExposureValue = probeCam->controls().find(&controls::ExposureValue) != probeCam->controls().end();
        hasNativeContrast = probeCam->controls().find(&controls::Contrast) != probeCam->controls().end();
        hasNativeGamma = probeCam->controls().find(&controls::Gamma) != probeCam->controls().end();
        probeCam.reset();
        probeCm->stop();
    }

    QString subdevPath;
    int subdevFd = -1;
    V4l2CtrlRange expRange, againRange, dgainRange;
    if (!hasNativeExposureValue && exposure != "auto") {
        subdevPath = findSensorSubdevPath(model);
        if (!subdevPath.isEmpty()) {
            subdevFd = ::open(QFile::encodeName(subdevPath).constData(), O_RDWR | O_CLOEXEC);
            if (subdevFd != -1) {
                expRange = queryCtrl(subdevFd, V4L2_CID_EXPOSURE);
                againRange = queryCtrl(subdevFd, V4L2_CID_ANALOGUE_GAIN);
                dgainRange = queryCtrl(subdevFd, V4L2_CID_DIGITAL_GAIN);
            }
        }
    }

    // On SoftISP cameras without native libcamera EV controls, we disable Agc
    // only for glare or adaptive modes when the sensor subdev exposes exposure,
    // analogue gain, and digital gain. A single uninterrupted stream then sweeps
    // digital_gain + libcamera Gamma/Contrast live with zero stream restarts.
    const bool useSubdevAdaptive = !hasNativeExposureValue && expRange.available
                                   && againRange.available && dgainRange.available
                                   && (exposure == "adaptive" || exposure == "glare");
    const bool useSubdevLowLight = !hasNativeExposureValue && dgainRange.available
                                   && exposure == "low-light";

    if (!hasNativeExposureValue && !useSubdevAdaptive && !useSubdevLowLight
        && (exposure == "glare" || exposure == "low-light")) {
        if (subdevFd != -1)
            ::close(subdevFd);
        error = QCoreApplication::translate("Backend", "Manual exposure is unavailable. Try the camera default.");
        return false;
    }

    struct SubdevGuard {
        int fd;
        V4l2CtrlRange exp, again, dgain;
        bool restoreAll;
        bool restoreDGain;
        ~SubdevGuard() {
            if (fd != -1) {
                if (restoreAll) {
                    if (exp.available) setCtrl(fd, V4L2_CID_EXPOSURE, exp.saved);
                    if (again.available) setCtrl(fd, V4L2_CID_ANALOGUE_GAIN, again.saved);
                    if (dgain.available) setCtrl(fd, V4L2_CID_DIGITAL_GAIN, dgain.saved);
                } else if (restoreDGain && dgain.available) {
                    setCtrl(fd, V4L2_CID_DIGITAL_GAIN, dgain.saved);
                }
                ::close(fd);
            }
        }
    } subdevGuard{subdevFd, expRange, againRange, dgainRange, useSubdevAdaptive, useSubdevLowLight};

    // For SoftISP manual/adaptive exposure, temporarily load a no-Agc tuning file
    // so libcamera's SoftISP doesn't fight our sensor exposure/gain settings.
    QTemporaryDir ipaTempDir;
    const char *prevIpaEnv = std::getenv("LIBCAMERA_IPA_CONFIG_PATH");
    const QByteArray savedIpaEnv = prevIpaEnv ? QByteArray(prevIpaEnv) : QByteArray();
    bool overrodeIpaEnv = false;
    if (useSubdevAdaptive && ipaTempDir.isValid() && writeManualSoftIspTuning(ipaTempDir.path(), model)) {
        setenv("LIBCAMERA_IPA_CONFIG_PATH", QFile::encodeName(ipaTempDir.path()).constData(), 1);
        overrodeIpaEnv = true;
    }

    auto cm = std::make_unique<CameraManager>();
    const int cmStartRc = cm->start();
    if (overrodeIpaEnv) {
        if (prevIpaEnv)
            setenv("LIBCAMERA_IPA_CONFIG_PATH", savedIpaEnv.constData(), 1);
        else
            unsetenv("LIBCAMERA_IPA_CONFIG_PATH");
    }
    if (cmStartRc != 0) {
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    std::shared_ptr<Camera> cam = cm->get(cameraId.toStdString());
    if (!cam && allowFallback && !cm->cameras().empty())
        cam = cm->cameras().front();
    if (!cam) {
        cm->stop();
        error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(cameraId);
        return false;
    }
    if (cam->acquire() != 0) {
        busyError = true;
        cam.reset();
        cm->stop();
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    auto config = cam->generateConfiguration({StreamRole::Viewfinder});
    if (!config || config->empty()) {
        cam->release();
        cam.reset();
        cm->stop();
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    StreamConfiguration &scfg = config->at(0);
    scfg.size = (reqW > 0 && reqH > 0) ? Size(static_cast<unsigned>(reqW), static_cast<unsigned>(reqH))
                                       : Size(1920, 1080);
    scfg.pixelFormat = formats::ABGR8888;
    if (config->validate() == CameraConfiguration::Invalid) {
        cam->release();
        cam.reset();
        cm->stop();
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }
    if (cam->configure(config.get()) != 0) {
        cam->release();
        cam.reset();
        cm->stop();
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    Stream *stream = scfg.stream();
    const int width = static_cast<int>(scfg.size.width);
    const int height = static_cast<int>(scfg.size.height);
    const int stride = static_cast<int>(scfg.stride);
    const PixelFormat pixFmt = scfg.pixelFormat;

    auto allocator = std::make_unique<FrameBufferAllocator>(cam);
    if (allocator->allocate(stream) < 0) {
        allocator.reset();
        cam->release();
        cam.reset();
        cm->stop();
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    struct MappedBuf {
        void *addr = nullptr;
        size_t size = 0;
    };
    std::vector<MappedBuf> maps;
    std::vector<std::unique_ptr<Request>> requests;
    for (const auto &buf : allocator->buffers(stream)) {
        const auto &plane = buf->planes()[0];
        void *mem = ::mmap(nullptr, plane.length, PROT_READ, MAP_SHARED, plane.fd.get(), plane.offset);
        if (mem == MAP_FAILED)
            continue;
        maps.push_back({mem, plane.length});
        auto req = cam->createRequest(maps.size() - 1);
        if (!req || req->addBuffer(stream, buf.get()) < 0)
            continue;
        requests.push_back(std::move(req));
    }

    if (requests.empty()) {
        for (const auto &m : maps)
            ::munmap(m.addr, m.size);
        allocator->free(stream);
        allocator.reset();
        cam->release();
        cam.reset();
        cm->stop();
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    // Build live single-stream exposure steps (ZERO cam->stop()/cam->start() restarts).
    struct LiveStep {
        int32_t dgain = -1;
        float ev = 0.0f;
        float gamma = 2.0f;
        float contrast = 1.2f;
        QString label;
    };
    std::vector<LiveStep> steps;

    if (useSubdevAdaptive) {
        const auto pct = [](const V4l2CtrlRange &r, double frac) {
            return clampStep(r, r.min + static_cast<int32_t>(std::lround((r.max - r.min) * frac)));
        };
        const auto mult = [](const V4l2CtrlRange &r, int factor) {
            return clampStep(r, r.min * factor);
        };

        if (exposure == "glare") {
            // Fixed low sensor exposure + minimum gain for continuous glare rejection.
            setCtrl(subdevFd, V4L2_CID_EXPOSURE, pct(expRange, 0.25));
            setCtrl(subdevFd, V4L2_CID_ANALOGUE_GAIN, againRange.min);
            setCtrl(subdevFd, V4L2_CID_DIGITAL_GAIN, dgainRange.min);
            steps = {
                {dgainRange.min, 0.0f, 1.80f, 1.35f, QCoreApplication::translate("Backend", "Reducing glare")},
                {dgainRange.min, 0.0f, 1.10f, 1.45f, QCoreApplication::translate("Backend", "Bright screen")}
            };
        } else {
            // Adaptive: balanced mid-exposure base that sweeps live across ~8 stops
            // via sensor digital_gain + 10-bit SoftISP Gamma/Contrast without restarting.
            setCtrl(subdevFd, V4L2_CID_EXPOSURE, pct(expRange, 0.60));
            setCtrl(subdevFd, V4L2_CID_ANALOGUE_GAIN, clampStep(againRange, againRange.min * 2));
            setCtrl(subdevFd, V4L2_CID_DIGITAL_GAIN, mult(dgainRange, 6));
            steps = {
                {mult(dgainRange, 6),  0.0f, 2.20f, 1.25f, QCoreApplication::translate("Backend", "Normal exposure")},
                {dgainRange.min,       0.0f, 1.60f, 1.35f, QCoreApplication::translate("Backend", "Reducing glare")},
                {dgainRange.min,       0.0f, 1.00f, 1.45f, QCoreApplication::translate("Backend", "Bright screen")},
                {mult(dgainRange, 14), 0.0f, 2.40f, 1.20f, QCoreApplication::translate("Backend", "Low light")}
            };
        }
    } else if (useSubdevLowLight) {
        const int32_t dgHigh = clampStep(dgainRange, dgainRange.min * 4);
        setCtrl(subdevFd, V4L2_CID_DIGITAL_GAIN, dgHigh);
        steps = {{dgHigh, 0.0f, 2.30f, 1.20f, QCoreApplication::translate("Backend", "Low light")}};
    } else if (hasNativeExposureValue) {
        if (exposure == "glare")
            steps = {{-1, -2.5f, 2.0f, 1.25f, QCoreApplication::translate("Backend", "Reducing glare")}};
        else if (exposure == "low-light")
            steps = {{-1, 1.5f, 2.2f, 1.20f, QCoreApplication::translate("Backend", "Low light")}};
        else if (exposure == "adaptive")
            steps = {
                {-1,  0.0f, 2.0f, 1.20f, QCoreApplication::translate("Backend", "Normal exposure")},
                {-1, -2.0f, 2.0f, 1.30f, QCoreApplication::translate("Backend", "Reducing glare")},
                {-1, -3.5f, 1.9f, 1.35f, QCoreApplication::translate("Backend", "Bright screen")},
                {-1,  1.5f, 2.2f, 1.20f, QCoreApplication::translate("Backend", "Low light")}
            };
        else
            steps = {{-1, 0.0f, 2.0f, 1.20f, QCoreApplication::translate("Backend", "Normal exposure")}};
    } else {
        steps = {{-1, 0.0f, 2.0f, 1.20f, QCoreApplication::translate("Backend", "Normal exposure")}};
    }

    std::mutex reqMtx;
    std::condition_variable reqCv;
    std::atomic<float> activeGamma{steps[0].gamma};
    std::atomic<float> activeContrast{steps[0].contrast};
    std::atomic<float> activeEv{steps[0].ev};

    cam->requestCompleted.connect(cam.get(), [&](Request *req) {
        if (req->status() == Request::RequestCancelled)
            return;

        const size_t idx = static_cast<size_t>(req->cookie());
        if (idx < maps.size() && !m_stopRequested.load()) {
            const auto *data = static_cast<const uint8_t *>(maps[idx].addr);
            const auto now = Clock::now();
            const bool makePreview = (m_lastPreviewTime == Clock::time_point{})
                || std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastPreviewTime).count() >= 33;
            if (makePreview)
                m_lastPreviewTime = now;

            std::vector<uint8_t> gray;
            QImage preview;
            if (pixFmt == formats::ABGR8888 || pixFmt == formats::XBGR8888) {
                rgbxToGrayAndPreview(data, width, height, stride, 4, 0, 1, 2, gray, preview, makePreview);
            } else if (pixFmt == formats::ARGB8888 || pixFmt == formats::XRGB8888) {
                rgbxToGrayAndPreview(data, width, height, stride, 4, 2, 1, 0, gray, preview, makePreview);
            } else if (pixFmt == formats::BGR888) {
                rgbxToGrayAndPreview(data, width, height, stride, 3, 0, 1, 2, gray, preview, makePreview);
            } else if (pixFmt == formats::RGB888) {
                rgbxToGrayAndPreview(data, width, height, stride, 3, 2, 1, 0, gray, preview, makePreview);
            } else if (pixFmt == formats::NV12) {
                gray.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
                for (int y = 0; y < height; ++y)
                    std::copy_n(data + static_cast<size_t>(y) * static_cast<size_t>(stride),
                                width, gray.data() + static_cast<size_t>(y) * static_cast<size_t>(width));
                if (makePreview) {
                    const uint8_t *uv = data + static_cast<size_t>(stride) * static_cast<size_t>(height);
                    preview = yuv420ToPreview(data, uv, nullptr, width, height, stride, stride, true);
                }
            }

            if (!gray.empty())
                submitFrame(std::move(gray), width, height, preview);
        }

        if (!m_stopRequested.load()) {
            req->reuse(Request::ReuseBuffers);
            if (hasNativeGamma)
                req->controls().set(controls::Gamma, activeGamma.load());
            if (hasNativeContrast)
                req->controls().set(controls::Contrast, activeContrast.load());
            if (hasNativeExposureValue)
                req->controls().set(controls::ExposureValue, activeEv.load());
            cam->queueRequest(req);
        } else {
            reqCv.notify_all();
        }
    });

    emit statusChanged(steps[0].label);
    bool startedAny = false;
    if (cam->start() == 0) {
        startedAny = true;
        for (auto &req : requests) {
            req->reuse(Request::ReuseBuffers);
            if (hasNativeGamma)
                req->controls().set(controls::Gamma, activeGamma.load());
            if (hasNativeContrast)
                req->controls().set(controls::Contrast, activeContrast.load());
            if (hasNativeExposureValue)
                req->controls().set(controls::ExposureValue, activeEv.load());
            cam->queueRequest(req.get());
        }

        size_t stepIdx = 0;
        auto nextSwitch = Clock::now() + std::chrono::milliseconds(700);
        while (!m_stopRequested.load()) {
            if (steps.size() > 1 && Clock::now() >= nextSwitch) {
                stepIdx = (stepIdx + 1) % steps.size();
                const LiveStep &s = steps[stepIdx];
                if (useSubdevAdaptive && s.dgain >= 0)
                    setCtrl(subdevFd, V4L2_CID_DIGITAL_GAIN, s.dgain);
                activeGamma.store(s.gamma);
                activeContrast.store(s.contrast);
                activeEv.store(s.ev);
                emit statusChanged(s.label);
                nextSwitch = Clock::now() + std::chrono::milliseconds(700);
            }
            std::unique_lock<std::mutex> lk(reqMtx);
            reqCv.wait_for(lk, std::chrono::milliseconds(40), [this] {
                return m_stopRequested.load();
            });
        }
        cam->stop();
    } else {
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
    }

    for (const auto &m : maps)
        ::munmap(m.addr, m.size);
    requests.clear();
    allocator->free(stream);
    allocator.reset();
    cam->release();
    cam.reset();
    cm->stop();

    return startedAny;
#endif
}

bool CameraScanner::runV4l2(const QString &devicePath, const QString &exposure,
                            int reqW, int reqH, QString &error)
{
    if (!devicePath.startsWith('/')) {
        error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(devicePath);
        return false;
    }

    const int fd = ::open(QFile::encodeName(devicePath).constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd == -1) {
        error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(devicePath);
        return false;
    }

    struct FdGuard {
        int fd;
        ~FdGuard() { if (fd != -1) ::close(fd); }
    } fdGuard{fd};

    v4l2_capability cap{};
    if (xioctl(fd, VIDIOC_QUERYCAP, &cap) != 0) {
        error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(devicePath);
        return false;
    }
    const auto flags = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
    if ((flags & V4L2_CAP_IO_MC) || !(flags & V4L2_CAP_VIDEO_CAPTURE)) {
        error = QCoreApplication::translate("Backend", "Camera device is unavailable: %1").arg(devicePath);
        return false;
    }

    // Check UVC/V4L2 exposure controls (auto_exposure + exposure_time_absolute).
    const V4l2CtrlRange autoExp = queryCtrl(fd, V4L2_CID_EXPOSURE_AUTO);
    const V4l2CtrlRange absExp = queryCtrl(fd, V4L2_CID_EXPOSURE_ABSOLUTE);
    const bool hasExposure = autoExp.available && absExp.available;

    if (!hasExposure && (exposure == "glare" || exposure == "low-light")) {
        error = QCoreApplication::translate("Backend", "Manual exposure is unavailable. Try the camera default.");
        return false;
    }

    struct ExposureRestore {
        int fd;
        V4l2CtrlRange autoExp, absExp;
        bool dirty = false;
        ~ExposureRestore() {
            if (dirty && fd != -1) {
                setCtrl(fd, V4L2_CID_EXPOSURE_ABSOLUTE, absExp.saved);
                setCtrl(fd, V4L2_CID_EXPOSURE_AUTO, autoExp.saved);
            }
        }
    } expGuard{fd, autoExp, absExp, false};

    auto applyManualExposure = [&](int32_t target) -> bool {
        if (!hasExposure)
            return false;
        expGuard.dirty = true;
        if (!setCtrl(fd, V4L2_CID_EXPOSURE_AUTO, V4L2_EXPOSURE_MANUAL))
            return false;
        return setCtrl(fd, V4L2_CID_EXPOSURE_ABSOLUTE, clampStep(absExp, target));
    };

    auto restoreAutoExposure = [&]() {
        if (expGuard.dirty) {
            setCtrl(fd, V4L2_CID_EXPOSURE_ABSOLUTE, absExp.saved);
            setCtrl(fd, V4L2_CID_EXPOSURE_AUTO, autoExp.saved);
            expGuard.dirty = false;
        }
    };

    if (exposure == "glare") {
        if (!applyManualExposure(30)) {
            error = QCoreApplication::translate("Backend", "Manual exposure is unavailable. Try the camera default.");
            return false;
        }
        emit statusChanged(QCoreApplication::translate("Backend", "Reducing glare"));
    } else if (exposure == "low-light") {
        if (!applyManualExposure(200)) {
            error = QCoreApplication::translate("Backend", "Manual exposure is unavailable. Try the camera default.");
            return false;
        }
        emit statusChanged(QCoreApplication::translate("Backend", "Low light"));
    } else {
        emit statusChanged(QCoreApplication::translate("Backend", "Normal exposure"));
    }

    // Negotiate format: prefer crisp full-resolution formats (NV12/YU12/YUYV/MJPEG)
    // and fall back to any supported format if the requested size isn't available.
    v4l2_format fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    const uint32_t preferredFormats[] = {
        V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_YUV420, V4L2_PIX_FMT_YVU420,
        V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_MJPEG
    };
    bool fmtSet = false;
    const uint32_t wantW = reqW > 0 ? static_cast<uint32_t>(reqW) : 1280;
    const uint32_t wantH = reqH > 0 ? static_cast<uint32_t>(reqH) : 720;
    for (int pass = 0; pass < 2 && !fmtSet; ++pass) {
        for (uint32_t pf : preferredFormats) {
            v4l2_format tryFmt{};
            tryFmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            tryFmt.fmt.pix.width = wantW;
            tryFmt.fmt.pix.height = wantH;
            tryFmt.fmt.pix.pixelformat = pf;
            tryFmt.fmt.pix.field = V4L2_FIELD_NONE;
            if (xioctl(fd, VIDIOC_S_FMT, &tryFmt) == 0 && tryFmt.fmt.pix.pixelformat == pf) {
                if (pass == 0 && (tryFmt.fmt.pix.width < wantW || tryFmt.fmt.pix.height < wantH))
                    continue;
                fmt = tryFmt;
                fmtSet = true;
                break;
            }
        }
    }
    if (!fmtSet) {
        if (xioctl(fd, VIDIOC_G_FMT, &fmt) != 0) {
            error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
            return false;
        }
    }

    const int width = static_cast<int>(fmt.fmt.pix.width);
    const int height = static_cast<int>(fmt.fmt.pix.height);
    const int stride = fmt.fmt.pix.bytesperline > 0 ? static_cast<int>(fmt.fmt.pix.bytesperline) : width;
    const uint32_t pixFmt = fmt.fmt.pix.pixelformat;

    v4l2_requestbuffers reqBufs{};
    reqBufs.count = 4;
    reqBufs.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    reqBufs.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &reqBufs) != 0 || reqBufs.count == 0) {
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    struct MmapBuf { void *addr = nullptr; size_t len = 0; };
    std::vector<MmapBuf> bufs(reqBufs.count);
    for (uint32_t i = 0; i < reqBufs.count; ++i) {
        v4l2_buffer b{};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        if (xioctl(fd, VIDIOC_QUERYBUF, &b) != 0) {
            for (const auto &m : bufs) if (m.addr) ::munmap(m.addr, m.len);
            error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
            return false;
        }
        void *mem = ::mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        if (mem == MAP_FAILED) {
            for (const auto &m : bufs) if (m.addr) ::munmap(m.addr, m.len);
            error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
            return false;
        }
        bufs[i] = {mem, b.length};
        xioctl(fd, VIDIOC_QBUF, &b);
    }

    v4l2_buf_type bufType = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd, VIDIOC_STREAMON, &bufType) != 0) {
        for (const auto &m : bufs) ::munmap(m.addr, m.len);
        error = QCoreApplication::translate("Backend", "Could not start the camera preview. Check permissions or try another device.");
        return false;
    }

    int adaptPhase = 0;
    auto nextAdapt = Clock::now() + std::chrono::milliseconds(600);

    while (!m_stopRequested.load()) {
        if (exposure == "adaptive" && hasExposure && Clock::now() >= nextAdapt) {
            adaptPhase = (adaptPhase + 1) % 3;
            if (adaptPhase == 1) {
                applyManualExposure(30);
                emit statusChanged(QCoreApplication::translate("Backend", "Reducing glare"));
            } else if (adaptPhase == 2) {
                applyManualExposure(200);
                emit statusChanged(QCoreApplication::translate("Backend", "Low light"));
            } else {
                restoreAutoExposure();
                emit statusChanged(QCoreApplication::translate("Backend", "Normal exposure"));
            }
            nextAdapt = Clock::now() + std::chrono::milliseconds(600);
        }

        pollfd pfd{fd, POLLIN, 0};
        const int prc = ::poll(&pfd, 1, 100);
        if (prc <= 0)
            continue;

        v4l2_buffer b{};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_DQBUF, &b) != 0) {
            if (errno == EAGAIN)
                continue;
            break;
        }

        if (b.index < bufs.size() && b.bytesused > 0) {
            const auto *data = static_cast<const uint8_t *>(bufs[b.index].addr);
            const auto now = Clock::now();
            const bool makePreview = (m_lastPreviewTime == Clock::time_point{})
                || std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastPreviewTime).count() >= 33;
            if (makePreview)
                m_lastPreviewTime = now;

            std::vector<uint8_t> gray;
            QImage preview;
            int fw = width, fh = height;

            if (pixFmt == V4L2_PIX_FMT_NV12) {
                gray.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
                for (int y = 0; y < height; ++y)
                    std::copy_n(data + static_cast<size_t>(y) * static_cast<size_t>(stride),
                                width, gray.data() + static_cast<size_t>(y) * static_cast<size_t>(width));
                if (makePreview && b.bytesused >= static_cast<uint32_t>(stride * height * 3 / 2)) {
                    const uint8_t *uv = data + static_cast<size_t>(stride) * static_cast<size_t>(height);
                    preview = yuv420ToPreview(data, uv, nullptr, width, height, stride, stride, true);
                }
            } else if (pixFmt == V4L2_PIX_FMT_YUV420 || pixFmt == V4L2_PIX_FMT_YVU420) {
                gray.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
                for (int y = 0; y < height; ++y)
                    std::copy_n(data + static_cast<size_t>(y) * static_cast<size_t>(stride),
                                width, gray.data() + static_cast<size_t>(y) * static_cast<size_t>(width));
                if (makePreview) {
                    const int uvStride = stride / 2;
                    const size_t yBytes = static_cast<size_t>(stride) * static_cast<size_t>(height);
                    const size_t uvBytes = static_cast<size_t>(uvStride) * static_cast<size_t>(height / 2);
                    if (b.bytesused >= yBytes + 2 * uvBytes) {
                        const uint8_t *p1 = data + yBytes;
                        const uint8_t *p2 = p1 + uvBytes;
                        const bool isYv12 = (pixFmt == V4L2_PIX_FMT_YVU420);
                        preview = yuv420ToPreview(data, isYv12 ? p2 : p1, isYv12 ? p1 : p2,
                                                  width, height, stride, uvStride, false);
                    }
                }
            } else if (pixFmt == V4L2_PIX_FMT_YUYV) {
                yuyvToGrayAndPreview(data, width, height, stride, gray, preview, makePreview);
            } else if (pixFmt == V4L2_PIX_FMT_MJPEG) {
                QImage decodedImg = QImage::fromData(data, static_cast<int>(b.bytesused), "JPG");
                if (!decodedImg.isNull()) {
                    fw = decodedImg.width();
                    fh = decodedImg.height();
                    const QImage gImg = decodedImg.convertToFormat(QImage::Format_Grayscale8);
                    gray.resize(static_cast<size_t>(fw) * static_cast<size_t>(fh));
                    for (int y = 0; y < fh; ++y)
                        std::copy_n(gImg.constScanLine(y), fw,
                                    gray.data() + static_cast<size_t>(y) * static_cast<size_t>(fw));
                    if (makePreview) {
                        preview = (fw > 960) ? decodedImg.scaledToWidth(960, Qt::FastTransformation)
                                             : decodedImg;
                    }
                }
            }

            if (!gray.empty())
                submitFrame(std::move(gray), fw, fh, preview);
        }

        xioctl(fd, VIDIOC_QBUF, &b);
    }

    xioctl(fd, VIDIOC_STREAMOFF, &bufType);
    for (const auto &m : bufs)
        ::munmap(m.addr, m.len);
    return true;
}
