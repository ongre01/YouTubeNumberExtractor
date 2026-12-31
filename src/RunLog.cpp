#include "RunLog.h"

#include <QDateTime>
#include <QDir>

namespace
{
constexpr int keptLogs = 20;
}

bool RunLog::open(const QString &directory)
{
    m_file.close();
    m_path.clear();
    const QDir folder(directory);
    if (directory.isEmpty() || !folder.mkpath(QStringLiteral(".")))
        return false;
    const QString time = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    m_file.setFileName(folder.filePath(QStringLiteral("onejav-%1.txt").arg(time)));
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return false;
    m_path = m_file.fileName();
    m_file.write("\xEF\xBB\xBF");

    // Names start with the time, so reverse name order is newest first.
    const QStringList logs = folder.entryList({QStringLiteral("onejav-*.txt")}, QDir::Files,
                                              QDir::Name | QDir::Reversed);
    for (int i = keptLogs; i < logs.size(); ++i)
        QFile::remove(folder.filePath(logs.at(i)));
    return true;
}

void RunLog::write(const QString &line)
{
    if (!m_file.isOpen())
        return;
    QString text = line;
    // The user's folder name identifies the account, so it never reaches the file.
    const QString home = QDir::homePath();
    if (!home.isEmpty())
    {
        text.replace(QDir::toNativeSeparators(home), QStringLiteral("%USERPROFILE%"), Qt::CaseInsensitive);
        text.replace(home, QStringLiteral("%USERPROFILE%"), Qt::CaseInsensitive);
    }
    text.replace('\r', ' ').replace('\n', ' ');
    const QString time = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    m_file.write((time + ' ' + text + QStringLiteral("\r\n")).toUtf8());
    m_file.flush();
}
