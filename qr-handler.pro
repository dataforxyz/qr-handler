QT += quick quickcontrols2
CONFIG += c++17 link_pkgconfig
PKGCONFIG += libnm zbar
DEFINES += HAVE_ZBAR
packagesExist(zxing) {
    PKGCONFIG += zxing
    DEFINES += HAVE_ZXING
}
packagesExist(libcamera) {
    PKGCONFIG += libcamera
    DEFINES += HAVE_LIBCAMERA
}
TARGET = qr-handler
SOURCES += src/main.cpp src/backend.cpp src/camerascanner.cpp src/qrdecoder.cpp src/theme.cpp src/translator.cpp src/wifijoin.cpp
HEADERS += src/backend.h src/camerascanner.h src/qrdecoder.h src/theme.h src/translator.h src/wifijoin.h
RESOURCES += src/resources.qrc
