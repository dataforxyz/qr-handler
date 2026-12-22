#include "backend.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>
#include <cstring>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {
void stopProcess(QProcess *process, int signal)
{
    const auto pid = process->processId();
    if (pid > 0 && ::kill(-pid, signal) == 0)
        return;
    if (signal == SIGTERM)
        process->terminate();
    else
        process->kill();
}

QString wifiEscape(QString value)
{
    value.replace("\\", "\\\\");
    for (const QChar character : QString(";,:\""))
        value.replace(character, QString("\\") + character);
    return value;
}

QString cardEscape(QString value)
{
    return value.replace("\\", "\\\\").replace("\r\n", "\n").replace("\r", "\n")
        .replace("\n", "\\n").replace(";", "\\;").replace(",", "\\,");
}

QString helperStatus(const QString &message)
{
    const QString summary = message.section('\n', 0, 0);
    const QString cameraPrefix = "Camera device is unavailable: ";
    const QString screenPrefix = "Screen scanning needs ";
    if (summary.startsWith(cameraPrefix))
        return QCoreApplication::translate("Backend", "Camera device is unavailable: %1")
            .arg(summary.mid(cameraPrefix.size()));
    if (summary.startsWith(screenPrefix))
        return QCoreApplication::translate("Backend", "Screen scanning needs %1.")
            .arg(summary.mid(screenPrefix.size()).chopped(1));
    return summary.isEmpty() ? QString()
                             : QCoreApplication::translate("Backend", summary.toUtf8().constData());
}

QString encoded(const QString &value)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(value));
}

QByteArray scanXml(QByteArray xml)
{
    // An XML parser normalizes literal carriage returns, including inside CDATA.
    // ZBar uses CDATA for text scans, so represent those bytes as character references.
    qsizetype cursor = 0;
    while ((cursor = xml.indexOf("<![CDATA[", cursor)) >= 0) {
        const qsizetype start = cursor + 9;
        const qsizetype end = xml.indexOf("]]>", start);
        if (end < 0)
            break;
        QByteArray data = xml.mid(start, end - start);
        data.replace("\r", "]]>&#13;<![CDATA[");
        xml.replace(start, end - start, data);
        cursor = start + data.size() + 3;
    }
    return xml;
}
}

Backend::Backend(QObject *parent) : QObject(parent)
{
    const QDir bin(QCoreApplication::applicationDirPath());
    helper = bin.absoluteFilePath("../lib/qr-handler/legacy");
    if (!QFileInfo::exists(helper))
        helper = bin.absoluteFilePath("../qr-handler");
    historyPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/history.json";

}

Backend::~Backend()
{
    if (activeProcess && activeProcess->state() != QProcess::NotRunning) {
        activeProcess->disconnect(this);
        stopProcess(activeProcess, SIGTERM);
        if (activeProcess == joinProcess && !activeProcess->waitForFinished(500)) {
            // A join that is stopping waits for NetworkManager to answer before
            // it can cancel the connection. Leave it running (it ends on its own)
            // rather than kill it and let NetworkManager keep connecting.
            activeProcess->setParent(nullptr);
            return;
        }
        if (!activeProcess->waitForFinished(cameraProcess ? 2500 : 500)) {
            stopProcess(activeProcess, SIGKILL);
            activeProcess->waitForFinished(500);
        }
    }
}

QProcess *Backend::run(const QString &program, const QStringList &arguments,
                       const QByteArray &input, Completion complete)
{
    busy = true;
    emit changed();

    auto *process = new QProcess(this);
    activeProcess = process;
    process->setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
    connect(process, &QProcess::started, this, [process, input] {
        if (!input.isEmpty())
            process->write(input);
        process->closeWriteChannel();
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, complete](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            activeProcess = nullptr;
            complete(-1, {}, tr("Could not start %1. Check your installation.")
                         .arg(QFileInfo(process->program()).fileName()));
            process->deleteLater();
        }
    });
    connect(process, &QProcess::finished, this, [this, process, complete](int code, QProcess::ExitStatus status) {
        activeProcess = nullptr;
        const QString error = QString::fromUtf8(process->readAllStandardError()).trimmed();
        complete(status == QProcess::NormalExit ? code : -1, process->readAllStandardOutput(), error);
        process->deleteLater();
    });
    process->start(program, arguments);
    return process;
}

