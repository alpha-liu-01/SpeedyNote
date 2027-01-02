#pragma once

// ============================================================================
// Settings - Every setting of the app: its name, its type and its default
// ============================================================================
//
//   if (Settings::get(Option::pdfDarkMode)) ...
//   Settings::set(Option::pdfDarkMode, false);
//   Settings::instance().onChange(Option::pdfDarkMode, this, [this] { ... });
//
// SpeedyNote 1.x reads the same file: settings may be added, but not renamed or
// stored another way.
//
// Reading works from any thread. Writing belongs to the GUI thread, as changed()
// is sent from there.
// ============================================================================

#include <QColor>
#include <QObject>
#include <QSettings>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <type_traits>

/// One setting. Enums are stored as their number.
template <typename T>
struct Setting {
    using Type = T;  // as a parameter's type, leaves T to be found from the setting alone
    QString key;
    T fallback{};
};

class Settings : public QObject
{
    Q_OBJECT

public:
    static Settings& instance();

    template <typename T>
    static T get(const Setting<T>& setting)
    {
        return get(setting, setting.fallback);
    }

    /// For settings whose default depends on something, such as dark mode.
    template <typename T>
    static T get(const Setting<T>& setting, const typename Setting<T>::Type& fallback)
    {
        const QVariant stored = read(setting.key);
        if (!stored.isValid()) {
            return fallback;
        }
        if constexpr (std::is_enum_v<T>) {
            return static_cast<T>(stored.toInt());
        } else {
            return stored.value<T>();
        }
    }

    /// Stores the value and says so. Nothing happens if it is stored already.
    template <typename T>
    static void set(const Setting<T>& setting, const typename Setting<T>::Type& value)
    {
        if (has(setting) && get(setting) == value) {
            return;
        }
        write(setting.key, toVariant(value));
    }

    /// Whether the user, or the app, has ever chosen a value.
    template <typename T>
    static bool has(const Setting<T>& setting)
    {
        return contains(setting.key);
    }

    template <typename T>
    static void remove(const Setting<T>& setting)
    {
        if (has(setting)) {
            write(setting.key, QVariant());
        }
    }

    /// Calls @p then after each change, as long as @p context lives.
    template <typename T, typename Function>
    QMetaObject::Connection onChange(const Setting<T>& setting, const QObject* context, Function then)
    {
        return connect(this, &Settings::changed, context, [key = setting.key, then](const QString& changedKey) {
            if (changedKey == key) {
                then();
            }
        });
    }

    /// Keeps the settings in @p path instead, an INI file. For tests, which must not
    /// touch the user's. Empty: the usual place. @return what it was before.
    static QString useFile(const QString& path);

    /// Writes to disk now instead of soon, for marks that must outlive a crash.
    static void sync();

    // ===== For lists of settings, such as a page made from data =====

    /// The value of one of the settings in Option, or its default.
    Q_INVOKABLE static QVariant value(const QString& key);
    /// Stores a value as the type the setting has. False if there is no such setting.
    Q_INVOKABLE static bool setValue(const QString& key, const QVariant& value);
    /// The names of all settings in Option.
    static QStringList known();

    // ===== Several settings that belong together =====

    /// Paper for new notebooks. The colours nobody chose depend on dark mode.
    struct Paper {
        QSizeF size;
        int type;  ///< Page::BackgroundType
        QColor color;
        QColor gridColor;
        int gridSpacing;
        int lineSpacing;

        bool operator==(const Paper& other) const
        {
            return size == other.size && type == other.type && color == other.color && gridColor == other.gridColor
                && gridSpacing == other.gridSpacing && lineSpacing == other.lineSpacing;
        }
    };
    static Paper paper();
    static void setPaper(const Paper& paper);

    /// A folder used before, or @p otherwise if there is none or it is gone.
    static QString folder(const Setting<QString>& setting, const QString& otherwise);

    /// While one lives, changes are written to disk together instead of one by one.
    class Together
    {
    public:
        Together();
        ~Together();
        Together(const Together&) = delete;
        Together& operator=(const Together&) = delete;

