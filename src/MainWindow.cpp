#include "MainWindow.h"

#include "AppSettings.h"

#include "VideoUrlParser.h"

#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QGroupBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QStringList>
#include <QAbstractItemView>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextCursor>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>

namespace
{
QString candidateLabel(const NumberCandidate &candidate)
{
    return QStringLiteral("%1 | %2%3 | %4")
        .arg(candidate.code,
             candidate.isChannelOwner ? QStringLiteral("영상 업로더") : QStringLiteral("일반 댓글"),
             candidate.isStandalone ? QStringLiteral(" · 단독 행") : QString(),
             candidate.author);
}

QString escapeCsv(QString value)
{
    // Neutralize spreadsheet formula injection in downloaded CSV files.
    if (!value.isEmpty() && QStringLiteral("=+-@\t\r").contains(value.at(0)))
        value.prepend('\'');
    value.replace('"', "\"\"");
    return QStringLiteral("\"") + value + QStringLiteral("\"");
}

QString sampleUrls()
{
    return QStringList{
        "https://www.youtube.com/watch?v=xXRHJXM92iQ",
        "https://www.youtube.com/watch?v=HPglbz8Yrc8",
        "https://www.youtube.com/watch?v=0SAbY7mhrEk",
        "https://www.youtube.com/watch?v=69LxKF9k8EU",
        "https://www.youtube.com/watch?v=OPzP5zcmNR4",
        "https://www.youtube.com/watch?v=7XlCdh_HPvk",
        "https://www.youtube.com/watch?v=Z63ET0CJxnw",
        "https://www.youtube.com/watch?v=uxWn14Z2PC4"
    }.join('\n');
}
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_api(this)
    , m_torrents(m_oneJavNetwork, this)
{
    buildUi();
    buildManualDialog();
    m_torrents.setLogDirectory(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                               + QStringLiteral("/logs"));
    connect(&m_torrents, &OneJavDownloader::manualStep, this, &MainWindow::showManualStep);
    connect(&m_torrents, &OneJavDownloader::manualNotice, this, &MainWindow::showManualNotice);
    connect(&m_api, &YouTubeApiClient::progress, this, [this](const QString &description)
    {
        m_progressText->setText(description);
    });
    connect(&m_api, &YouTubeApiClient::videoFinished, this, &MainWindow::onVideoFinished);
    connect(&m_api, &YouTubeApiClient::apiKeyTestFinished, this,
            [this](bool success, const QString &message)
    {
        m_apiKeyEdit->setReadOnly(false);
        m_testKeyButton->setEnabled(true);
        m_startButton->setEnabled(true);
        updateTorrentButton();
        const QString summary = (success ? QStringLiteral("API 키 테스트 성공: ")
                                         : QStringLiteral("API 키 테스트 실패: ")) + message;
        m_progressText->setText(summary);
        if (success)
            QMessageBox::information(this, QStringLiteral("API 키 테스트 성공"), summary);
        else
            QMessageBox::warning(this, QStringLiteral("API 키 테스트 실패"), summary);
    });
    connect(&m_api, &YouTubeApiClient::cancelled, this, [this]()
    {
        m_startButton->setEnabled(true);
        updateTorrentButton();
        m_progressText->setText(QStringLiteral("조회가 중단되었습니다."));
    });
    connect(&m_torrents, &OneJavDownloader::progress, this,
            [this](int done, int total, const QString &description)
    {
        m_progressBar->setRange(0, total);
        m_progressBar->setValue(done);
        m_progressText->setText(description);
    });
    connect(&m_torrents, &OneJavDownloader::finished, this,
            [this](int saved, int skipped, int failed, bool cancelled, const QStringList &)
    {
        setRunning(false);
        m_manualDialog->hide();
        QString summary = QStringLiteral("OneJAV %1: 저장 %2건 / 건너뜀 %3건 / 실패 %4건")
            .arg(cancelled ? QStringLiteral("중단") : QStringLiteral("완료"))
            .arg(saved).arg(skipped).arg(failed);
        const auto numbers = m_torrents.numberResults();
        const auto notRun = std::count_if(numbers.cbegin(), numbers.cend(), [](const NumberResult &number)
        {
            return number.status == NumberResult::Status::NotRun;
        });
        if (notRun > 0)
            summary += QStringLiteral(" / 미처리 %1건").arg(notRun);
        m_progressText->setText(summary);
        showTorrentReport(summary);
    });
    loadSettings();
}

void MainWindow::loadSettings()
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QCoreApplication::organizationName(),
                       QCoreApplication::applicationName());
    const bool hasSavedUrls = settings.contains(QStringLiteral("input/youtubeUrls"));
    QString warning;
    const AppSettingsData data = AppSettings::load(settings, &warning);
    m_apiKeyEdit->setToolTip(QStringLiteral("설정 파일: %1\nWindows에서는 API 키를 DPAPI로 암호화해 저장합니다.")
                                 .arg(settings.fileName()));
    m_urlEdit->setPlainText(hasSavedUrls ? data.youtubeUrls : sampleUrls());
    m_apiKeyEdit->setText(data.apiKey);
    m_pagesSpin->setValue(data.commentPages);
    if (!warning.isEmpty())
        statusBar()->showMessage(warning, 15000);
}