void Backend::finish(const QString &status)
{
    busy = false;
    message = status;
    emit changed();
}

void Backend::clear()
{
    if (busy)
        return;
    qrImage.clear();
    payload.clear();
    kind.clear();
    network.clear();
    password.clear();
    message.clear();
    emit changed();
}

QJsonObject Backend::readHistory() const
{
    QFile file(historyPath);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QStringList Backend::history(bool scans) const
{
    const auto values = readHistory().value(scans ? "scanned" : "created").toArray();
    QStringList items;
    for (const auto &value : values)
        items.append(value.toString());
    return items;
}

bool Backend::updateHistory(bool scans, const QString &value)
{
    if (!QDir().mkpath(QFileInfo(historyPath).absolutePath()))
        return false;
    QLockFile lock(historyPath + ".lock");
    if (!lock.tryLock(100))
        return false;

    auto history = readHistory();
    const auto key = scans ? "scanned" : "created";
    QJsonArray items;
    if (!value.isEmpty()) {
        items.append(value);
        const auto previous = history.value(key).toArray();
        for (const auto &entry : previous) {
            if (items.size() == 50)
                break;
            if (entry.toString() != value)
                items.append(entry);
        }
    }
    history.insert(key, items);

    QSaveFile file(historyPath);
    if (!file.open(QIODevice::WriteOnly) ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return false;
    const QByteArray data = QJsonDocument(history).toJson(QJsonDocument::Compact);
    return file.write(data) == data.size() && file.commit();
}

void Backend::remember(bool scans, const QString &value)
{
    if (value.startsWith("WIFI:", Qt::CaseInsensitive) ||
        value.startsWith("OTPAUTH:", Qt::CaseInsensitive) ||
        value.startsWith("OTPAUTH-MIGRATION:", Qt::CaseInsensitive))
        return;
    if (!updateHistory(scans, value))
        message = tr("Could not save history.");
    else
        emit historyChanged();
}

bool Backend::clearHistory(bool scans)
{
    const bool saved = updateHistory(scans, {});
    message = saved ? QString() : tr("Could not clear history.");
    emit historyChanged();
    emit changed();
    return saved;
}

void Backend::openHistory(bool scans, const QString &value)
{
    if (busy || value.isEmpty() || !history(scans).contains(value))
        return;
    clear();
    if (scans) {
        payload = value;
        classify();
        emit changed();
    } else {
        generate(value);
    }
}

void Backend::generate(const QString &value, bool record)
{
    message = tr("Creating QR code…");
    run("qrencode", {"-o", "-", "-s", "8", "-m", "4", "-8"}, value.toUtf8(),
        [this, value, record](int code, const QByteArray &output, const QString &error) {
            if (code != 0 || QImage::fromData(output, "PNG").isNull()) {
                finish(code == -1 && !error.isEmpty() ? error :
                    tr("Could not create a QR code. Try a shorter value."));
                return;
            }
            payload = value;
            qrImage = "data:image/png;base64," + QString::fromLatin1(output.toBase64());
            message.clear();
            if (record)
                remember(false, value);
            finish(message);
        });
}

void Backend::create(const QString &type, const QVariantMap &values)
{
    if (busy)
        return;
    clear();
    const auto field = [&values](const QString &key) { return values.value(key).toString(); };
    const QString first = type == "text" || type == "wifi" ? field("first") : field("first").trimmed();
    if (first.isEmpty()) {
        finish(tr("Fill in the first field to create a QR code."));
        return;
    }

    QString value = first;
    if (type == "wifi") {
        network = first;
        password = field("second");
        value = "WIFI:T:" + QString(password.isEmpty() ? "nopass" : "WPA") + ";S:" + wifiEscape(network);
        if (!password.isEmpty())
            value += ";P:" + wifiEscape(password);
        if (values.value("hidden").toBool())
            value += ";H:true";
        value += ";;";
    } else if (type == "url") {
        const QString inputScheme = QUrl(first, QUrl::StrictMode).scheme();
        // QUrl reads the host as a scheme for a bare address such as localhost:8080.
        static const QRegularExpression hostAndPort(R"(^[a-zA-Z0-9.-]+:[0-9]+(?:[/?#]|$))");
        const bool bareHostAndPort = inputScheme != "http" && inputScheme != "https" &&
            hostAndPort.match(first).hasMatch();
        if (inputScheme.isEmpty() || bareHostAndPort)
            value.prepend("https://");
        const QUrl destination(value, QUrl::StrictMode);
        const auto scheme = destination.scheme();
        if (!destination.isValid() || destination.host().isEmpty() ||
            (scheme != "http" && scheme != "https")) {
            finish(tr("Enter a valid website address."));
            return;
        }
        value = destination.toString(QUrl::FullyEncoded);
    } else if (type == "email") {
        QStringList query;
        if (!field("second").isEmpty())
            query << "subject=" + encoded(field("second"));
        if (!field("third").isEmpty())
            query << "body=" + encoded(field("third"));
        value = "mailto:" + first;
        if (!query.isEmpty())
            value += "?" + query.join("&");
    } else if (type == "phone") {
        value = "tel:" + first;
    } else if (type == "sms") {
        value = "sms:" + first;
        if (!field("second").isEmpty())
            value += "?body=" + encoded(field("second"));
    } else if (type == "contact") {
        value = "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:" + cardEscape(first) +
            "\r\nN:" + cardEscape(first) + ";;;;";
        const QStringList labels = {"TEL", "EMAIL", "ORG", "URL"};
        const QStringList keys = {"second", "third", "fourth", "fifth"};
        for (int index = 0; index < labels.size(); ++index) {
            const QString detail = field(keys[index]);
            if (!detail.isEmpty())
                value += "\r\n" + labels[index] + ":" + cardEscape(detail);
        }
        value += "\r\nEND:VCARD";
    }
    generate(value, true);
}

bool Backend::barIconVisible() const
{
    QFile config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                 + "/omarchy/shell.json");
    if (!config.open(QIODevice::ReadOnly))
        return false;
    const auto layout = QJsonDocument::fromJson(config.readAll()).object()
                            .value("bar").toObject().value("layout").toObject();
    for (const auto &section : layout) {
        for (const auto &widget : section.toArray()) {
            const auto entry = widget.toObject();
            if (entry.value("id") == "dataforxyz.qr-handler")
                return entry.value("showBarIcon").toBool();
        }
    }
    return false;
}

void Backend::setBarIconVisible(bool visible)
{
    if (busy) {
        emit barIconSaved(false);
        return;
    }
    run("omarchy", {"bar", "set", "dataforxyz.qr-handler", "showBarIcon",
                    visible ? "true" : "false", "--json"}, {},
        [this](int code, const QByteArray &, const QString &) {
            busy = false;
            emit changed();
            emit barIconSaved(code == 0);
        });
}

QVariantMap Backend::cameraPreferences() const
{
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                           + "/preferences.ini", QSettings::IniFormat);
    settings.beginGroup("camera");
    return {{"device", settings.value("device", "")},
            {"customPath", settings.value("customPath", "")},
            {"exposure", settings.value("exposure", "adaptive")},
            {"resolution", settings.value("resolution", "")}};
}

