#pragma once

// ============================================================================
// ReaderFiles - the files with which LineReader reads further scripts
// ============================================================================
// Latin letters, Chinese and Japanese are in the program. Each other script is a file of
// 4 to 7 MB that is fetched when somebody ticks it (AlsoRead). tools/reader says how they
// are made. A file is never changed: a better one gets another name.
// ============================================================================

#include <QString>
#include <QStringList>
#include <QVector>

namespace ReaderFiles {

struct File {
    QString id;           ///< In settings, in notebooks, and in InkText::engine. Never changes
    QString name;         ///< Of the file
    qint64 size = 0;
    QByteArray sha256;    ///< As hex
    bool isLarge = false; ///< Windows would carry what is in the other folder from computer to computer
};

const QVector<File>& all();
/// The large model that reads thoroughly: what it knows of language, and of pictures. See Thorough
const QVector<File>& large();
/// For tests
void replace(const QVector<File>& files);
void replaceLarge(const QVector<File>& files);
/// Null if there is no such script.
const File* find(const QString& id);

/// Where the files are on this device
QString folder(bool large = false);
QString path(const File& file);
bool isThere(const File& file);
/// Of these, the scripts that can be read now. Always in the same order
QStringList usable(const QStringList& ids);

/// Where files can be had, the one to try first at the beginning
QStringList places(const QString& name);

} // namespace ReaderFiles
