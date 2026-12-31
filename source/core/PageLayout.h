#pragma once

// ============================================================================
// PageLayout - how the pages of a notebook are arranged on the canvas (F3)
// ============================================================================
// Belongs to the view: each device remembers it for each notebook (DeviceStore).
// Which way a book is read (right to left) is the notebook's: Document::rightToLeft.
//
// Pages that are side by side and belong together are a group: one page, or two.
// Groups follow each other along the flow.
// ============================================================================

#include <QString>
#include <QStringList>

struct PageLayout {
    enum class Flow {
        Down,       ///< Below each other
        Sideways,   ///< In one row
        Single      ///< One group at a time, turned like the pages of a book
    };
    enum class Across {
        One,
        Two,
        WhatFits    ///< Two if the view is wide enough
    };

    Flow flow = Flow::Down;
    Across across = Across::One;  ///< In a row, one page is like the next: ignored
    bool coverAlone = false;      ///< Two pages: the first is on its own, as in a book

    static constexpr PageLayout column() { return {}; }
    static constexpr PageLayout twoColumns() { return {Flow::Down, Across::Two, false}; }

    bool operator==(const PageLayout& o) const
    {
        return flow == o.flow && across == o.across && coverAlone == o.coverAlone;
    }
    bool operator!=(const PageLayout& o) const { return !(*this == o); }

    /// Such as "down two cover". For settings and view.json.
    QString toString() const
    {
        QStringList words{flow == Flow::Down       ? QStringLiteral("down")
                          : flow == Flow::Sideways ? QStringLiteral("sideways")
                                                   : QStringLiteral("single")};
        if (across != Across::One) {
            words += across == Across::Two ? QStringLiteral("two") : QStringLiteral("auto");
        }
        if (coverAlone) {
            words += QStringLiteral("cover");
        }
        return words.join(QLatin1Char(' '));
    }
    /// What it doesn't know is as in a new layout.
    static PageLayout fromString(const QString& text)
    {
        const QStringList words = text.split(QLatin1Char(' '));
        const auto has = [&words](const char* word) { return words.contains(QLatin1String(word)); };
        PageLayout l;
        l.flow = has("sideways") ? Flow::Sideways : has("single") ? Flow::Single : Flow::Down;
        l.across = has("two") ? Across::Two : has("auto") ? Across::WhatFits : Across::One;
        l.coverAlone = has("cover");
        return l;
    }
};

/// A zoom that follows the size of the view, until the user zooms by hand.
enum class PageFit { None, Width, Page };

inline QString pageFitName(PageFit fit)
{
    return fit == PageFit::Width  ? QStringLiteral("width")
           : fit == PageFit::Page ? QStringLiteral("page")
                                  : QString();
}
inline PageFit pageFitFrom(const QString& name)
{
    return name == QLatin1String("width")  ? PageFit::Width
           : name == QLatin1String("page") ? PageFit::Page
                                           : PageFit::None;
}