void MainWindow::saveSettings()
{
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QCoreApplication::organizationName(),
                       QCoreApplication::applicationName());
    AppSettingsData data;
    data.youtubeUrls = m_urlEdit->toPlainText();
    data.apiKey = m_apiKeyEdit->text();
    data.commentPages = m_pagesSpin->value();
    QString error;
    if (!AppSettings::save(settings, data, &error))
        QMessageBox::warning(this, QStringLiteral("설정 저장 안내"), error);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_torrents.busy())
    {
        // No completion report while the window is closing.
        const QSignalBlocker blocker(&m_torrents);
        m_torrents.cancel();
        m_manualDialog->hide();
    }
    saveSettings();
    QMainWindow::closeEvent(event);
}

void MainWindow::buildUi()
{
    setWindowTitle(QStringLiteral("YouTube 품번 후보 추출기"));
    resize(1150, 780);
    setMinimumSize(850, 600);

    auto *central = new QWidget(this);
    setCentralWidget(central);
    auto *layout = new QVBoxLayout(central);
    layout->setSpacing(10);

    auto *inputGroup = new QGroupBox(QStringLiteral("1. YouTube URL (한 줄에 하나씩)"));
    auto *inputLayout = new QVBoxLayout(inputGroup);
    m_urlEdit = new QPlainTextEdit();
    m_urlEdit->setPlaceholderText(QStringLiteral("https://www.youtube.com/watch?v=..."));
    m_urlEdit->setMinimumHeight(110);
    m_urlEdit->setMaximumHeight(155);
    inputLayout->addWidget(m_urlEdit);
    layout->addWidget(inputGroup);

    auto *config = new QHBoxLayout();
    config->addWidget(new QLabel(QStringLiteral("YouTube API Key:")));
    m_apiKeyEdit = new QLineEdit();
    m_apiKeyEdit->setEchoMode(QLineEdit::Password);
    m_apiKeyEdit->setPlaceholderText(QStringLiteral("Google Cloud API 키 (Windows에서 암호화하여 저장)"));
    config->addWidget(m_apiKeyEdit, 1);
    m_testKeyButton = new QPushButton(QStringLiteral("API 키 테스트"));
    m_testKeyButton->setToolTip(QStringLiteral("품번 조회와 동일한 방식으로 videos.list API 호출"));
    config->addWidget(m_testKeyButton);
    config->addWidget(new QLabel(QStringLiteral("댓글 페이지/영상:")));
    m_pagesSpin = new QSpinBox();
    m_pagesSpin->setRange(1, 20);
    m_pagesSpin->setValue(3);
    m_pagesSpin->setToolTip(QStringLiteral("1페이지=최대 100개 댓글. 최대 20페이지까지 조회합니다."));
    config->addWidget(m_pagesSpin);
    layout->addLayout(config);
    m_keyDiagnostics = new QLabel();
    m_keyDiagnostics->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_keyDiagnostics->setToolTip(QStringLiteral(
        "SHA-256 지문은 비교용 앞 12자리만 표시합니다. Windows에서는 API 키를 DPAPI로 암호화하여 저장합니다."));
    layout->addWidget(m_keyDiagnostics);
    connect(m_apiKeyEdit, &QLineEdit::textChanged, this, &MainWindow::updateKeyDiagnostics);
    updateKeyDiagnostics();

    auto *actionLayout = new QHBoxLayout();
    m_startButton = new QPushButton(QStringLiteral("품번 후보 조회"));
    m_startButton->setDefault(true);
    m_cancelButton = new QPushButton(QStringLiteral("중단"));
    m_cancelButton->setEnabled(false);
    auto *videoButton = new QPushButton(QStringLiteral("선택 영상 열기"));
    auto *commentButton = new QPushButton(QStringLiteral("후보 댓글 열기"));
    m_torrentButton = new QPushButton(QStringLiteral("OneJAV .torrent 일괄 저장"));
    m_torrentButton->setToolTip(QStringLiteral("모든 영상의 품번 후보를 중복 없이 OneJAV에서 검색합니다."));
    m_torrentButton->setEnabled(false);
    auto *copyButton = new QPushButton(QStringLiteral("결과 복사"));
    auto *csvButton = new QPushButton(QStringLiteral("CSV 저장"));

    actionLayout->addWidget(m_startButton);
    actionLayout->addWidget(m_cancelButton);
    actionLayout->addStretch();
    actionLayout->addWidget(videoButton);
    actionLayout->addWidget(commentButton);
    actionLayout->addWidget(m_torrentButton);
    actionLayout->addWidget(copyButton);
    actionLayout->addWidget(csvButton);
    layout->addLayout(actionLayout);

    m_progressText = new QLabel(QStringLiteral("대기 중: API 키를 입력한 다음 조회 버튼을 누르세요."));
    m_progressBar = new QProgressBar();
    m_progressBar->setRange(0, 1);
    m_progressBar->setValue(0);
    m_reportButton = new QPushButton(QStringLiteral("OneJAV 결과"));
    m_reportButton->setToolTip(QStringLiteral("마지막 일괄 저장의 받음·일부만 받음·실패 URL 목록"));
    m_reportButton->setEnabled(false);
    auto *progressRow = new QHBoxLayout();
    progressRow->addWidget(m_progressText, 1);
    progressRow->addWidget(m_reportButton);
    layout->addLayout(progressRow);
    layout->addWidget(m_progressBar);

    auto *splitter = new QSplitter(Qt::Vertical);
    m_table = new QTableWidget();
    m_table->setColumnCount(7);
    m_table->setHorizontalHeaderLabels({
        QStringLiteral("#"), QStringLiteral("영상 제목"), QStringLiteral("Video ID"),
        QStringLiteral("대표 품번 후보"), QStringLiteral("댓글 작성자"),
        QStringLiteral("상태"), QStringLiteral("조회 댓글")
    });
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setAlternatingRowColors(true);
    m_table->setSortingEnabled(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    splitter->addWidget(m_table);

    m_detailEdit = new QPlainTextEdit();
    m_detailEdit->setReadOnly(true);
    m_detailEdit->setPlaceholderText(QStringLiteral("결과 행을 선택하면 모든 후보와 원문 댓글이 표시됩니다."));
    splitter->addWidget(m_detailEdit);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter, 1);

    auto *footnote = new QLabel(QStringLiteral(
        "주의: 공식 YouTube API는 '고정 댓글' 여부를 제공하지 않습니다. "
        "표에는 대표 후보만 표시되지만 OneJAV 일괄 저장에는 각 영상의 모든 후보가 포함됩니다."));
    footnote->setWordWrap(true);
    layout->addWidget(footnote);

    connect(m_testKeyButton, &QPushButton::clicked, this, &MainWindow::testApiKey);
    connect(m_startButton, &QPushButton::clicked, this, &MainWindow::startExtraction);
    connect(m_cancelButton, &QPushButton::clicked, this, &MainWindow::cancelOperation);
    connect(videoButton, &QPushButton::clicked, this, &MainWindow::openSelectedVideo);
    connect(commentButton, &QPushButton::clicked, this, &MainWindow::openSelectedComment);
    connect(m_torrentButton, &QPushButton::clicked, this, &MainWindow::downloadTorrents);
    connect(m_reportButton, &QPushButton::clicked, this, &MainWindow::openReport);
    connect(copyButton, &QPushButton::clicked, this, &MainWindow::copyResults);
    connect(csvButton, &QPushButton::clicked, this, &MainWindow::exportCsv);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &MainWindow::showSelectedDetails);
    statusBar()->showMessage(QStringLiteral("공식 YouTube Data API v3 | 종료 시 URL·설정 저장 (Windows API 키는 DPAPI 암호화)"));
}

