include(../common/office.pri)
TARGET = rusty-office-green
SOURCES += main.cpp
RESOURCES += green.qrc
SOURCES += sheet.cpp grid.cpp format.cpp
HEADERS += grid.h format.h
HEADERS += navigation.h formula_input.h
