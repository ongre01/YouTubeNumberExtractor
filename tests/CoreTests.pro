QT += core testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = CoreTests

INCLUDEPATH += ../src

SOURCES += CoreTests.cpp \
           ../src/VideoUrlParser.cpp \
           ../src/CommentAnalyzer.cpp \
           ../src/AppSettings.cpp
HEADERS += ../src/VideoUrlParser.h \
           ../src/CommentAnalyzer.h \
           ../src/Models.h \
           ../src/AppSettings.h

win32: LIBS += -lcrypt32
