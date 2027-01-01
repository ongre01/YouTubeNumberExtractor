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
    src/TorrentReport.cpp \
    src/ChromeWindow.cpp \
    src/RunLog.cpp \
    src/YouTubeApiClient.cpp \
    src/CommentAnalyzer.cpp \
    src/VideoUrlParser.cpp

HEADERS += \
    src/MainWindow.h \
    src/AppSettings.h \
    src/OneJavDownloader.h \
    src/TorrentReport.h \
    src/PageLoader.h \
    src/ChromeWindow.h \
    src/RunLog.h \
    src/YouTubeApiClient.h \
    src/CommentAnalyzer.h \
    src/VideoUrlParser.h \
    src/Models.h


win32: LIBS += -lcrypt32

# The built-in browser needs Qt 6.6 or newer with Qt WebEngine, Qt WebChannel and
# Qt Positioning. Without them, or with CONFIG+=no_webengine, the app is built without it.
!no_webengine:versionAtLeast(QT_VERSION, 6.6.0):qtHaveModule(webenginewidgets):qtHaveModule(webchannel):qtHaveModule(positioning) {
    QT += webenginewidgets
    DEFINES += ONEJAV_WEBENGINE
    SOURCES += src/WebEngineLoader.cpp
    HEADERS += src/WebEngineLoader.h
    # Declares Windows 10/11 support, so that the engine reports the right Windows version.
    win32-msvc*: QMAKE_LFLAGS += /MANIFESTINPUT:$$shell_quote($$system_path($$PWD/app.manifest))
} else {
    message("Qt WebEngine is not available: building without the built-in browser.")
}
