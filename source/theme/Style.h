#pragma once

// ============================================================================
// Style - what the new UI looks like, read from a file (alpha3 7.1)
// ============================================================================
// A style is a folder with a style.json and maybe icons (icons/*.svg). It is data
// only: colours for light and dark, corners, shadows, fonts and a few choices. What
// it leaves out comes from the style it is based on, and then from Adwaita. Numbers
// are kept within limits, so no style can make the app unusable. How to make one is
// in resources/themes/README.md.
//
// These come with the app: material, winui, adwaita and plasma, and on Apple's systems apple. The
// user's own are in a folder of the app's data and can't replace those.
// ============================================================================

#include <QColor>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <array>

class QJsonObject;

class Style
{
public:
    /// Colours are asked for by what they are for.
    enum class Role {
        Around,      ///< Behind the pages
        Page,        ///< Behind the launcher and the settings
        Surface,     ///< Floats over the page: tray, menu, sheet
        Bar,         ///< The row with the tabs
        Side,        ///< The sidebar
        Sunken,      ///< Fields and tracks on a surface
        Text,
        Dim,         ///< Text that matters less, and icons beside it
        Outline,
        Accent,      ///< Filled buttons
        AccentInk,   ///< On them
        AccentText,  ///< The accent as text on a surface
        Chosen,      ///< Behind what is chosen
        ChosenInk,   ///< The icon on it
        TabInk,      ///< The text on it
        Ring,        ///< Around the chosen colour of a pen
        Danger
    };
    static constexpr int kRoles = 17;

    enum class Corner { Surface, Tray, Sheet, Button, Field, Item, Chip, Tile, Track, Tab };
    static constexpr int kCorners = 10;

    /// One of the layers a shadow is made of. In pixels, and percent of black.
    struct Shadow {
        int down = 0;
        int blur = 0;
        int grow = 0;
        int black = 0;

        bool operator==(const Shadow& o) const
        {
            return down == o.down && blur == o.blur && grow == o.grow && black == o.black;
        }
    };

    /// The styles there are, the app's own first.
    static QStringList available();
    /// The one that belongs to the platform, and on Linux to the desktop.
    static QString usual();
    /// Reads a style. There always is one: with an unknown @p id it is the usual one,
    /// and problem() says so.
    static Style load(const QString& id);
    /// It comes with the app.
    static bool isOurs(const QString& id);
    /// What a style's folder may be called
    static bool isName(const QString& id);
    /// The `name` in a style.json, or @p otherwise if it has none. Null: that is no style.
    static QString nameIn(const QByteArray& json, const QString& otherwise);
    static constexpr int kMost = 50;
    static constexpr qint64 kLargestFile = 256 * 1024;  ///< Of a style.json, and of an icon somebody adds
    /// Where the user's own are.
    static QString userFolder();
    /// For tests. Empty: the usual place.
    static void setUserFolder(const QString& folder);

    const QString& id() const { return m_id; }
    const QString& name() const { return m_name; }
    /// What was wrong with the file, for whoever makes a style. Empty: nothing.
    const QString& problem() const { return m_problem; }

    const QColor& color(Role role, bool dark) const { return m_colors[dark][size_t(role)]; }
    int corner(Corner corner) const { return m_corners[size_t(corner)]; }
    /// Of a tray, or of what lies higher: a menu or sheet
    const QVector<Shadow>& shadow(bool high, bool dark) const { return m_shadows[dark][high]; }

    // Families to try, in this order. Some systems have one of its own for each weight and
    // for large text: asked for 600, "Segoe UI Variable Text" would come out as 700.
    QStringList fonts(bool strong, bool large) const;
    int fontSize() const { return m_fontSize; }
    int strongWeight() const { return m_strongWeight; }
    int iconSize() const { return m_iconSize; }

    enum class Knob { Full, Small, Growing };
    Knob knob() const { return m_knob; }  ///< Of a switch
    bool joinedTabs() const { return m_joinedTabs; }
    bool joinedChoice() const { return m_joinedChoice; }  ///< One of a few: buttons rather than a piece in a track
    bool choiceBar() const { return m_choiceBar; }
    bool outlines() const { return m_outlines; }
    bool fieldOutline() const { return m_fieldOutline; }
    bool trackOutline() const { return m_trackOutline; }
    bool markedStrong() const { return m_markedStrong; }  ///< Names and what is chosen are as heavy as headings

    /// The same style around another accent. How light each colour is stays as it is,
    /// so what could be read still can.
    Style withAccent(const QColor& accent) const;

    /// The same style for people who need strong contrast: outlines around everything, and
    /// text as dark or light as can be. @p colors: the system's own for that, if it has any.
    struct Contrast {
        QColor back, text, accent, accentInk, link;
        bool operator==(const Contrast& o) const
        {
            return back == o.back && text == o.text && accent == o.accent && accentInk == o.accentInk && link == o.link;
        }
    };
    Style withContrast(const Contrast& colors = {}) const;

    /// The colours and the font that the user has chosen for the whole desktop (Plasma's colour scheme)
    struct Scheme {
        QColor window, view, button, header, text, dim, accent, accentInk, negative;
        QString font;
        bool operator==(const Scheme& o) const
        {
            return window == o.window && view == o.view && button == o.button && header == o.header && text == o.text
                && dim == o.dim && accent == o.accent && accentInk == o.accentInk && negative == o.negative && font == o.font;
        }
    };
    /// The same style in these, if it is one that follows them ("systemColors"). A scheme is either light or
    /// dark; for the other one the style has its own. @p accent: another one than that of the scheme
    Style withScheme(const Scheme& scheme, const QColor& accent = {}) const;

    /// Names of the same icon among those that the system has for its apps, the best first.
    /// Empty if this style has pictures only.
    QStringList symbols(const QString& name, bool filled) const;

    /// The file of an icon, from the styles it is based on if it has none itself. Empty if
    /// there is none at all. @p filled: for what is chosen; not every style has such icons.
    QString iconFile(const QString& name, bool filled) const;

    /// How well one can be read on the other, from 1 to 21 (WCAG).
    static double contrast(const QColor& a, const QColor& b);

private:
    void read(const QJsonObject& from);
    void finish();

    QString m_id;
    QString m_name;
    QString m_problem;
    QStringList m_iconFolders;
    std::array<std::array<QColor, kRoles>, 2> m_colors;
    std::array<int, kCorners> m_corners{};
    std::array<std::array<QVector<Shadow>, 2>, 2> m_shadows;
    std::array<std::array<QStringList, 2>, 2> m_fonts;  ///< [strong][large]
    QHash<QString, std::array<QStringList, 2>> m_symbols;  ///< [filled]
    int m_fontSize = 15;
    int m_strongWeight = 600;
    int m_iconSize = 20;
    Knob m_knob = Knob::Full;
    bool m_joinedTabs = false;
    bool m_joinedChoice = false;
    bool m_choiceBar = false;
    bool m_outlines = false;
    bool m_fieldOutline = false;
    bool m_trackOutline = false;
    bool m_markedStrong = true;
    bool m_systemColors = false;
};
