#pragma once

// ============================================================================
// ToolState, ToolChoice - The user's pens, and which of them a view has in hand
// ============================================================================
// The pens belong to the app: every window and tab offers the same colours and
// widths, and editing one changes it everywhere. Which one is picked belongs to
// the view, so two tabs can write with different ones.
//
// The lists may have any length. SpeedyNote 1.x has three of each: it reads the
// first three and ignores the count.
// ============================================================================

#include "../core/ToolType.h"

#include <QColor>
#include <QList>
#include <QObject>

#include <array>
#include <optional>

/// A tool with presets of its own. Marker and Highlighter share their colours.
enum class Kit { Pen, Marker, Highlighter, WholeEraser, PartialEraser, Laser };
inline constexpr int kKits = 6;

/// A pen kept as a whole, to be picked with one tap.
struct FavoriteTool {
    Kit kit = Kit::Pen;
    QColor color;
    qreal width = 0;
    qreal minWidth = 0;

    bool operator==(const FavoriteTool& other) const
    {
        return kit == other.kit && color == other.color && width == other.width && minWidth == other.minWidth;
    }
};

class ToolState : public QObject
{
    Q_OBJECT
    Q_PROPERTY(EraserMode eraserMode READ eraserMode WRITE setEraserMode NOTIFY changed)
    Q_PROPERTY(HighlightStyle highlightStyle READ highlightStyle WRITE setHighlightStyle NOTIFY changed)
    Q_PROPERTY(bool highlightOnRelease READ highlightOnRelease WRITE setHighlightOnRelease NOTIFY changed)
    Q_PROPERTY(HighlighterMode highlighterMode READ highlighterMode WRITE setHighlighterMode NOTIFY changed)

public:
    static constexpr qreal kMinEraser = 2.0;
    static constexpr qreal kMaxEraser = 100.0;
    static constexpr int kMarkerAlpha = 128;

    struct Width {
        qreal width = 0;
        qreal min = 0;  ///< Where no pressure ends; for the pen only

        bool operator==(const Width& other) const { return width == other.width && min == other.min; }
    };

    /// Which preset of each kit, by place in its list
    struct Picked {
        std::array<int, kKits> color{};
        std::array<int, kKits> width{};
        /// Instead of a preset: those of a finished pen that was picked
        std::array<std::optional<QColor>, kKits> ownColor{};
        std::array<std::optional<Width>, kKits> ownWidth{};
        int favorite = -1;  ///< Which one, as long as nothing else was picked for its tool
    };

    static ToolState& instance();

    /// Reads everything again.
    void load();

    /// The kit that belongs to a tool, if it has one.
    static std::optional<Kit> kitFor(ToolType tool, EraserMode mode);

    // ===== Presets =====

    /// Without the marker's transparency. As they are kept: see seen().
    const QList<QColor>& colors(Kit kit) const;
    /**
     * @brief How a colour that is kept looks on a page that looks light, or @p onDark.
     *
     * A pen has two colours, one for each: black ink on one is white on the other. One of
     * them is kept, the other is DarkPaper's partner of it. (Marker and laser have one.) So the pens in the tray look like
     * their ink, whatever page is in view. The other way round it is the same function.
     */
    QColor seen(Kit kit, const QColor& color, bool onDark) const;
    const QList<Width>& widths(Kit kit) const { return m_widths[int(kit)]; }

    void setColor(Kit kit, int index, const QColor& color);
    void addColor(Kit kit, const QColor& color);
    void removeColor(Kit kit, int index);  ///< Not the last one

    void setWidth(Kit kit, int index, const Width& width);
    void addWidth(Kit kit, const Width& width);
    void removeWidth(Kit kit, int index);  ///< Not the last one

    const QList<FavoriteTool>& favorites() const { return m_favorites; }
    void setFavorites(const QList<FavoriteTool>& favorites);
    /// Fills the list with a pen of each colour and a marker, if there never was one.
    void makeFavorites();
    void setFavorite(int index, const FavoriteTool& favorite);
    void addFavorite(const FavoriteTool& favorite);
    void removeFavorite(int index);

    // ===== The same in all views =====

    EraserMode eraserMode() const { return m_eraserMode; }
    void setEraserMode(EraserMode mode);
    HighlightStyle highlightStyle() const { return m_highlightStyle; }
    void setHighlightStyle(HighlightStyle style);  ///< Not None: that is highlightOnRelease
    bool highlightOnRelease() const { return m_highlightOnRelease; }
    void setHighlightOnRelease(bool on);
    HighlighterMode highlighterMode() const { return m_highlighterMode; }
    void setHighlighterMode(HighlighterMode mode);

signals:
    void changed();
    /// A preset is gone; those behind it have moved up.
    void colorRemoved(Kit kit, int index);
    void widthRemoved(Kit kit, int index);
    void favoriteRemoved(int index);

private:
    friend class ToolChoice;

    ToolState();

    static Kit colorKit(Kit kit) { return kit == Kit::Highlighter ? Kit::Marker : kit; }
    static Width allowed(Kit kit, const Width& width);
    void migrateEraser();
    void lookWhatPensAreFor();
    static void storeCount(const QString& name, int count);
    void storeWidth(Kit kit, int index) const;
    void storeColors(Kit kit) const;
    void storeWidths(Kit kit) const;

    std::array<QList<QColor>, kKits> m_colors;
    bool m_pensForDark = false;  ///< Their colours are kept as they look on a dark page
    std::array<QList<Width>, kKits> m_widths;
    QList<FavoriteTool> m_favorites;
    EraserMode m_eraserMode = EraserMode::Normal;
    HighlightStyle m_highlightStyle = HighlightStyle::Cover;
    bool m_highlightOnRelease = true;
    HighlighterMode m_highlighterMode = HighlighterMode::Pdf;
    Picked m_last;  ///< What the view in use has picked; new views start with it
};

/// What one view has in hand. A new one starts with what the last view had.
class ToolChoice : public QObject
{
    Q_OBJECT

public:
    explicit ToolChoice(QObject* parent = nullptr);

    /// -1 while a finished pen has another one than the presets
    int colorIndex(Kit kit) const;
    int widthIndex(Kit kit) const;
    void pickColor(Kit kit, int index);
    void pickWidth(Kit kit, int index);
    /// A finished pen: its colour and width, whatever the presets are. The tool is not
    /// changed by this.
    void pickFavorite(int index);
    /// -1 if none is picked
    int favorite() const { return m_picked.favorite; }
    void nextColor(Kit kit);
    void nextWidth(Kit kit);

    /// As the tool draws: with transparency for marker and highlighter
    QColor color(Kit kit) const;
    /// The same as it looks on a page
    QColor seen(Kit kit, bool onDark) const { return ToolState::instance().seen(kit, color(kit), onDark); }
    ToolState::Width width(Kit kit) const;

    /// The same as another view has.
    void take(const ToolChoice& other);

    /// The view is in use now, so new views start with this.
    void makeLast() const;

signals:
    /// Something is picked, or a preset or the tools have changed.
    void changed();

private:
    void followFavorite();
    void leaveFavorite(Kit kit);

    ToolState::Picked m_picked;
};