void Backend::saveCameraPreferences(const QVariantMap &preferences)
{
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                           + "/preferences.ini", QSettings::IniFormat);
    settings.beginGroup("camera");
    for (const auto *key : {"device", "customPath", "exposure", "resolution"})
        settings.setValue(key, preferences.value(key));
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        message = tr("Could not save settings.");
        emit changed();
    }
}

QVariantList Backend::cameraDevices() const
{
    QVariantList cameras;
    const QDir devices("/dev");
    const auto entries = devices.entryList({"video*"}, QDir::System, QDir::Name);
    for (const auto &entry : entries) {
        const QString path = devices.filePath(entry);
        const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd == -1)
            continue;
        v4l2_capability capabilities{};
        const int result = ::ioctl(fd, VIDIOC_QUERYCAP, &capabilities);
        ::close(fd);
        const auto flags = capabilities.capabilities & V4L2_CAP_DEVICE_CAPS
            ? capabilities.device_caps : capabilities.capabilities;
        if (result != 0 || !(flags & (V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_VIDEO_CAPTURE_MPLANE)))
            continue;
        const QString name = QString::fromUtf8(reinterpret_cast<const char *>(capabilities.card),
                                                strnlen(reinterpret_cast<const char *>(capabilities.card),
                                                        sizeof capabilities.card));
        cameras.append(QVariantMap{{"label", name.isEmpty() ? path : QString("%1 (%2)").arg(name, path)},
                                   {"value", path}});
    }
    return cameras;
}

