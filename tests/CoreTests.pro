QT += core network testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = CoreTests

INCLUDEPATH += ../src

SOURCES += CoreTests.cpp \
           ../src/OneJavDownloader.cpp \
           ../src/TorrentReport.cpp \
           ../src/ChromeWindow.cpp \
           ../src/RunLog.cpp \
           ../src/VideoUrlParser.cpp \
           ../src/CommentAnalyzer.cpp \
           ../src/AppSettings.cpp
HEADERS += ../src/VideoUrlParser.h \
           ../src/OneJavDownloader.h \
           ../src/TorrentReport.h \
           ../src/PageLoader.h \
           ../src/ChromeWindow.h \
           ../src/RunLog.h \
           ../src/CommentAnalyzer.h \
           ../src/Models.h \
           ../src/AppSettings.h

win32: LIBS += -lcrypt32