void MainWindow::buildManualDialog()
{
    // Stays above Chrome, where the user spends a semi-automatic batch.
    m_manualDialog = new QDialog(this, Qt::Tool | Qt::WindowStaysOnTopHint);
    m_manualDialog->setWindowTitle(QStringLiteral("OneJAV 반자동 저장"));
    auto *layout = new QVBoxLayout(m_manualDialog);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    m_manualText = new QLabel();
    m_manualText->setWordWrap(true);
    m_manualText->setFixedWidth(420);
    m_manualNotice = new QLabel();
    m_manualNotice->setWordWrap(true);
    m_manualNotice->setFixedWidth(420);
    m_manualNotice->setTextFormat(Qt::PlainText); // Holds file names.
    layout->addWidget(m_manualText);
    layout->addWidget(m_manualNotice);

    auto *buttons = new QHBoxLayout();
    m_acceptButton = new QPushButton(QStringLiteral("이 파일로 저장"));
    auto *reopenButton = new QPushButton(QStringLiteral("다시 열기"));
    auto *skipButton = new QPushButton(QStringLiteral("건너뛰기"));
    auto *stopButton = new QPushButton(QStringLiteral("중단"));
    buttons->addStretch();
    for (QPushButton *button : {m_acceptButton, reopenButton, skipButton, stopButton})
    {
        button->setAutoDefault(false);
        buttons->addWidget(button);
    }
    layout->addLayout(buttons);

    connect(m_acceptButton, &QPushButton::clicked, this, [this]() { m_torrents.acceptFile(); });
    connect(reopenButton, &QPushButton::clicked, this, [this]() { m_torrents.reopen(); });
    connect(skipButton, &QPushButton::clicked, this, [this]() { m_torrents.skip(); });
    connect(stopButton, &QPushButton::clicked, this, [this]() { m_torrents.cancel(); });
    // Closing this window stops the batch, as its stop button does.
    connect(m_manualDialog, &QDialog::rejected, this, [this]() { m_torrents.cancel(); });
}

