#pragma once

// ============================================================================
// ThemeManager - light or dark, which accent and which style (alpha3 7.1)
// ============================================================================
// The only one who knows. Both UIs ask here and listen to changed(); nobody else asks
// the system or looks at the palette to find out whether it is dark.
//
// The old UI takes isDark() and widgetAccent() from here, and its palette is set here
// (PlatformServices::applyLook). The new UI uses style().
//
// GUI thread only.
// ============================================================================

#include "Style.h"

#include <QColor>
#include <QObject>

#include <optional>

class ThemeManager : public QObject
{
    Q_OBJECT

public:
    enum class Look { System, Light, Dark };

    static ThemeManager& instance();

    /// After PlatformServices::start(). Without it, isDark() just looks at the palette.
    void start();

    bool isDark() const;
    Look look() const;
    static void setLook(Look look);  ///< Stores it; changed() follows.

    /// Of the old UI: the user's, or what the system marks things with.
    QColor widgetAccent() const;

    /// Of the new UI, with the user's or the system's accent.
    const Style& style() const;
    /// Its files have changed.
    void readStyleAgain();

    /// Small things to click on, because there is no touch screen.
    bool isDense() const { return m_dense; }

    /// The new UI is shown, so the window has its colour before the first frame.
    void setNewUi(bool on);

signals:
    void changed();

private:
    ThemeManager();

    void refresh();
    bool findDark() const;
    static bool findDense();
    static QColor chosenAccent();
    void tellWindow();

    /// What the old UI sees, and what the new one does
    struct State {
        bool dark = false;
        bool dense = false;
        QColor widgetAccent;
        QColor accent;
        QString style;

        bool operator==(const State& o) const
        {
            return dark == o.dark && dense == o.dense && widgetAccent == o.widgetAccent && accent == o.accent
                && style == o.style;
        }
    };
    State state() const;

    bool m_started = false;
    bool m_refreshing = false;
    bool m_dark = false;
    bool m_dense = false;
    bool m_newUi = false;
    std::optional<Look> m_told;  ///< What the window was told last
    int m_requested = 0;  ///< Qt::ColorScheme, of the system
    State m_last;
    mutable std::optional<Style> m_style;
};
