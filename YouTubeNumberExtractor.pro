QT += core gui widgets network
CONFIG += c++17
TEMPLATE = app
TARGET = YouTubeNumberExtractor

INCLUDEPATH += src

SOURCES += \
    main.cpp \
    src/MainWindow.cpp \
    src/AppSettings.cpp \
    src/OneJavDownloader.cpp \
    src/ChromeWindow.cpp \
    src/RunLog.cpp \
    src/YouTubeApiClient.cpp \
    src/CommentAnalyzer.cpp \
    src/VideoUrlParser.cpp

HEADERS += \
    src/MainWindow.h \
    src/AppSettings.h \
    src/OneJavDownloader.h \
    src/ChromeWindow.h \
    src/RunLog.h \
    src/YouTubeApiClient.h \
    src/CommentAnalyzer.h \
    src/VideoUrlParser.h \
    src/Models.h


win32: LIBS += -lcrypt32