void MainWindow::showManualStep(const QString &number, int index, int total)
{
    m_manualText->setText(QStringLiteral(
        "<b>품번 %1</b> (%2/%3)<br>Chrome의 검색 결과에서 <b>Download</b>를 누르세요. "
        "받은 파일은 자동으로 저장하고 다음 품번을 엽니다.<br>"
        "결과가 없으면 <b>건너뛰기</b>를, Chrome이 파일을 보류하면 <b>유지</b>를 누르세요.")
        .arg(number).arg(index).arg(total));
    showManualNotice({}, false);
    if (m_manualDialog->isVisible())
        return;
    m_manualDialog->adjustSize();
    const QRect area = screen()->availableGeometry();
    m_manualDialog->move(area.right() - m_manualDialog->width() - 16,
                         area.bottom() - m_manualDialog->height() - 48);
    m_manualDialog->show();
}

void MainWindow::showManualNotice(const QString &message, bool canAccept)
{
    m_manualNotice->setText(message);
    m_manualNotice->setVisible(!message.isEmpty());
    m_acceptButton->setVisible(canAccept);
    if (!message.isEmpty())
        QApplication::alert(this);
}

void MainWindow::showTorrentReport(const QString &summary)
{
    const TorrentReport::Report report = TorrentReport::build(m_results, m_torrents.numberResults());
    clearReport();
    m_reportDialog = new QDialog(this);
    m_reportDialog->setWindowTitle(QStringLiteral("OneJAV 다운로드 결과"));
    auto *layout = new QVBoxLayout(m_reportDialog);

    QStringList header{QStringLiteral("%1 (품번 기준)").arg(summary), QStringLiteral("URL 기준: 받음 %1개 / 일부만 받음 %2개 / 실패 %3개")
        .arg(report.received.size()).arg(report.partial.size()).arg(report.failed.size())};
    if (!m_torrents.stopReason().isEmpty())
        header << QStringLiteral("중단 사유: %1").arg(m_torrents.stopReason());
    auto *headerLabel = new QLabel(header.join('\n'));
    headerLabel->setTextFormat(Qt::PlainText); // Holds a message of the site.
    headerLabel->setWordWrap(true);
    headerLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(headerLabel);

    auto *tabs = new QTabWidget();
    addReportTab(tabs, QStringLiteral("받음"), report.received, true);
    addReportTab(tabs, QStringLiteral("일부만 받음"), report.partial, false);
    addReportTab(tabs, QStringLiteral("실패"), report.failed, false);
    tabs->setCurrentIndex(!report.received.isEmpty() ? 0 : !report.partial.isEmpty() ? 1 : 2);
    layout->addWidget(tabs, 1);

    auto *buttons = new QDialogButtonBox();
    const QString logPath = m_torrents.logPath();
    if (!logPath.isEmpty())
    {
        auto *openLog = buttons->addButton(QStringLiteral("로그 열기"), QDialogButtonBox::ActionRole);
        openLog->setAutoDefault(false);
        connect(openLog, &QPushButton::clicked, m_reportDialog, [logPath]()
        {
            QDesktopServices::openUrl(QUrl::fromLocalFile(logPath));
        });
    }
    buttons->addButton(QStringLiteral("닫기"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::rejected, m_reportDialog, &QDialog::reject);
    layout->addWidget(buttons);

    const QRect area = screen()->availableGeometry();
    m_reportDialog->resize(qMin(1100, area.width() - 40), qMin(700, area.height() - 80));
    m_reportButton->setEnabled(true);
    openReport();
}

// One list of the result window. removeAll: the button takes every URL, not the selected ones.
void MainWindow::addReportTab(QTabWidget *tabs, const QString &name,
                              const QVector<TorrentReport::Entry> &entries, bool removeAll)
{
    auto *page = new QWidget();
    auto *layout = new QVBoxLayout(page);
    auto *table = new QTableWidget(int(entries.size()), 3);
    table->setHorizontalHeaderLabels(
        {QStringLiteral("영상 제목"), QStringLiteral("URL"), QStringLiteral("품번별 결과")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setWordWrap(true);
    table->verticalHeader()->setVisible(false);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->setColumnWidth(1, table->fontMetrics().horizontalAdvance(
        QStringLiteral("https://www.youtube.com/watch?v=xXRHJXM92iQ")) + 16);
    for (int row = 0; row < entries.size(); ++row)
    {
        const TorrentReport::Entry &entry = entries.at(row);
        const QStringList texts{entry.title, entry.url, entry.notes.join('\n')};
        for (int column = 0; column < texts.size(); ++column)
        {
            auto *item = new QTableWidgetItem(texts.at(column));
            item->setToolTip(texts.at(column));
            table->setItem(row, column, item);
        }
        table->item(row, 0)->setData(Qt::UserRole, entry.key);
    }
    layout->addWidget(table, 1);

    auto *bottom = new QHBoxLayout();
    bottom->addWidget(new QLabel(removeAll
        ? QStringLiteral("지운 URL은 입력란에서 Ctrl+Z로 되돌릴 수 있습니다.")
        : QStringLiteral("행을 선택(Ctrl·Shift로 여러 개)한 뒤 지웁니다. 입력란에서 Ctrl+Z로 되돌립니다.")));
    bottom->addStretch();
    auto *button = new QPushButton();
    button->setAutoDefault(false); // Enter must not remove URLs by accident.
    bottom->addWidget(button);
    layout->addLayout(bottom);

    // The rows that the button acts on.
    const auto wanted = [table, removeAll](int row)
    {
        return removeAll || table->selectionModel()->isRowSelected(row, QModelIndex());
    };
    // Rows whose URL left the box are dimmed; Ctrl+Z in the box brings them back.
    const auto refresh = [this, table, button, removeAll, wanted]()
    {
        QSet<QString> present;
        const QStringList lines = m_urlEdit->toPlainText().split('\n');
        for (const QString &line : lines)
            present.insert(TorrentReport::lineKey(line));
        const QBrush dimmed = table->palette().brush(QPalette::Disabled, QPalette::Text);
        int count = 0;
        for (int row = 0; row < table->rowCount(); ++row)
        {
            const bool here = present.contains(table->item(row, 0)->data(Qt::UserRole).toString());
            for (int column = 0; column < table->columnCount(); ++column)
                table->item(row, column)->setData(Qt::ForegroundRole, here ? QVariant() : QVariant(dimmed));
            if (here && wanted(row))
                ++count;
        }
        button->setText((removeAll ? QStringLiteral("받은 URL 모두 지우기 (%1)")
                                   : QStringLiteral("선택한 URL 지우기 (%1)")).arg(count));
        button->setEnabled(count > 0);
    };
    connect(m_urlEdit, &QPlainTextEdit::textChanged, table, refresh);
    connect(table, &QTableWidget::itemSelectionChanged, table, refresh);
    connect(button, &QPushButton::clicked, table, [this, table, wanted]()
    {
        QSet<QString> keys;
        for (int row = 0; row < table->rowCount(); ++row)
        {
            if (wanted(row))
                keys.insert(table->item(row, 0)->data(Qt::UserRole).toString());
        }
        removeUrls(keys);
        table->clearSelection(); // the removed rows are only dimmed now
    });
    refresh();
    table->setObjectName(QStringLiteral("reportTable%1").arg(tabs->count()));
    button->setObjectName(QStringLiteral("reportRemove%1").arg(tabs->count()));
    tabs->addTab(page, QStringLiteral("%1 (%2)").arg(name).arg(entries.size()));
}

void MainWindow::openReport()
{
    if (!m_reportDialog)
        return;
    // Not modal: the URL box stays usable next to the lists.
    m_reportDialog->show();
    m_reportDialog->raise();
    m_reportDialog->activateWindow();
}

void MainWindow::clearReport()
{
    delete m_reportDialog;
    m_reportDialog = nullptr;
    m_reportButton->setEnabled(false);
}

void MainWindow::removeUrls(const QSet<QString> &keys)
{
    const QString before = m_urlEdit->toPlainText();
    const QString after = TorrentReport::withoutLines(before, keys);
    if (after == before)
        return;
    // One edit, so that one Ctrl+Z in the box brings every removed line back.
    QTextCursor cursor(m_urlEdit->document());
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.insertText(after);
    cursor.endEditBlock();
    statusBar()->showMessage(QStringLiteral("URL을 지웠습니다. 입력란에서 Ctrl+Z로 되돌릴 수 있습니다."), 8000);
}

void MainWindow::updateKeyDiagnostics()
{
    const QString value = m_apiKeyEdit->text().trimmed();
    if (value.isEmpty())
    {
        m_keyDiagnostics->setText(QStringLiteral("키 미입력"));
        return;
    }

    const QByteArray digest = QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256)
                                  .toHex().left(12);
    const bool plausible = QRegularExpression(QStringLiteral("^AIza[A-Za-z0-9_-]{35}$"))
                               .match(value).hasMatch();
    m_keyDiagnostics->setText(
        QStringLiteral("입력 키: %1자 / SHA-256 지문(앞 12자리): %2 / 일반적인 Google 키 형식: %3")
            .arg(value.size())
            .arg(QString::fromLatin1(digest))
            .arg(plausible ? QStringLiteral("일치") : QStringLiteral("불일치 (형식 확인)")));
}

void MainWindow::testApiKey()
{
    if (m_running || m_api.busy())
        return;
    const QString key = m_apiKeyEdit->text().trimmed();
    if (key.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("API 키 필요"),
                             QStringLiteral("먼저 API 키를 입력하세요."));
        return;
    }
    m_api.setApiKey(key);
    m_apiKeyEdit->setReadOnly(true);
    m_testKeyButton->setEnabled(false);
    m_startButton->setEnabled(false);
    m_torrentButton->setEnabled(false);
    m_progressText->setText(QStringLiteral("videos.list API 키 테스트 중..."));
    m_api.testApiKey();
}

void MainWindow::setRunning(bool running)
{
    m_running = running;
    m_startButton->setEnabled(!running && !m_api.busy());
    m_cancelButton->setEnabled(running);
    m_testKeyButton->setEnabled(!running && !m_api.busy());
    updateTorrentButton();
    m_urlEdit->setReadOnly(running);
    m_apiKeyEdit->setReadOnly(running);
    m_pagesSpin->setEnabled(!running);
}

void MainWindow::startExtraction()
{
    if (m_running || m_api.busy())
    {
        QMessageBox::information(this, QStringLiteral("안내"),
                                 QStringLiteral("이전 API 요청을 정리하는 중입니다. 다시 시도해 주세요."));
        return;
    }
    const QString key = m_apiKeyEdit->text().trimmed();
    if (key.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("API Key 필요"),
                             QStringLiteral("Google Cloud의 YouTube Data API v3 키를 입력하세요.\n"
                                            "README.md에 발급 방법이 있습니다."));
        return;
    }

    const QStringList lines = m_urlEdit->toPlainText().split(QRegularExpression("[\\r\\n]+"));
    m_results.clear();
    clearReport();
    updateTorrentButton();
    m_pendingRows.clear();
    m_currentRow = -1;
    m_doneCount = 0;
    QSet<QString> seen;
    for (const QString &raw : lines)
    {
        const QString input = raw.trimmed();
        if (input.isEmpty())
            continue;
        VideoResult result;
        result.input = input;
        result.videoId = VideoUrlParser::extractId(input);
        if (result.videoId.isEmpty())
        {
            result.error = QStringLiteral("잘못된 YouTube URL 또는 Video ID");
            ++m_doneCount;
        }
        else if (seen.contains(result.videoId))
            continue;
        else
        {
            seen.insert(result.videoId);
            m_pendingRows.enqueue(m_results.size());
        }
        m_results.append(result);
    }

    if (m_results.isEmpty())
    {
        QMessageBox::information(this, QStringLiteral("입력 필요"),
                                 QStringLiteral("YouTube URL을 한 줄에 하나씩 입력하세요."));
        return;
    }

    m_table->setRowCount(m_results.size());
    for (int i = 0; i < m_results.size(); ++i)
        refreshRow(i);
    m_table->selectRow(0);
    m_api.setApiKey(key);
    setRunning(true);
    updateProgress();
    processNext();
}