void Backend::scan(bool camera, const QString &device, const QString &exposure,
                   const QString &resolution)
{
    if (busy)
        return;
    clear();
    message = camera ? tr("Point the camera at a QR code. Press Esc in the preview to cancel.")
                     : tr("Select the area containing the QR code.");
    cameraCanceled = false;
    QString cameraPath = device;
    if (camera && cameraPath.isEmpty()) {
        const auto cameras = cameraDevices();
        if (!cameras.isEmpty())
            cameraPath = cameras.first().toMap().value("value").toString();
    }
    const QStringList arguments = camera ? QStringList{"_camera", cameraPath, exposure, resolution}
                                         : QStringList{"_screen"};
    auto *process = run(helper, arguments, {},
        [this, camera](int code, const QByteArray &output, const QString &error) {
            cameraProcess = nullptr;
            QString decoded;
            QString problem = helperStatus(error);
            if (cameraCanceled) {
                if (problem.isEmpty())
                    problem = tr("Camera scan canceled.");
            } else if (code == 0 && camera) {
                QByteArray data = output;
                if (data.endsWith('\n'))
                    data.chop(1);
                if (data.isValidUtf8() && !data.contains('\0'))
                    decoded = QString::fromUtf8(data);
                else
                    problem = tr("This QR code contains binary data.");
            } else if (code == 0) {
                QXmlStreamReader xml(scanXml(output));
                int count = 0;
                while (!xml.atEnd()) {
                    if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"data") {
                        ++count;
                        const bool binary = xml.attributes().hasAttribute("format");
                        decoded = xml.readElementText();
                        if (binary) {
                            const QByteArray data = QByteArray::fromBase64(decoded.toLatin1());
                            if (data.isValidUtf8() && !data.contains('\0')) {
                                decoded = QString::fromUtf8(data);
                            } else {
                                decoded.clear();
                                problem = tr("This QR code contains binary data.");
                            }
                        }
                    }
                }
                if (count > 1) {
                    decoded.clear();
                    problem = tr("Select an area containing just one QR code.");
                } else if (xml.hasError()) {
                    decoded.clear();
                }
            }
            if (!decoded.isEmpty()) {
                payload = decoded;
                classify();
                message = problem;
                remember(true, decoded);
                finish(message);
            } else {
                if (problem.isEmpty()) {
                    problem = camera && code != 0
                        ? tr("Could not start the camera preview. Check permissions or try another device.")
                        : tr("No QR code was read.");
                }
                finish(problem);
            }
            emit captureFinished();
        });
    if (camera && busy) {
        cameraProcess = process;
        emit changed();
    }
}

