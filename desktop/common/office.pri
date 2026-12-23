QT += widgets svg
CONFIG += c++17
CONFIG -= app_bundle
INCLUDEPATH += $$PWD $$PWD/../../include
SOURCES += $$PWD/engine.cpp $$PWD/office.cpp $$PWD/printing.cpp $$PWD/history.cpp
HEADERS += $$PWD/color_menu.h $$PWD/engine.h $$PWD/office.h $$PWD/printing.h
RESOURCES += $$PWD/icons.qrc
isEmpty(CORE_DIR): CORE_DIR = $$PWD/../../target/release
LIBS += -L$$CORE_DIR -lrusty_office -lzip
exists(/usr/include/libzip/zip.h): INCLUDEPATH += /usr/include/libzip
office_test {
    QT += testlib
    DEFINES += OFFICE_TEST
}

SOURCES += $$PWD/shortcut_guide.cpp $$PWD/page_dialog.cpp