void MainWindow::processNext()
{
    if (!m_running)
        return;
    if (m_pendingRows.isEmpty())
    {
        setRunning(false);
        m_startButton->setEnabled(true);
        m_progressText->setText(QStringLiteral("조회 완료. 행을 선택하면 해당 영상의 모든 품번 후보를 볼 수 있습니다."));
        updateProgress();
        return;
    }
    m_currentRow = m_pendingRows.dequeue();
    refreshRow(m_currentRow);
    m_api.start(m_results[m_currentRow].videoId, m_pagesSpin->value());
}

void MainWindow::onVideoFinished(const VideoResult &result)
{
    if (!m_running || m_currentRow < 0 || m_currentRow >= m_results.size())
        return;
    VideoResult completed = result;
    completed.input = m_results[m_currentRow].input;
    m_results[m_currentRow] = completed;
    refreshRow(m_currentRow);
    ++m_doneCount;
    m_currentRow = -1;
    updateProgress();
    processNext();
}

void MainWindow::cancelOperation()
{
    if (m_torrents.busy())
    {
        m_torrents.cancel();
        return;
    }
    if (!m_running)
        return;
    const int activeRow = m_currentRow;
    m_pendingRows.clear();
    m_currentRow = -1;
    for (int i = 0; i < m_results.size(); ++i)
    {
        if (!m_results[i].fetched && m_results[i].error.isEmpty())
        {
            m_results[i].cancelled = true;
            refreshRow(i);
        }
    }
    m_api.cancel();
    setRunning(false);
    m_startButton->setEnabled(!m_api.busy());
    m_progressText->setText(activeRow < 0
                                ? QStringLiteral("조회 중단")
                                : QStringLiteral("조회 중단: 현재 요청 취소 중"));
    updateProgress();
}

