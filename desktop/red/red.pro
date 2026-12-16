QT += widgets svg concurrent
CONFIG += c++17 link_pkgconfig
PKGCONFIG += libgsf-1
TARGET = rusty-office-red
INCLUDEPATH += ../../include
exists(/usr/include/libzip/zip.h): INCLUDEPATH += /usr/include/libzip
QMAKE_CXXFLAGS += -isystem /usr/include/poppler/qt5
LIBS += -lpoppler-qt5 -lzip -lfreexl -ldjvulibre
SOURCES += conversion.cpp formats.cpp quickdata.cpp powerpoint.cpp quickview.cpp djvu.cpp reader.cpp textlayer.cpp selection.cpp ocr.cpp display.cpp window.cpp
HEADERS += conversion.h formats.h quickdata.h quickview.h reader.h textlayer.h window.h
RESOURCES += red.qrc
red_test {
    QT += testlib
    SOURCES += test.cpp
} else {
    SOURCES += main.cpp
}
