#pragma once

// ============================================================================
// QuickTheme - `Theme` in QML: colours, corners, sizes and fonts of the style in use
// ============================================================================
// Everything the new UI draws with comes from here. It is ThemeManager in the form QML
// can read, with nothing decided here but a few sizes that no style may change.
// ============================================================================

#include "../../theme/ThemeManager.h"

#include <QColor>
#include <QFont>
#include <QObject>
#include <QStringList>

class QQmlEngine;

class QuickTheme final : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool dark READ dark NOTIFY changed)
    Q_PROPERTY(QString style READ style NOTIFY changed)
    Q_PROPERTY(QString look READ look WRITE setLook NOTIFY changed)

    Q_PROPERTY(QColor around READ around NOTIFY changed)
    Q_PROPERTY(QColor page READ page NOTIFY changed)
    Q_PROPERTY(QColor surface READ surface NOTIFY changed)
    Q_PROPERTY(QColor bar READ bar NOTIFY changed)
    Q_PROPERTY(QColor side READ side NOTIFY changed)
    Q_PROPERTY(QColor sunken READ sunken NOTIFY changed)
    Q_PROPERTY(QColor text READ text NOTIFY changed)
    Q_PROPERTY(QColor dim READ dim NOTIFY changed)
    Q_PROPERTY(QColor outline READ outline NOTIFY changed)
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentInk READ accentInk NOTIFY changed)
    Q_PROPERTY(QColor accentText READ accentText NOTIFY changed)
    Q_PROPERTY(QColor chosen READ chosen NOTIFY changed)
    Q_PROPERTY(QColor chosenInk READ chosenInk NOTIFY changed)
    Q_PROPERTY(QColor tabInk READ tabInk NOTIFY changed)
    Q_PROPERTY(QColor ring READ ring NOTIFY changed)
    Q_PROPERTY(QColor danger READ danger NOTIFY changed)
    Q_PROPERTY(QColor match READ match NOTIFY changed)        ///< On a scroll bar: what was found
    Q_PROPERTY(QColor noteMark READ noteMark NOTIFY changed)  ///< and a note

    /// Of marks on notebooks, from the first one on. The same in every style: they mean something to the user.
    Q_PROPERTY(QStringList marks READ marks CONSTANT)
    Q_PROPERTY(int radius READ radius NOTIFY changed)
    Q_PROPERTY(int trayRadius READ trayRadius NOTIFY changed)
    Q_PROPERTY(int sheetRadius READ sheetRadius NOTIFY changed)
    Q_PROPERTY(int buttonRadius READ buttonRadius NOTIFY changed)
    Q_PROPERTY(int fieldRadius READ fieldRadius NOTIFY changed)
    Q_PROPERTY(int itemRadius READ itemRadius NOTIFY changed)
    Q_PROPERTY(int chipRadius READ chipRadius NOTIFY changed)
    Q_PROPERTY(int tileRadius READ tileRadius NOTIFY changed)
    Q_PROPERTY(int trackRadius READ trackRadius NOTIFY changed)
    Q_PROPERTY(int tabRadius READ tabRadius NOTIFY changed)

    Q_PROPERTY(bool joinedTabs READ joinedTabs NOTIFY changed)
    Q_PROPERTY(bool joinedButtons READ joinedButtons NOTIFY changed)
    Q_PROPERTY(bool choiceBar READ choiceBar NOTIFY changed)
    Q_PROPERTY(bool outlined READ outlined NOTIFY changed)
    Q_PROPERTY(bool fieldOutlined READ fieldOutlined NOTIFY changed)
    Q_PROPERTY(bool trackOutlined READ trackOutlined NOTIFY changed)
    Q_PROPERTY(QString knob READ knob NOTIFY changed)

    Q_PROPERTY(int icon READ icon NOTIFY changed)      ///< Size of an icon
    Q_PROPERTY(int small READ small NOTIFY changed)    ///< Sizes of text
    Q_PROPERTY(int normal READ normal NOTIFY changed)
    Q_PROPERTY(int large READ large CONSTANT)
    Q_PROPERTY(int strong READ strong NOTIFY changed)  ///< Weight of headings
    Q_PROPERTY(int marked READ marked NOTIFY changed)  ///< Weight of names and what is chosen

    Q_PROPERTY(int target READ target NOTIFY changed)  ///< The smallest thing to tap or click
    Q_PROPERTY(int tight READ tight CONSTANT)          ///< Spaces
    Q_PROPERTY(int gap READ gap CONSTANT)
    Q_PROPERTY(int wide READ wide CONSTANT)
    Q_PROPERTY(int quick READ quick CONSTANT)          ///< How long things move, in ms
    Q_PROPERTY(int calm READ calm CONSTANT)

    /// In the addresses of pictures: another number when they look different.
    Q_PROPERTY(int number READ number NOTIFY changed)

