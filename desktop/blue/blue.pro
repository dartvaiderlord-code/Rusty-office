include(../common/office.pri)
TARGET = rusty-office-blue
SOURCES += main.cpp document.cpp snapshot.cpp links.cpp comments.cpp
RESOURCES += blue.qrc
HEADERS += equation.h wordstyles.h document.h review.h ruler.h verticalruler.h stories.h
SOURCES += equation.cpp
HEADERS += editing.h pictures.h picturehandles.h tables.h tableproperties.h tableresize.h tableimport.h
SOURCES += pictures.cpp picturehandles.cpp tables.cpp tableproperties.cpp tableoptions.cpp tableresize.cpp tableimport.cpp

HEADERS += text_tools.h paragraphlayout.h layout_test.h
