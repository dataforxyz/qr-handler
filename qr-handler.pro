QT += quick quickcontrols2
CONFIG += c++17 link_pkgconfig
PKGCONFIG += libnm
TARGET = qr-handler
SOURCES += src/main.cpp src/backend.cpp src/theme.cpp src/translator.cpp src/wifijoin.cpp
HEADERS += src/backend.h src/theme.h src/translator.h src/wifijoin.h
RESOURCES += src/resources.qrc
