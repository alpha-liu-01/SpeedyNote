// ============================================================================
// MarkdownNote - Implementation
// ============================================================================
// Part of the SpeedyNote markdown notes integration (Phase M.1)
// ============================================================================

#include "MarkdownNote.h"

#include "../platform/BundleFile.h"

#include <QCoreApplication>  // For translate()
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

// ===== File I/O =====

namespace {

/// The title and the revision, from the lines between the two "---".
QString titleIn(const QString& frontMatter)
{
    static const QRegularExpression pattern(QStringLiteral("^title:\\s*\"(.*)\"\\s*$"),
                                            QRegularExpression::MultilineOption);
    QString title = pattern.match(frontMatter).captured(1);
    title.replace(QLatin1String("\\\""), QLatin1String("\""));
    title.replace(QLatin1String("\\\\"), QLatin1String("\\"));
    return title;
}

Revision revisionIn(const QString& frontMatter)
{
    static const QRegularExpression pattern(QStringLiteral("^revision:\\s*(\\{.*\\})\\s*$"),
                                            QRegularExpression::MultilineOption);
    return Revision::read(QJsonDocument::fromJson(pattern.match(frontMatter).captured(1).toUtf8()).object());
}

} // namespace

QByteArray MarkdownNote::toData() const
{
    // Escape quotes in title for valid YAML
    QString escapedTitle = title;
    escapedTitle.replace(QLatin1String("\\"), QLatin1String("\\\\"));
    escapedTitle.replace(QLatin1String("\""), QLatin1String("\\\""));
    escapedTitle.replace(QLatin1Char('\n'), QLatin1Char(' '));

    QString text = QStringLiteral("---\ntitle: \"") + escapedTitle + QStringLiteral("\"\n");
    if (QJsonObject json; revision.number > 0) {
        revision.write(json);
        text += QStringLiteral("revision: ")
            + QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact)) + QLatin1Char('\n');
    }
    text += more;
    text += QStringLiteral("---\n\n") + content;
    return text.toUtf8();
}

bool MarkdownNote::saveToFile(const QString& filePath) const
{
    BundleFile file(filePath);
    file.setDirectWriteFallback(false);
    const QByteArray data = toData();
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "MarkdownNote::saveToFile: Failed to open file for writing:" << filePath;
        return false;
    }
    return file.write(data) == data.size() && file.commit();
}

MarkdownNote MarkdownNote::loadFromFile(const QString& filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};  // Return invalid note (empty id)
    }
    return fromData(QFileInfo(filePath).baseName(), file.readAll());
}

MarkdownNote MarkdownNote::fromData(const QString& id, const QByteArray& data)
{
    MarkdownNote note;
    note.id = id;
    QString text = QString::fromUtf8(data);
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));  // written on Windows by earlier versions

    const qsizetype end = text.startsWith(QLatin1String("---\n")) ? text.indexOf(QLatin1String("\n---\n"), 3) : -1;
    if (end >= 0) {
        const QString frontMatter = text.mid(4, end - 4);
        note.content = text.mid(end + 5).trimmed();
        note.title = titleIn(frontMatter);
        note.revision = revisionIn(frontMatter);
        const QStringList lines = frontMatter.split(QLatin1Char('\n'));
        for (const QString& line : lines) {
            if (!line.isEmpty() && !line.startsWith(QLatin1String("title:")) && !line.startsWith(QLatin1String("revision:"))) {
                note.more += line + QLatin1Char('\n');
            }
        }
    } else {
        note.content = text;
        note.title = QCoreApplication::translate("MarkdownNote", "Untitled");
    }
    return note;
}


// ----------------------------------------------------------------------------
// loadPreviewFromFile
// ----------------------------------------------------------------------------
//
// Streams a small prefix from disk instead of `readAll()`-ing the whole note,
// parses the optional YAML front matter for the title, and then extracts the
// first non-blank body line (truncated) as the snippet.
//
// This is the hot path for populating the NotesTreePanel when an L2 row is
// expanded.  On low-RAM targets a notebook can easily hold dozens of notes
// per LinkObject, so we:
//   - read at most ~10 KB (enough for any reasonable front matter + a line)
//     even when the caller asks for a smaller maxBodyBytes;
//   - never hold more than a tiny QString per note in memory.
// ----------------------------------------------------------------------------
MarkdownNotePreview MarkdownNote::loadPreviewFromFile(const QString& filePath,
                                                     int maxBodyBytes)
{
    MarkdownNotePreview preview;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return preview;  // invalid (id empty)
    }

    QFileInfo info(filePath);
    preview.id = info.baseName();

    // Read a bounded prefix: room for front matter + enough body to slice a
    // snippet. The bound ensures we never stall on a huge one-liner. The revision
    // of a note that many devices changed takes most of it.
    constexpr qint64 kMaxPrefixBytes = 10240;
    const qint64 readLimit = qMin<qint64>(kMaxPrefixBytes,
                                          qMax(maxBodyBytes, 0) + 8192);
    const QByteArray rawBytes = file.read(readLimit);
    const QString raw = QString::fromUtf8(rawBytes);

    QString body;

    // Parse the same front matter format as loadFromFile().
    if (raw.startsWith(QLatin1String("---\n"))) {
        const qsizetype endMarker = raw.indexOf(QLatin1String("\n---\n"), 4);
        if (endMarker != -1) {
            const QString frontMatter = raw.mid(4, endMarker - 4);
            body = raw.mid(endMarker + 5);

            preview.title = titleIn(frontMatter);
        } else {
            body = raw;  // malformed front matter — treat all as body
        }
    } else {
        body = raw;      // no front matter
    }

    // First non-blank line of body, trimmed & length-capped.
    const QStringList lines = body.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty()) continue;
        preview.snippet = trimmed;
        break;
    }
    if (maxBodyBytes > 0 && preview.snippet.size() > maxBodyBytes) {
        preview.snippet.truncate(maxBodyBytes);
        preview.snippet.append(QLatin1String("..."));
    }

    return preview;
}

