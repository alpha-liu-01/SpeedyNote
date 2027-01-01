// ============================================================================
// ReadBefore - Implementation
// ============================================================================

#include "ReadBefore.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

constexpr quint32 kVersion = 1;
constexpr int kSaveEach = 40;

/// The same on every start, unlike qHash()
quint64 numberOf(const QByteArray& data)
{
    const QByteArray sum = QCryptographicHash::hash(data, QCryptographicHash::Md5);
    quint64 number = 0;
    memcpy(&number, sum.constData(), sizeof(number));
    return number;
}

} // namespace

ReadBefore::ReadBefore(const QString& bundle, const QString& file, const QString& by)
    : m_bundle(bundle), m_file(file), m_by(by.toUtf8())
{
    QFile in(m_file);
    if (!in.open(QIODevice::ReadOnly)) {
        return;
    }
    QDataStream stream(&in);
    stream.setVersion(QDataStream::Qt_6_4);
    quint32 version = 0;
    QByteArray with;
    stream >> version >> with;
    if (version == kVersion && with == m_by) {
        stream >> m_known;
        if (stream.status() != QDataStream::Ok) {
            m_known.clear();
        }
    }
}

QString ReadBefore::fileFor(const QString& notebookId)
{
    const QByteArray name = QCryptographicHash::hash(notebookId.toUtf8(), QCryptographicHash::Md5).toHex();
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/read/") + QString::fromLatin1(name);
}

QStringList ReadBefore::left()
{
    m_left.clear();
    QHash<quint64, quint64> still;
    for (const QString& folder : {QStringLiteral("/pages"), QStringLiteral("/tiles")}) {
        QDirIterator files(m_bundle + folder, {QStringLiteral("*.json")}, QDir::Files);
        while (files.hasNext()) {
            files.next();
            const QFileInfo info = files.fileInfo();
            QString name = info.fileName();
            if (name.endsWith(QLatin1String(".ocr.json"))) {
                continue;
            }
            name.chop(5);
            const quint64 looks = numberOf(QByteArray::number(info.lastModified().toMSecsSinceEpoch()) + ' ' + QByteArray::number(info.size()));
            const quint64 key = numberOf(name.toUtf8());
            if (const auto known = m_known.constFind(key); known != m_known.cend() && *known == looks) {
                still.insert(key, looks);
            } else {
                m_left.insert(name, looks);
            }
        }
    }
    m_known = still;  // without pages that are gone
    return m_left.keys();
}

void ReadBefore::done(const QString& name)
{
    if (const auto found = m_left.constFind(name); found != m_left.cend()) {
        m_known.insert(numberOf(name.toUtf8()), *found);
        m_left.erase(found);
        ++m_new;
    }
}

void ReadBefore::save(bool soon)
{
    if (m_new == 0 || (soon && m_new < kSaveEach)) {
        return;
    }
    m_new = 0;
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile out(m_file);
    if (out.open(QIODevice::WriteOnly)) {
        QDataStream stream(&out);
        stream.setVersion(QDataStream::Qt_6_4);
        stream << kVersion << m_by << m_known;
        out.commit();
    }
}
