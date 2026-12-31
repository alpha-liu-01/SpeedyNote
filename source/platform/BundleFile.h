#pragma once

// ============================================================================
// File writer for .snb bundle contents
// ============================================================================
// Everywhere except HarmonyOS this is a plain QSaveFile: the data goes to a
// temporary file in the same directory and is renamed over the target on
// commit(), so an interrupted save can never leave a half-written page, tile or
// manifest behind.
//
// HarmonyOS user folders cannot do that. The sharefs layer backing
// /storage/Users/<user> allows creating and writing files but refuses
// rename(2), so commit() fails with EACCES. Worse, QSaveFile deletes its
// temporary when the commit fails, so a bundle save used to produce the whole
// directory tree with not a single file inside it.
//
// So on HarmonyOS this degrades to writing straight to the target file. The
// cost is real and worth stating plainly: a save interrupted by a crash or a
// kill can leave a truncated file, where other platforms would still have the
// previous version. There is no way around it while the bundle lives in a user
// folder -- the atomic swap needs the rename that filesystem denies. Bundles
// kept in app-private storage are not affected, since QSaveFile is used there.
//
// Whole saves are not affected either: BundleSave writes the files a second time
// next to the old ones first, and finishes the job after a crash.
// ============================================================================

#include <QByteArray>
#include <QtGlobal>

#include <QString>

#include <algorithm>
#include <functional>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_HARMONY)
#define SPEEDYNOTE_WRITES_IN_PIECES
#include <fcntl.h>
#endif

/// Lets tests stop a save at any point (BundleSaveTests). Called before each
/// change to a file of a bundle; false makes that change fail.
struct BundleSteps {
#ifdef SPEEDYNOTE_DEBUG
    static inline std::function<bool(const QString& file)> before;
    static bool allow(const QString& file) { return !before || before(file); }
#else
    static constexpr bool allow(const QString&) { return true; }
#endif
};

#ifdef Q_OS_HARMONY

#include <QFile>

#include <unistd.h>

class BundleFile : public QFile
{
public:
    using QFile::QFile;

    // Accepted and ignored: this class only ever writes directly, so there is
    // no temporary file whose failure could trigger a fallback. Kept so the
    // call sites stay identical across platforms.
    void setDirectWriteFallback(bool) {}

    bool commit()
    {
        if (!BundleSteps::allow(fileName())) {
            cancelWriting();
            return false;
        }
        const bool flushed = flush() && ::fsync(handle()) == 0;
        close();
        return flushed && error() == QFileDevice::NoError;
    }

    void cancelWriting()
    {
        // Nothing to discard, so the partially written target has to go. Unlike
        // QSaveFile this cannot restore a previous version; there is none left.
        close();
        remove();
    }
};

#else

#include <QSaveFile>

class BundleFile : public QSaveFile
{
public:
    using QSaveFile::QSaveFile;

    bool commit()
    {
        if (!BundleSteps::allow(fileName())) {
            cancelWriting();
        }
        return QSaveFile::commit();
    }
};

#endif

/**
 * @brief Write all of @p data without slowing down everything else.
 *
 * A dense page is 20 MB. On a file system that compresses (Btrfs), the kernel
 * then works on all of it at once, on every core: on a tablet with two of them the
 * pen stood still for up to 0.1 s. So it gets one piece after the other, which
 * takes hardly longer. For threads that nobody waits for.
 */
inline bool writeInPieces(BundleFile& file, const QByteArray& data)
{
#ifdef SPEEDYNOTE_WRITES_IN_PIECES
    constexpr qint64 kPiece = 512 * 1024;
    for (qint64 at = 0; at < data.size(); at += kPiece) {
        const qint64 size = std::min<qint64>(kPiece, data.size() - at);
        const qint64 place = file.pos();
        if (file.write(data.constData() + at, size) != size || !file.flush()) {
            return false;
        }
        // Not all file systems can do it, and commit() makes sure of the data anyway.
        // Twice, as Btrfs is still compressing after the first time.
        for (int i = 0; i < 2 && data.size() > kPiece; ++i) {
            sync_file_range(file.handle(), place, size,
                            SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER);
        }
    }
    return true;
#else
    return file.write(data) == data.size();
#endif
}