int MainWindow::selectedIndex() const
{
    const int row = m_table->currentRow();
    return row >= 0 && row < m_results.size() ? row : -1;
}

QString MainWindow::bestCode(const VideoResult &result) const
{
    return result.candidates.isEmpty() ? QString() : result.candidates.first().code;
}

QString MainWindow::statusOf(const VideoResult &result) const
{
    if (result.cancelled)
        return QStringLiteral("중단됨");
    if (!result.error.isEmpty())
        return QStringLiteral("오류: ") + result.error;
    if (result.fetched)
    {
        const QString count = result.candidates.isEmpty() ? QStringLiteral("후보 없음")
            : QStringLiteral("후보 %1건").arg(result.candidates.size());
        return result.pagesLimited ? count + QStringLiteral(" (일부 조회)") : count;
    }
    return QStringLiteral("조회 대기/진행");
}

void MainWindow::refreshRow(int index)
{
    const VideoResult &result = m_results.at(index);
    const NumberCandidate *candidate = result.candidates.isEmpty() ? nullptr : &result.candidates.first();
    const QString title = result.title.isEmpty() ? result.input : result.title;
    const QString author = candidate ? (candidate->isChannelOwner
                                 ? QStringLiteral("업로더: ") : QStringLiteral("댓글: "))
                                    + candidate->author : QString();
    const QStringList texts{
        QString::number(index + 1), title, result.videoId,
        bestCode(result), author, statusOf(result), QString::number(result.commentsScanned)
    };
    for (int col = 0; col < texts.size(); ++col)
    {
        QTableWidgetItem *item = m_table->item(index, col);
        if (!item)
        {
            item = new QTableWidgetItem();
            m_table->setItem(index, col, item);
        }
        item->setText(texts.at(col));
        item->setToolTip(texts.at(col));
    }
    if (selectedIndex() == index)
        showSelectedDetails();
}