public:
    explicit QuickTheme(QObject* parent = nullptr);

    /// The pictures: image://icon/<number>/<name>/<rrggbb>[/on], and
    /// image://cover/... (Covers).
    static void addPictures(QQmlEngine& engine);

    bool dark() const { return theme().isDark(); }
    QString style() const { return now().id(); }
    QString look() const;
    void setLook(const QString& look);

    QColor around() const { return color(Role::Around); }
    QColor page() const { return color(Role::Page); }
    QColor surface() const { return color(Role::Surface); }
    QColor bar() const { return color(Role::Bar); }
    QColor side() const { return color(Role::Side); }
    QColor sunken() const { return color(Role::Sunken); }
    QColor text() const { return color(Role::Text); }
    QColor dim() const { return color(Role::Dim); }
    QColor outline() const { return color(Role::Outline); }
    QColor accent() const { return color(Role::Accent); }
    QColor accentInk() const { return color(Role::AccentInk); }
    QColor accentText() const { return color(Role::AccentText); }
    QColor chosen() const { return color(Role::Chosen); }
    QColor chosenInk() const { return color(Role::ChosenInk); }
    QColor tabInk() const { return color(Role::TabInk); }
    QColor ring() const { return color(Role::Ring); }
    QColor danger() const { return color(Role::Danger); }
    QColor match() const { return dark() ? QColor(255, 176, 64) : QColor(226, 135, 10); }
    QColor noteMark() const { return dark() ? QColor(102, 187, 106) : QColor(56, 142, 60); }

    static QStringList marks()
    {
        return {QStringLiteral("#e5484d"), QStringLiteral("#f2791f"), QStringLiteral("#f5b800"), QStringLiteral("#3fa65a"),
                QStringLiteral("#2f86e0"), QStringLiteral("#8f55d6"), QStringLiteral("#8a9099")};
    }

    int radius() const { return now().corner(Corner::Surface); }
    int trayRadius() const { return now().corner(Corner::Tray); }
    int sheetRadius() const { return now().corner(Corner::Sheet); }
    int buttonRadius() const { return now().corner(Corner::Button); }
    int fieldRadius() const { return now().corner(Corner::Field); }
    int itemRadius() const { return now().corner(Corner::Item); }
    int chipRadius() const { return now().corner(Corner::Chip); }
    int tileRadius() const { return now().corner(Corner::Tile); }
    int trackRadius() const { return now().corner(Corner::Track); }
    int tabRadius() const { return now().corner(Corner::Tab); }

    bool joinedTabs() const { return now().joinedTabs(); }
    bool joinedButtons() const { return now().joinedChoice(); }
    bool choiceBar() const { return now().choiceBar(); }
    bool outlined() const { return now().outlines(); }
    bool fieldOutlined() const { return now().fieldOutline(); }
    bool trackOutlined() const { return now().trackOutline(); }
    QString knob() const;

    int icon() const { return now().iconSize(); }
    int small() const { return normal() - (normal() > 14 ? 2 : 1); }
    int normal() const { return now().fontSize(); }
    int large() const { return 20; }
    int strong() const { return now().strongWeight(); }
    int marked() const { return now().markedStrong() ? strong() : 400; }

    int target() const { return theme().isDense() ? 40 : 48; }
    int tight() const { return 4; }
    int gap() const { return 8; }
    int wide() const { return 16; }
    int quick() const { return 140; }
    int calm() const { return 240; }

    int number() const { return m_number; }

    /// The font for text of this size and weight. Asked again after changed().
    /// A whole font: QML's own `font.family` takes one name, and the platform's
    /// choice of Chinese, Japanese and Korean fonts would be lost.
    Q_INVOKABLE QFont font(int size, int weight) const;

    /// All styles, as maps with id and name, for whoever lets the user choose.
    Q_INVOKABLE QVariantList styles() const;
    Q_INVOKABLE void useStyle(const QString& id);

signals:
    void changed();

private:
    using Role = Style::Role;
    using Corner = Style::Corner;

    static ThemeManager& theme() { return ThemeManager::instance(); }
    static const Style& now() { return theme().style(); }
    static QColor color(Role role) { return now().color(role, theme().isDark()); }
    void findFonts();

    int m_number = 0;
    QStringList m_fonts[2][2];  ///< [strong][large], the first that has a character wins
};
