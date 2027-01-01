#pragma once

#include "ChromeWindow.h"
#include "Models.h"
#include "OneJavDownloader.h"
#include "TorrentReport.h"
#ifdef ONEJAV_WEBENGINE
#include "WebEngineLoader.h"
#endif
#include "YouTubeApiClient.h"

#include <QMainWindow>
#include <QNetworkAccessManager>

class QCloseEvent;
class QDialog;
#include <QQueue>
#include <QVector>

class QLineEdit;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTabWidget;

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
    enum class DownloadMethod { Browser, Chrome, Network };

    bool askDownloadMethod(const QString &directory, DownloadMethod &method);
    void buildUi();
    void buildManualDialog();
    void showManualStep(const QString &number, int index, int total);
    void showManualNotice(const QString &message, bool canAccept);
    void showTorrentReport(const QString &summary); // the result window of the finished batch
    void addReportTab(QTabWidget *tabs, const QString &name,
                      const QVector<TorrentReport::Entry> &entries, bool removeAll);
    void openReport();
    void clearReport();
    void removeUrls(const QSet<QString> &keys);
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
    ChromeWindow m_chrome; // Declared before m_torrents, which uses it.
#ifdef ONEJAV_WEBENGINE
    WebEngineLoader m_browser; // also used by m_torrents
#endif
    OneJavDownloader m_torrents;
    QDialog *m_manualDialog = nullptr;
    QLabel *m_manualText = nullptr;
    QLabel *m_manualNotice = nullptr;
    QPushButton *m_acceptButton = nullptr;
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
    QPushButton *m_reportButton = nullptr;
    QDialog *m_reportDialog = nullptr;

    QVector<VideoResult> m_results;
    QQueue<int> m_pendingRows;
    int m_currentRow = -1;
    int m_doneCount = 0;
    bool m_running = false;
};