void Backend::cancelCamera()
{
    if (cameraProcess && !cameraCanceled) {
        cameraCanceled = true;
        auto *process = cameraProcess;
        stopProcess(process, SIGTERM);
        QTimer::singleShot(2500, process, [process] {
            if (process->state() != QProcess::NotRunning)
                stopProcess(process, SIGKILL);
        });
    }
}

void Backend::classify()
{
    const QString upper = payload.toUpper();
    if (upper.startsWith("HTTP://") || upper.startsWith("HTTPS://"))
        kind = tr("Web link");
    else if (upper.startsWith("WIFI:"))
        kind = tr("Wi-Fi network");
    else if (upper.startsWith("MAILTO:"))
        kind = tr("Email");
    else if (upper.startsWith("TEL:"))
        kind = tr("Phone number");
    else if (upper.startsWith("SMS:") || upper.startsWith("SMSTO:"))
        kind = tr("SMS message");
    else if (upper.startsWith("BEGIN:VCARD"))
        kind = tr("Contact card");
    else if (upper.startsWith("BEGIN:VEVENT") || upper.startsWith("BEGIN:VCALENDAR"))
        kind = tr("Calendar event");
    else if (upper.startsWith("OTPAUTH:"))
        kind = tr("Two-factor authentication");
    else if (upper.startsWith("BITCOIN:") || upper.startsWith("ETHEREUM:"))
        kind = tr("Crypto payment request");
    else
        kind = tr("Plain text");
}

void Backend::retranslate()
{
    if (!kind.isEmpty()) {
        classify();
        emit changed();
    }
}

void Backend::listSavedWifi()
{
    if (busy)
        return;
    message = tr("Reading saved Wi-Fi networks…");
    run(helper, {"_saved_wifi"}, {}, [this](int code, const QByteArray &output, const QString &error) {
        if (code != 0) {
            finish(error.isEmpty() ? tr("Could not list saved Wi-Fi networks.") : helperStatus(error));
            return;
        }
        QVariantList profiles;
        const auto fields = output.split('\0');
        for (qsizetype i = 0; i + 1 < fields.size(); i += 2) {
            profiles.append(QVariantMap{{"uuid", QString::fromUtf8(fields[i])},
                                        {"label", QString::fromUtf8(fields[i + 1])}});
        }
        finish({});
        emit savedWifiListed(profiles);
    });
}

void Backend::share(const QString &uuid)
{
    if (busy)
        return;
    clear();
    message = tr("Reading the Wi-Fi profile…");
    run(helper, {"_share", uuid}, {}, [this](int code, const QByteArray &output, const QString &error) {
        const auto fields = output.split('\0');
        if (fields.size() == 4 && !fields[2].isEmpty() && code == 0) {
            network = QString::fromUtf8(fields[0]);
            password = QString::fromUtf8(fields[1]);
            generate(QString::fromUtf8(fields[2]));
        } else if (fields.size() == 3 && code == 0 && !fields[0].isEmpty()) {
            finish({});
            emit manualRequested(QString::fromUtf8(fields[0]), fields[1] == "yes");
        } else {
            finish(error.isEmpty() ? tr("Could not read the Wi-Fi profile.") : helperStatus(error));
        }
    });
}

void Backend::join()
{
    if (busy || !payload.startsWith("WIFI:", Qt::CaseInsensitive))
        return;
    message = tr("Connecting through NetworkManager…");
    // The app joins in a child process of itself, reading the QR on stdin.
    joinProcess = run(QCoreApplication::applicationFilePath(), {"_wifi-join"}, payload.toUtf8(), [this](int code, const QByteArray &, const QString &error) {
        joinProcess = nullptr;
        finish(error.isEmpty() ? (code == 0 ? tr("Connected to Wi-Fi.") :
                                              tr("Could not connect to Wi-Fi.")) : helperStatus(error));
    });
}

void Backend::copy(bool secret)
{
    const QString value = secret ? password : payload;
    if (!value.isEmpty()) {
        QGuiApplication::clipboard()->setText(value);
        message = secret ? tr("Password copied.") : tr("QR contents copied.");
        emit changed();
    }
}