    private:
        QSettings* m_outer;
        QSettings m_file;
    };

signals:
    void changed(const QString& key);

private:
    Settings() = default;

    template <typename T>
    static QVariant toVariant(const T& value)
    {
        if constexpr (std::is_enum_v<T>) {
            return QVariant(static_cast<int>(value));
        } else {
            return QVariant::fromValue(value);
        }
    }

    static bool contains(const QString& key);
    static QVariant read(const QString& key);
    static void write(const QString& key, const QVariant& value);  // invalid: removes it
    static bool declare(const QString& key, const QVariant& fallback);

    template <typename T>
    friend struct Declared;
};

/// A setting that value(), setValue() and known() can find by its name.
template <typename T>
struct Declared : Setting<T> {
    explicit Declared(const QString& key, const T& fallback = T())
        : Setting<T>{key, fallback}
    {
        Settings::declare(key, Settings::toVariant(fallback));
    }
};

// ============================================================================
// The settings
// ============================================================================

namespace Option {

// ----- Paper for new notebooks. Without a colour: light, also while the app is dark (DarkPaper.h) -----
inline const Declared<double> pageWidth(QStringLiteral("page/width"), 816);
inline const Declared<double> pageHeight(QStringLiteral("page/height"), 1056);
inline const Declared<int> paperType(QStringLiteral("background/type"), 3);  // Grid
inline const Declared<QString> paperColor(QStringLiteral("background/color"));
inline const Declared<QString> paperGridColor(QStringLiteral("background/gridColor"));
inline const Declared<int> paperGridSpacing(QStringLiteral("background/gridSpacing"), 32);
inline const Declared<int> paperLineSpacing(QStringLiteral("background/lineSpacing"), 32);

// ----- Canvas -----
inline const Declared<bool> pdfDarkMode(QStringLiteral("display/pdfDarkMode"), true);
inline const Declared<bool> skipImageMasking(QStringLiteral("display/skipImageMasking"), false);
inline const Declared<QString> canvasRenderer(QStringLiteral("display/canvasRenderer"),
                                              QStringLiteral("auto"));  // auto, gpu, cpu
inline const Declared<QString> canvasFrameRate(QStringLiteral("display/canvasFrameRate"),
                                               QStringLiteral("auto"));  // auto, once, twice
inline const Declared<QString> pageLayout(QStringLiteral("display/pageLayout"),
                                          QStringLiteral("down"));  // for new notebooks, see PageLayout
inline const Declared<bool> scrollBarPinned(QStringLiteral("scrollbar/pinned"));  // default: with a keyboard

// ----- Hands and wheels -----
inline const Declared<double> wheelScrollSpeed(QStringLiteral("tools/wheelScrollSpeed"), 40.0);
inline const Declared<bool> panOutsidePages(QStringLiteral("tools/panOutsidePages"), true);
inline const Declared<int> eraserUndoGrouping(QStringLiteral("tools/eraserUndoGrouping"), 0);  // 1: per stroke
inline const Declared<int> touchGestureMode(QStringLiteral("touchGestureMode"), 2);  // TouchGestureMode::Full
inline const Declared<bool> fingerDraws(QStringLiteral("touch/fingerDraws"), false);      // one finger, instead of moving the page
inline const Declared<bool> fingerOffered(QStringLiteral("touch/fingerOffered"), false);  // asked once whether it should
inline const Declared<bool> penSeen(QStringLiteral("touch/penSeen"), false);              // this device has a pen
inline const Declared<QString> textFont(QStringLiteral("text/font"));  // of new text boxes; empty: the system's
inline const Declared<double> textSize(QStringLiteral("text/size"), 16.0);  // not set: on lined paper what fits it
inline const Declared<bool> textOnLines(QStringLiteral("text/onLines"), true);  // of the paper
inline const Declared<QString> textColor(QStringLiteral("text/color"));  // empty: dark or light, whatever can be read
inline const Declared<bool> softStart(QStringLiteral("pen/softStart"), false);
inline const Declared<bool> holdMakesShapes(QStringLiteral("pen/holdMakesShapes"), true);
inline const Declared<bool> palmRejection(QStringLiteral("palmRejection/enabled"), false);
inline const Declared<int> palmRejectionDelayMs(QStringLiteral("palmRejection/delayMs"), 500);

// ----- Look and language -----
inline const Declared<QString> look(QStringLiteral("theme/look"), QStringLiteral("system"));  // system, light, dark
inline const Declared<QString> style(QStringLiteral("theme/style"));  // empty: the platform's
inline const Declared<QString> controlSize(QStringLiteral("theme/controlSize"),
                                           QStringLiteral("auto"));  // auto, touch, dense
inline const Declared<QString> trayEdge(QStringLiteral("ui/trayEdge"), QStringLiteral("top"));  // top, bottom, left, right
inline const Declared<bool> trayFolds(QStringLiteral("ui/trayFolds"), true);  // gets small while writing
inline const Declared<bool> keepAwake(QStringLiteral("ui/keepAwake"), true);  // the screen, while a notebook is used
inline const Declared<QString> hand(QStringLiteral("ui/hand"), QStringLiteral("right"));  // that writes: left, right
inline const Declared<QString> layout(QStringLiteral("ui/layout"), QStringLiteral("tray"));  // tray, pens
inline const Declared<QString> trayTools(QStringLiteral("ui/trayTools"));  // see QuickTools::tray(); empty: the usual ones
inline const Declared<bool> restoreTabs(QStringLiteral("ui/restoreTabs"), true);  // else it starts with the launcher
inline const Declared<bool> useCustomAccentColor(QStringLiteral("useCustomAccentColor"), false);
inline const Declared<QString> customAccentColor(QStringLiteral("customAccentColor"), QStringLiteral("#316882"));
inline const Declared<bool> useSystemLanguage(QStringLiteral("useSystemLanguage"), true);
inline const Declared<QString> language(QStringLiteral("languageOverride"), QStringLiteral("en"));

// ----- Handwriting recognition -----
inline const Declared<bool> readsByItself(QStringLiteral("handwriting/byItself"), true);  // in all notebooks
inline const Setting<QStringList> alsoRead{QStringLiteral("handwriting/alsoRead")};  // further scripts, see ReaderFiles
// Read thoroughly (Thorough)
inline const Declared<QString> thoroughOn(QStringLiteral("handwriting/thoroughOn"), QStringLiteral("auto"));  // auto, processor
inline const Declared<bool> thoroughByItself(QStringLiteral("handwriting/thoroughByItself"), false);  // where it is fast
inline const Declared<bool> thoroughOnlyWifi(QStringLiteral("handwriting/onlyWifi"), true);
inline const Setting<bool> thoroughComing{QStringLiteral("handwriting/thoroughComing"), false};  // it isn't all there yet, and wasn't paused
inline const Setting<QStringList> thoroughChip{QStringLiteral("handwriting/thoroughChip")};  // what there was to choose from, and what was best
inline const Setting<double> thoroughSeconds{QStringLiteral("handwriting/thoroughSeconds"), 0};  // for a line
inline const Setting<QStringList> thoroughLater{QStringLiteral("handwriting/thoroughLater")};  // notebooks that were begun
inline const Declared<QString> madeTextFont(QStringLiteral("handwriting/madeTextFont"), QStringLiteral("hand"));  // what ink becomes: hand, print
inline const Declared<QString> handFont(QStringLiteral("handwriting/font"));  // "hand" is this one of the user's own; empty: ours
inline const Setting<bool> offeredScript{QStringLiteral("handwriting/offered"), false};
inline const Declared<QString> ocrLanguage(QStringLiteral("ocrLanguage"));  // until beta1. What it was helps to offer a script

// ----- Notebooks -----
inline const Declared<bool> autoSave(QStringLiteral("autosave/on"), true);
inline const Setting<QStringList> notesFolders{QStringLiteral("notes/folders")};  // see NotesFolders; empty: the usual one
inline const Declared<bool> copyPdfs(QStringLiteral("notes/copyPdfs"), true);  // next to a new notebook
inline const Setting<QStringList> markNames{QStringLiteral("notes/markNames")};  // seven; empty: the colour's
inline const Setting<QString> librarySort{QStringLiteral("library/sort"), QStringLiteral("date")};  // date, name
inline const Setting<bool> libraryAsList{QStringLiteral("library/asList"), false};
inline const Setting<QStringList> libraryOpenFolders{QStringLiteral("library/openFolders")};
inline const Setting<bool> offeredToMove{QStringLiteral("notes/offeredToMove"), false};

// ----- What the app remembers by itself -----
inline const Setting<QStringList> lastOpenTabs{QStringLiteral("session/lastOpenTabs")};
inline const Setting<int> lastActiveTab{QStringLiteral("session/activeTabIndex"), 0};
/// If there were two panes: how many of these tabs are in the first one, which one the other pane
/// shows, "beside" or "stacked", the part of the first one, and where the second view of a notebook was
inline const Setting<QStringList> lastPanes{QStringLiteral("session/panes")};
inline const Setting<bool> lastWasOpen{QStringLiteral("session/notebookShown"), true};  // or the launcher
inline const Setting<bool> openingTabs{QStringLiteral("session/opening"), false};  // still set: it crashed doing that
inline const Setting<bool> sidebarOpen{QStringLiteral("ui/sidebarOpen"), false};
inline const Setting<bool> tabsHidden{QStringLiteral("ui/tabsHidden"), false};
inline const Setting<bool> fillsScreen{QStringLiteral("ui/fillsScreen"), false};  // Android: without the system's bars
inline const Setting<bool> welcomed{QStringLiteral("ui/welcomed"), false};
inline const Setting<QStringList> recentDocuments{QStringLiteral("RecentDocuments")};
inline const Setting<QString> lastSaveFolder{QStringLiteral("FileDialogs/lastSaveDirectory")};
inline const Setting<QString> lastOpenFolder{QStringLiteral("FileDialogs/lastOpenDirectory")};
inline const Setting<bool> toldAboutUpgrade{QStringLiteral("notebooks/toldAboutUpgrade"), false};
inline const Setting<bool> gpuStarting{QStringLiteral("canvas/gpuStarting"), false};
inline const Setting<bool> gpuCrashed{QStringLiteral("canvas/gpuCrashed"), false};
inline const Setting<bool> gpuCrashNotice{QStringLiteral("canvas/gpuCrashNotice"), false};

inline const Declared<QString> exportKind(QStringLiteral("export/kind"), QStringLiteral("pdf"));  // or snbx
inline const Declared<int> exportDpi(QStringLiteral("BatchPdfExport/dpi"), 150);
inline const Declared<bool> exportAnnotationsOnly(QStringLiteral("BatchPdfExport/annotationsOnly"), false);
inline const Declared<bool> exportDarkBackground(QStringLiteral("BatchPdfExport/darkModeBackground"), false);
inline const Declared<bool> exportDarkenStrokes(QStringLiteral("BatchPdfExport/darkenStrokes"), false);
inline const Declared<bool> exportMetadata(QStringLiteral("BatchPdfExport/includeMetadata"), true);
inline const Declared<bool> exportOutline(QStringLiteral("BatchPdfExport/includeOutline"), true);
inline const Declared<int> exportCanvasLayout(QStringLiteral("BatchPdfExport/canvasLayout"), 0);
inline const Declared<int> exportSheetSize(QStringLiteral("BatchPdfExport/sheetSize"), -1);
inline const Declared<bool> exportIncludePdf(QStringLiteral("BatchSnbxExport/includePdf"), true);
inline const Setting<QString> exportPdfFolder{QStringLiteral("BatchPdfExport/outputDirectory")};

} // namespace Option