void MainWindow::updateProgress()
{
    const int total = m_results.size();
    m_progressBar->setRange(0, qMax(total, 1));
    m_progressBar->setValue(m_doneCount);
}

void MainWindow::showSelectedDetails()
{
    const int row = selectedIndex();
    if (row < 0)
    {
        m_detailEdit->clear();
        return;
    }
    const VideoResult &result = m_results.at(row);
    QStringList lines;
    lines << QStringLiteral("영상: %1").arg(result.title)
          << QStringLiteral("URL: %1").arg(VideoUrlParser::videoUrl(result.videoId))
          << QStringLiteral("상태: %1").arg(statusOf(result))
          << QStringLiteral("스캔: %1개 댓글 / %2페이지%3")
                 .arg(result.commentsScanned).arg(result.pagesScanned)
                 .arg(result.pagesLimited ? QStringLiteral(" (조회 제한으로 일부만 분석)") : QString());
    if (!result.error.isEmpty())
        lines << QStringLiteral("오류: %1").arg(result.error);
    lines << QStringLiteral("\n품번 후보: %1건").arg(result.candidates.size());

    for (int i = 0; i < result.candidates.size(); ++i)
    {
        const NumberCandidate &candidate = result.candidates.at(i);
        lines << QStringLiteral("\n[%1] %2").arg(i + 1).arg(candidateLabel(candidate))
              << QStringLiteral("댓글: %1")
                     .arg(VideoUrlParser::commentUrl(result.videoId, candidate.commentId))
              << QStringLiteral("원문: %1").arg(candidate.text.left(1600));
    }
    m_detailEdit->setPlainText(lines.join('\n'));
}

void MainWindow::openSelectedVideo()
{
    const int row = selectedIndex();
    if (row >= 0 && !m_results[row].videoId.isEmpty())
        QDesktopServices::openUrl(QUrl(VideoUrlParser::videoUrl(m_results[row].videoId)));
}

void MainWindow::openSelectedComment()
{
    const int row = selectedIndex();
    if (row < 0 || m_results[row].videoId.isEmpty())
        return;
    const VideoResult &result = m_results.at(row);
    QString id;
    if (!result.candidates.isEmpty())
    {
        QStringList names;
        for (int i = 0; i < result.candidates.size(); ++i)
            names << QStringLiteral("[%1] %2").arg(i + 1).arg(candidateLabel(result.candidates[i]));
        bool ok = false;
        const QString selected = QInputDialog::getItem(this, QStringLiteral("댓글 후보"),
            QStringLiteral("열어볼 댓글 후보:"), names, 0, false, &ok);
        if (!ok)
            return;
        const int index = names.indexOf(selected);
        if (index >= 0)
            id = result.candidates[index].commentId;
    }
    QDesktopServices::openUrl(QUrl(VideoUrlParser::commentUrl(result.videoId, id)));
}

void MainWindow::updateTorrentButton()
{
    m_torrentButton->setEnabled(!m_running && !m_api.busy()
        && std::any_of(m_results.cbegin(), m_results.cend(),
                       [](const VideoResult &result) { return !result.candidates.isEmpty(); }));
}

void MainWindow::downloadTorrents()
{
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (directory.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("저장 실패"),
                             QStringLiteral("시스템 다운로드 폴더를 찾지 못했습니다."));
        return;
    }
    DownloadMethod method = DownloadMethod::Network;
    if (!askDownloadMethod(directory, method))
        return;

    PageLoader *loader = nullptr;
#ifdef ONEJAV_WEBENGINE
    if (method == DownloadMethod::Browser)
        loader = &m_browser;
#endif
    ChromeWindow *chrome = method == DownloadMethod::Chrome ? &m_chrome : nullptr;
    QString error;
    if (!m_torrents.start(m_results, directory, error, chrome, loader))
    {
        QMessageBox::warning(this, QStringLiteral("OneJAV 다운로드 실패"), error);
        return;
    }
    clearReport();
    setRunning(true);
}

