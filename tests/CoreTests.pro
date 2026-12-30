QT += core network testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = CoreTests

INCLUDEPATH += ../src

SOURCES += CoreTests.cpp \
           ../src/OneJavDownloader.cpp \
           ../src/VideoUrlParser.cpp \
           ../src/CommentAnalyzer.cpp \
           ../src/AppSettings.cpp
HEADERS += ../src/VideoUrlParser.h \
           ../src/OneJavDownloader.h \
           ../src/CommentAnalyzer.h \
           ../src/Models.h \
           ../src/AppSettings.h

win32 {
    SOURCES += ../src/ChromeDnsClient.cpp
    HEADERS += ../src/ChromeDnsClient.h
    LIBS += -lcrypt32 -lole32 -lshell32 -luuid
}
