#pragma once

#include "Models.h"

#include <QSet>
#include <QStringList>
#include <QVector>

// Sorts the videos of a .torrent batch by what was received, and edits the URL box.
namespace TorrentReport
{
struct Entry
{
    QString url;         // the line as it was typed
    QString key;         // what the line points at, see lineKey()
    QString title;
    QStringList notes;   // why the video has no numbers, or one line for each number
    bool retry = false;  // something failed or was not run, so another batch can help
};

struct Report
{
    QVector<Entry> received; // every number's files are in the folder
    QVector<Entry> partial;  // some files are, something is missing
    QVector<Entry> failed;   // no file at all
};

// Each video goes into one list; in each list those worth another try come first.
Report build(const QVector<VideoResult> &results, const QVector<NumberResult> &numbers);

// The video ID a line of the URL box points at, or else the line itself.
QString lineKey(const QString &line);

// The text without the lines that have one of the keys; blank lines stay.
QString withoutLines(const QString &text, const QSet<QString> &keys);
}
