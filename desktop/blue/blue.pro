include(../common/office.pri)
TARGET = rusty-office-blue
SOURCES += main.cpp document.cpp snapshot.cpp links.cpp comments.cpp
RESOURCES += blue.qrc
HEADERS += equation.h wordstyles.h document.h review.h ruler.h stories.h
SOURCES += equation.cpp
HEADERS += editing.h pictures.h picturehandles.h tables.h tableproperties.h tableresize.h
SOURCES += pictures.cpp picturehandles.cpp tables.cpp tableproperties.cpp tableoptions.cpp tableresize.cpp

HEADERS += text_tools.h
