#pragma once

// ============================================================================
// Patiently - for files that somebody else has open for a moment
// ============================================================================
// On Windows, a file that anybody has open can't be replaced: a virus scanner that
// looks at what was just written, a sync program, or this app reading it on another
// thread. That is over in a few milliseconds, so it is no reason to give up.
// ============================================================================

#include "BundleFile.h"

#include <QtGlobal>

#ifdef Q_OS_WIN
#include <QDir>
#include <QString>
#include <QThread>

#include <string>
#endif

/// Calls @p attempt until it returns true. On Windows, for up to half a second;
/// elsewhere, once.
template <typename Attempt>
bool patiently(Attempt attempt)
{
#ifdef Q_OS_WIN
#ifdef SPEEDYNOTE_DEBUG
    if (BundleSteps::before) {
        return attempt();  // a test decides what fails
    }
#endif
    for (int i = 0; i < 20; ++i) {
        if (attempt()) {
            return true;
        }
        QThread::msleep(25);
    }
#endif
    return attempt();
}

#ifdef Q_OS_WIN
/// @p path for functions of Windows, which else refuse paths of more than 260 characters.
inline std::wstring windowsPath(const QString& path)
{
    const QString native = QDir::toNativeSeparators(QDir::cleanPath(path));
    if (native.size() < 240 || native.startsWith(QLatin1String("\\\\?\\")) || !QDir::isAbsolutePath(path)) {
        return native.toStdWString();
    }
    return (native.startsWith(QLatin1String("\\\\")) ? QLatin1String("\\\\?\\UNC") + native.mid(1)
                                                     : QLatin1String("\\\\?\\") + native)
        .toStdWString();
}
#endif
