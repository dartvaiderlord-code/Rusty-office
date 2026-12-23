include(../common/office.pri)
TARGET = rusty-office-green
SOURCES += main.cpp
RESOURCES += green.qrc
SOURCES += sheet.cpp grid.cpp format.cpp
HEADERS += grid.h format.h
HEADERS += navigation.h formula_input.h
SOURCES += conditional.cpp
HEADERS += conditional.h
HEADERS += filter_dialog.h
SOURCES += validation.cpp
HEADERS += validation.h
HEADERS += sort_dialog.h
HEADERS += charts.h
SOURCES += charts.cpp chart_view.cpp
HEADERS += sheet_actions.h quick_edit.h pivot_dialog.h chart_edit.h
