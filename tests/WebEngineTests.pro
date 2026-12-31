# Tests of the built-in browser. They need Qt WebEngine and a desktop session.
QT += core gui widgets network testlib webenginewidgets
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = WebEngineTests

INCLUDEPATH += ../src

SOURCES += WebEngineTests.cpp \
           ../src/WebEngineLoader.cpp \
           ../src/OneJavDownloader.cpp \
           ../src/ChromeWindow.cpp \
           ../src/RunLog.cpp
HEADERS += ../src/PageLoader.h \
           ../src/WebEngineLoader.h \
           ../src/OneJavDownloader.h \
           ../src/ChromeWindow.h \
           ../src/RunLog.h \
           ../src/Models.h

win32-msvc*: QMAKE_LFLAGS += /MANIFESTINPUT:$$shell_quote($$system_path($$PWD/../app.manifest))
