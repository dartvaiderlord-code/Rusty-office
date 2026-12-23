include(../common/office.pri)
TARGET = rusty-office-blue
SOURCES += main.cpp document.cpp snapshot.cpp links.cpp comments.cpp
RESOURCES += blue.qrc
HEADERS += equation.h wordstyles.h document.h review.h ruler.h stories.h
SOURCES += equation.cpp
HEADERS += editing.h pictures.h tables.h
SOURCES += pictures.cpp tables.cpp