bool MainWindow::askDownloadMethod(const QString &directory, DownloadMethod &method)
{
    struct Choice
    {
        DownloadMethod method;
        QString name;
        QString description;
    };
    QList<Choice> choices; // the first one is preselected
#ifdef ONEJAV_WEBENGINE
    choices << Choice{DownloadMethod::Browser, QStringLiteral("내장 브라우저 (자동 저장)"),
        QStringLiteral("앱의 브라우저 창(보안 DNS)에서 검색해, 일치하는 파일을 모두 바로 저장합니다. "
                       "사람 확인 화면이 나오면 직접 통과해 주세요. 창을 닫으면 작업을 중단합니다.")};
#endif
#ifdef Q_OS_WIN
    if (!ChromeWindow::findExecutable().isEmpty())
        choices << Choice{DownloadMethod::Chrome, QStringLiteral("Chrome 반자동 (Download는 직접 누름)"),
            QStringLiteral("임시 프로필의 Chrome(보안 DNS)으로 검색 결과를 엽니다. Download를 누르면 앱이 "
                           "파일을 확인해 저장하고 다음 품번을 엽니다. 이 Chrome 창은 작업이 끝나면 닫고 "
                           "지우므로 다른 파일은 받지 마세요.")};
#endif
    choices << Choice{DownloadMethod::Network, QStringLiteral("Qt 자동 (창 없음)"),
        QStringLiteral("앱이 직접 요청합니다. 사이트의 접속 확인 때문에 실패할 수 있습니다.")};

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("OneJAV .torrent 일괄 저장"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    const auto addText = [&](const QString &text, int indent)
    {
        auto *label = new QLabel(text);
        label->setTextFormat(Qt::PlainText); // Holds a folder name.
        label->setWordWrap(true);
        label->setIndent(indent);
        label->setFixedWidth(460);
        layout->addWidget(label);
    };
    addText(QStringLiteral("대표 후보뿐 아니라 모든 영상의 품번 후보를 검색합니다.\n"
                           "중복을 제외하고 품번의 숫자만 OneJAV에 전송합니다.\n"
                           "저장 위치: %1\n원본 파일 이름으로 저장하며, 같은 이름이 있으면 _(2), _(3)을 붙여 다시 받습니다.\n"
                           "한 품번에 파일이 여러 개면 모두 저장합니다(Chrome 반자동은 품번당 1개).")
                .arg(QDir::toNativeSeparators(directory)), 0);
    QList<QRadioButton *> buttons;
    for (const Choice &choice : std::as_const(choices))
    {
        buttons << new QRadioButton(choice.name);
        layout->addWidget(buttons.last());
        addText(choice.description, 20);
    }
    buttons.first()->setChecked(true);
    addText(QStringLiteral("다운로드 권한이 있는 자료만 이용하세요. 계속하시겠습니까?"), 0);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Yes | QDialogButtonBox::No);
    connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(box);
    // Enter must not start a batch by accident.
    box->button(QDialogButtonBox::Yes)->setAutoDefault(false);
    box->button(QDialogButtonBox::No)->setDefault(true);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    for (int i = 0; i < buttons.size(); ++i)
    {
        if (buttons.at(i)->isChecked())
            method = choices.at(i).method;
    }
    return true;
}

void MainWindow::copyResults()
{
    if (m_results.isEmpty())
        return;
    QStringList lines;
    lines << QStringLiteral("Video ID\t품번\t상태");
    for (const VideoResult &result : m_results)
        lines << QStringLiteral("%1\t%2\t%3").arg(result.videoId, bestCode(result), statusOf(result));
    QApplication::clipboard()->setText(lines.join('\n'));
    statusBar()->showMessage(QStringLiteral("영상 ID / 대표 품번 후보 / 조회 상태가 클립보드에 복사되었습니다."), 5000);
}

void MainWindow::exportCsv()
{
    if (m_results.isEmpty())
        return;
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("CSV 저장"),
        QStringLiteral("youtube_numbers.csv"), QStringLiteral("CSV (*.csv)"));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
    {
        QMessageBox::warning(this, QStringLiteral("저장 실패"), file.errorString());
        return;
    }

    QStringList lines;
    lines << QStringLiteral("번호,영상 URL,영상 제목,Video ID,품번,상태,품번 출처,댓글 수,조회 페이지,일부 조회,오류");
    for (int i = 0; i < m_results.size(); ++i)
    {
        const VideoResult &result = m_results.at(i);
        const QStringList cells{
            QString::number(i + 1), VideoUrlParser::videoUrl(result.videoId), result.title,
            result.videoId, bestCode(result), statusOf(result),
            result.candidates.isEmpty() ? QString() :
                (result.candidates.first().isChannelOwner ? QStringLiteral("업로더 댓글 후보")
                                                          : QStringLiteral("일반 댓글 후보")),
            QString::number(result.commentsScanned), QString::number(result.pagesScanned),
            result.pagesLimited ? QStringLiteral("예") : QStringLiteral("아니요"),
            result.error
        };
        QStringList escaped;
        for (const QString &cell : cells)
            escaped << escapeCsv(cell);
        lines << escaped.join(',');
    }
    const QByteArray csv = QByteArray("\xEF\xBB\xBF") + lines.join("\r\n").toUtf8() + "\r\n";
    if (file.write(csv) != csv.size() || !file.commit())
    {
        QMessageBox::warning(this, QStringLiteral("저장 실패"), file.errorString());
        return;
    }
    statusBar()->showMessage(QStringLiteral("CSV 저장 완료: %1").arg(path), 6000);
}
