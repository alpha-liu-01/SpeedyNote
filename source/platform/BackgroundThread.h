#pragma once

// ============================================================================
// BackgroundThread - work that gives way to the pen
// ============================================================================
// Saving a page full of ink keeps a core busy for more than a second on a small
// tablet, and that has only two: one for the canvas, one for the compositor. On
// Linux and Android, QThread::LowPriority changes nothing, so a thread says it
// itself. It is for good, so only for threads that do nothing else.
// ============================================================================

#include <QtGlobal>

#if defined(Q_OS_LINUX) && !defined(Q_OS_HARMONY)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace BackgroundThread {

/// To be called on the thread itself. Elsewhere, start it with QThread::LowPriority.
inline void giveWay()
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_HARMONY)
    // Linux has a priority for each thread, unlike POSIX
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

} // namespace BackgroundThread
