#pragma once

// ============================================================================
// PlatformServices - What SpeedyNote asks the system for
// ============================================================================
// One interface, one implementation per platform (source/android, ios, harmony, and
// WindowsServices.cpp here). What a platform doesn't answer has a
// default that is right for a desktop or does nothing, so callers need no #ifdef.
//
// GUI thread only, except where noted.
// ============================================================================

#include "../viewport/InputSystem.h"

#include <QColor>
#include <QMargins>
#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

class QApplication;
class QCursor;
class QPalette;
class CanvasHost;
class QWidget;
class QWindow;

class PlatformServices : public QObject
{
    Q_OBJECT

public:
    /// Of the platform SpeedyNote runs on
    static PlatformServices& instance();
    /// For tests: @p other answers from now on; null: the platform again.
    static void replace(PlatformServices* other);

    PlatformServices() = default;
    ~PlatformServices() override = default;

    // ===== Start and look =====

    /// Fonts, and what the platform needs from every window
    virtual void start(QApplication& app);

    // Whether it is dark is ThemeManager's to know: ask there.
    /// Gives the widgets their colours. The system's own if those are as dark as wanted.
    virtual void applyLook(bool dark);
    /// Back to the colours that the system has for widgets, if it has any.
    void clearLook();
    static bool isPaletteDark();
    /// The colour that the user has chosen for all apps, if the system has such a thing.
    virtual QColor accent() const;
    /// What is seen of a window before anything is drawn in it, also at the next start.
    /// @p follows: it changes when the system goes from light to dark.
    virtual void setWindowColor(const QColor& color, bool dark, bool follows);

    /// A window with something to write on or type into has come up.
    virtual void windowShown(QWidget* window);
    /// Parts of the window that the system covers: status bar, camera, rounded corners
    virtual QMargins safeArea(const QWindow* window) const;

    // ===== Window =====

    /// Fullscreen and back to what it was before
    virtual void setFullScreen(QWidget* window, bool on);
    /// The app goes away without ending. @return false if there is no such thing
    virtual bool toBackground();
    /// The UI makes room for the keyboard on the screen itself: the system doesn't push the
    /// window up.
    virtual void makesRoomForKeyboard();

    // ===== Files =====

    /// From now on fileGiven() is heard: also of what the app was started with.
    virtual void takeFiles();
    /// The system has a sheet for giving files to other apps.
    virtual bool canShare() const;
    virtual void share(const QStringList& files, const QString& mimeType, const QString& title);

    /// @p folder: where the user found it, to start there next time. Empty if unknown.
    using Picked = std::function<void(const QString& file, const QString& folder)>;
    using PickedNotebooks = std::function<void(const QStringList& files, const QString& folder)>;

    /// Lets the user choose a PDF and calls @p done, now or later; not at all if they cancel.
    /// @p folder is where to look first, if the platform has folders.
    virtual void pickPdf(QWidget* parent, const QString& title, const QString& folder, const Picked& done);
    /// The system has a bin that the user knows. Elsewhere the app keeps what was deleted (DeletedNotebooks).
    static constexpr bool hasRecycleBin()
    {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
        return false;
#else
        return true;
#endif
    }
    /// There may be none for this place: on a network drive, for example. Then it stays, and
    /// this is false. Any thread.
    virtual bool recycle(const QString& path);
    /// Opens the file manager where it is.
    virtual void showInFileManager(const QString& path);

    /// Exported notebooks (.snbx), and where to put them (empty: the usual folder)
    virtual void pickNotebooks(QWidget* parent, const PickedNotebooks& done);

    // ===== Notifications =====

    enum class Notice { Export, Import };
    virtual bool canNotify() const;
    virtual void notify(Notice about, const QString& title, const QString& text, bool success);

    // ===== Touch and pen =====
    // Asked through InputSystem, where a recording can answer instead.

    /// How many fingers the system counts, if it does
    virtual InputSystem::Fingers fingers() const;
    /// Where the first two are, in the coordinates of @p view
    virtual bool fingerPositions(const CanvasHost& canvas, QPointF& first, QPointF& second) const;
    /// The pen is turned around, and Qt may not say so.
    virtual bool penIsEraser() const;

    /// How the system shows a mouse or a hovering pen while it is over a canvas. Only for
    /// systems where Qt sets no cursor. Null: as the system likes.
    virtual void setPointer(const QCursor* cursor);

    /// What a double tap on the pen should do; the user chose it in the system's settings.
    enum class PenTap { SwitchEraser, PreviousTool, ShowColors };

protected:
    void usePalette(const QPalette& palette);

private:
    bool m_ownPalette = false;

signals:
    // A file that another app wants to be opened here, where the system has no other way to say
    // so (Android): it is being copied, and it is there. An empty path: that has failed.
    void fileComing();
    void fileGiven(const QString& path);
    /// Colours of the system have changed. What Qt reports itself needs no signal.
    void lookChanged();
    void penTapped(PlatformServices::PenTap what);
    /// Android's Back button or gesture
    void backPressed();
};

/// Each platform's file defines this one.
std::unique_ptr<PlatformServices> makePlatformServices();
