#pragma once

// ============================================================================
// ThemeManager - light or dark, which accent and which style (alpha3 7.1)
// ============================================================================
// The only one who knows. The UI asks here and listens to changed(); nobody else asks
// the system or looks at the palette to find out whether it is dark.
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

    /// With the user's or the system's accent.
    const Style& style() const;
    /// The colours of the desktop, which some styles use
    const Style::Scheme& scheme() const { return m_scheme; }
    /// Its files have changed.
    void readStyleAgain();

    /// The user has asked the system for strong contrast.
    bool isStrong() const { return m_strong; }

    /// Small things to click on, because there is no touch screen.
    bool isDense() const { return m_dense; }

signals:
    void changed();

private:
    ThemeManager();

    friend class ThemeTests;
    void refresh();
    bool findDark() const;
    static bool findDense();
    static bool findStrong(const Style::Contrast& colors);
    static QColor chosenAccent();
    void tellWindow();

    /// What the UI sees
    struct State {
        bool dark = false;
        bool dense = false;
        QColor accent;
        QString style;
        bool strong = false;
        Style::Contrast contrast;
        Style::Scheme scheme;

        bool operator==(const State& o) const
        {
            return dark == o.dark && dense == o.dense && accent == o.accent
                && style == o.style && strong == o.strong && contrast == o.contrast && scheme == o.scheme;
        }
    };
    State state() const;

    bool m_started = false;
    bool m_refreshing = false;
    bool m_dark = false;
    bool m_dense = false;
    bool m_strong = false;
    Style::Contrast m_contrast;  ///< The system's own colours for it, if it has any
    Style::Scheme m_scheme;      ///< Of the desktop, if it has one
    std::optional<Look> m_told;  ///< What the window was told last
    int m_requested = 0;  ///< Qt::ColorScheme, of the system
    State m_last;
    mutable std::optional<Style> m_style;
};
