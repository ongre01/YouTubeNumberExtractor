#pragma once

#include "Models.h"
#include "OneJavDownloader.h"
#include "YouTubeApiClient.h"

#include <QMainWindow>
#include <QNetworkAccessManager>

class QCloseEvent;
#include <QQueue>
#include <QVector>

class QLineEdit;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void startExtraction();
    void testApiKey();
    void updateKeyDiagnostics();
    void cancelOperation();
    void onVideoFinished(const VideoResult &result);
    void showSelectedDetails();
    void downloadTorrents();
    void openSelectedVideo();
    void openSelectedComment();
    void copyResults();
    void exportCsv();

private:
    void buildUi();
    void loadSettings();
    void saveSettings();
    void setRunning(bool running);
    void updateTorrentButton();
    void processNext();
    void refreshRow(int index);
    void updateProgress();
    int selectedIndex() const;
    QString statusOf(const VideoResult &result) const;
    QString bestCode(const VideoResult &result) const;

    YouTubeApiClient m_api;
    QNetworkAccessManager m_oneJavNetwork;
    OneJavDownloader m_torrents;
    QPlainTextEdit *m_urlEdit = nullptr;
    QLineEdit *m_apiKeyEdit = nullptr;
    QLabel *m_keyDiagnostics = nullptr;
    QPushButton *m_testKeyButton = nullptr;
    QSpinBox *m_pagesSpin = nullptr;
    QTableWidget *m_table = nullptr;
    QPlainTextEdit *m_detailEdit = nullptr;
    QLabel *m_progressText = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QPushButton *m_startButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_torrentButton = nullptr;

    QVector<VideoResult> m_results;
    QQueue<int> m_pendingRows;
    int m_currentRow = -1;
    int m_doneCount = 0;
    bool m_running = false;
};
