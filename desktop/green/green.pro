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
SOURCES += formula_catalog.cpp formula_assist.cpp function_dialog.cpp
HEADERS += formula_catalog.h formula_assist.h function_dialog.h table_format.h
SOURCES += pictures.cpp
HEADERS += pictures.h
SOURCES += borders.cpp border_dialog.cpp
HEADERS += borders.h border_dialog.h border_tools.h

HEADERS += data_tools.h

SOURCES += excel_tables.cpp
HEADERS += excel_tables.h excel_table_dialog.h
