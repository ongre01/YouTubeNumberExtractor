#pragma once

#include <QFile>
#include <QString>

// One UTF-8 text file per job. Each line is flushed, so it survives a crash.
class RunLog
{
public:
    bool open(const QString &directory);
    void write(const QString &line);
    void close() { m_file.close(); }
    QString path() const { return m_path; }

private:
    QFile m_file;
    QString m_path;
};
