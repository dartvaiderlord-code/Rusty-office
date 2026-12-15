QT += widgets svg concurrent
CONFIG += c++17
TARGET = rusty-office-red
INCLUDEPATH += ../../include
QMAKE_CXXFLAGS += -isystem /usr/include/poppler/qt5
LIBS += -lpoppler-qt5
SOURCES += conversion.cpp reader.cpp textlayer.cpp selection.cpp display.cpp window.cpp
HEADERS += conversion.h reader.h textlayer.h window.h
RESOURCES += red.qrc
red_test {
    QT += testlib
    SOURCES += test.cpp
} else {
    SOURCES += main.cpp
}
