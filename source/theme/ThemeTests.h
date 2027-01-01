#pragma once

// ============================================================================
// ThemeTests - Styles, accents, light and dark
// ============================================================================
// Run with: speedynote --test-theme (debug-output builds)
//
// That windows look the same after a change of colours as when made with them is in
// AppWindowTests.
// ============================================================================

#include "Style.h"
#include "ThemeIcons.h"
#include "ThemeManager.h"
#include "../app/SettingsTests.h"
#include "../platform/PlatformServices.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QPalette>
#include <QSvgRenderer>

class ThemeTests : private AppTests
{
public:
    static bool runAllTests()
    {
        return run({
            {"the three styles", ownStyles},
            {"strong contrast", strong},
            {"symbols of the system", symbols},
            {"what a style leaves out", basedOn},
            {"strange styles", strange},
            {"another accent", accents},
            {"icons of all styles", icons},
            {"only shapes in icons", shapes},
            {"shadows", shadows},
            {"light, dark, as the system", looks},
            {"the system's accent", systemAccent},
            {"the desktop's colours", desktopColors},
        });
    }

private:
    using Role = Style::Role;
    using Look = ThemeManager::Look;

    /// Styles of the user, as long as it lives
    struct UserStyles {
        QTemporaryDir folder;
        UserStyles() { Style::setUserFolder(folder.path()); }
        ~UserStyles() { Style::setUserFolder(QString()); }
        void add(const QString& id, const QByteArray& json)
        {
            QDir(folder.path()).mkpath(id + QStringLiteral("/icons"));
            write(id + QStringLiteral("/style.json"), json);
        }
        void write(const QString& name, const QByteArray& content)
        {
            QFile file(folder.filePath(name));
            check(file.open(QIODevice::WriteOnly) && file.write(content) == content.size(), "writing a style");
        }
    };

    static void ownStyles()
    {
        const UserStyles none;
#if !defined(Q_OS_MACOS) && !defined(Q_OS_IOS)
        check(Style::available() == QStringList({"adwaita", "material", "winui", "plasma"}), "four of them");
#endif
        for (const QString& id : all()) {
            const Style style = Style::load(id);
            check(style.id() == id && !style.name().isEmpty() && style.problem().isEmpty(), "it can be read");
            check(!style.fonts(false, false).isEmpty(), "it has fonts");
            for (const bool dark : {false, true}) {
                const auto on = [&](Role what, Role behind) {
                    return Style::contrast(style.color(what, dark), style.color(behind, dark));
                };
                check((style.color(Role::Page, dark).lightness() < 128) == dark, "dark is dark");
                check(on(Role::Text, Role::Surface) >= 7 && on(Role::Text, Role::Page) >= 7
                          && on(Role::Text, Role::Bar) >= 7 && on(Role::Text, Role::Sunken) >= 7, "text can be read");
                check(on(Role::Dim, Role::Surface) >= 4.5 && on(Role::Dim, Role::Bar) >= 4.3, "dim text, too");
                check(on(Role::AccentText, Role::Surface) >= 4.5 && on(Role::Danger, Role::Surface) >= 4.5
                          && on(Role::ChosenInk, Role::Chosen) >= 4.5 && on(Role::TabInk, Role::Chosen) >= 4.5,
                      "and what is chosen");
                check(!style.shadow(false, dark).isEmpty() && !style.shadow(true, dark).isEmpty(), "shadows");
            }
        }
        const Style windows = Style::load(QStringLiteral("winui"));
        check(windows.fonts(true, false).first().contains(QLatin1String("Semibold"))
                  && windows.fonts(true, true).first().contains(QLatin1String("Display"))
                  && windows.fonts(true, true).contains(QStringLiteral("Segoe UI")), "a family for each weight");
        check(Style::load(QString()).id() == Style::usual(), "the platform's own");
    }

    /// Also those of other systems
    static QStringList all() { return {"adwaita", "material", "winui", "plasma", "apple"}; }

    /// Strong contrast, in every style
    static void strong()
    {
        const UserStyles none;
        const Style::Contrast night{QColor(0x20, 0x20, 0x20), Qt::white, QColor(0x8e, 0xe3, 0xf0), Qt::black, QColor(0x75, 0xe9, 0xfc)};
        for (const QString& id : all()) {
            for (const Style& style : {Style::load(id).withContrast(), Style::load(id).withContrast(night),
                                       Style::load(id).withAccent(QColor(0x30, 0x20, 0x90)).withContrast()}) {
                check(style.outlines() && style.fieldOutline() && style.trackOutline(), "everything has an outline");
                for (const bool dark : {false, true}) {
                    const auto on = [&](Role what, Role behind) {
                        return Style::contrast(style.color(what, dark), style.color(behind, dark));
                    };
                    bool all = on(Role::AccentInk, Role::Accent) >= 6.9 && on(Role::ChosenInk, Role::Chosen) >= 6.9
                        && on(Role::TabInk, Role::Chosen) >= 6.9 && on(Role::Accent, Role::Surface) >= 6.9;
                    for (const Role behind : {Role::Page, Role::Surface, Role::Bar, Role::Side, Role::Sunken}) {
                        for (const Role what : {Role::Text, Role::Dim, Role::Outline, Role::AccentText, Role::Danger}) {
                            all = all && on(what, behind) >= 6.9;
                        }
                    }
                    check(all, qPrintable(QStringLiteral("%1 can be read").arg(id)));
                }
            }
        }
        check(Style::load(QStringLiteral("winui")).withContrast(night).color(Role::Surface, true) == night.back, "the system's colours");

        struct Contrasts : PlatformServices {
            Contrast now;
            Contrast contrast() const override { return now; }
        } system;
        const SettingsFile file;
        ThemeManager& theme = ThemeManager::instance();
        PlatformServices::replace(&system);
        ThemeManager::setLook(Look::Light);
        check(!theme.isStrong() && !theme.isDark(), "not wanted");
        system.now = {night.back, night.text, night.accent, night.accentInk, night.link};
        ThemeManager::setLook(Look::System);
        check(theme.isStrong() && theme.isDark() && theme.style().color(Role::Page, true) == night.back, "it is, and dark");
        ThemeManager::setLook(Look::Light);
        check(theme.isDark(), "whatever was chosen here");
        system.clearLook();
        PlatformServices::replace(nullptr);
        ThemeManager::setLook(Look::System);
        check(!theme.isStrong(), "as before");
        Settings::remove(Option::look);
    }

    static void symbols()
    {
        UserStyles user;
        user.add(QStringLiteral("mine"), R"({"symbols": {"pen": "a|b", "eye": ["c", "d|e"], "cut": 5, "add": []}})");
        const Style mine = Style::load(QStringLiteral("mine"));
        const QString pen = QStringLiteral("pen"), eye = QStringLiteral("eye");
        check(mine.symbols(pen, false) == QStringList({"a", "b"}) && mine.symbols(pen, true) == QStringList({"a", "b"}), "several to try");
        check(mine.symbols(eye, false) == QStringList{"c"} && mine.symbols(eye, true) == QStringList({"d", "e"}), "a filled one");
        check(mine.symbols(QStringLiteral("cut"), false).isEmpty() && mine.symbols(QStringLiteral("add"), true).isEmpty()
                  && mine.symbols(QStringLiteral("gone"), true).isEmpty(), "none");
        const Style apple = Style::load(QStringLiteral("apple"));
        for (QDirIterator it(QStringLiteral(":/themes/adwaita/icons")); it.hasNext();) {
            const QString name = QFileInfo(it.next()).completeBaseName();
            const QStringList wanted = apple.symbols(name, false);
            check(!wanted.isEmpty() && !wanted.join(QChar()).contains(QLatin1String("pencil.tip")),
                  qPrintable(QStringLiteral("a symbol for %1").arg(name)));  // Apple keeps the pen's tip for PencilKit
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
            for (const bool filled : {false, true}) {
                QImage drawn;
                for (const QString& symbol : apple.symbols(name, filled)) {
                    drawn = drawn.isNull() ? PlatformServices::instance().symbol(symbol, Qt::red, 48) : drawn;
                }
                int red = 0, other = 0;
                for (int y = 0; y < drawn.height(); ++y) {
                    for (int x = 0; x < drawn.width(); ++x) {
                        const QColor c = drawn.pixelColor(x, y);
                        if (c.alpha() > 100) (c.red() > 200 && c.green() + c.blue() < 120 ? red : other)++;
                    }
                }
                check(red > 40 && other == 0, qPrintable(QStringLiteral("the system draws %1").arg(name)));
            }
#endif
        }
        check(PlatformServices::instance().symbol(QStringLiteral("no.such.symbol"), Qt::red, 20).isNull(), "or none");
    }

    static void basedOn()
    {
        UserStyles user;
        user.add(QStringLiteral("red"), R"({"format": 1, "name": "Red", "basedOn": "winui",
            "colors": {"light": {"accent": "#ff0000"}}, "corners": {"tray": 3}})");
        user.add(QStringLiteral("serif"), R"({"name": "Serif", "basedOn": "red", "font": ["Noto Serif"]})");
        const Style windows = Style::load(QStringLiteral("winui"));
        const Style red = Style::load(QStringLiteral("red"));
        check(Style::available().contains(QStringLiteral("red")), "it is there");
        check(red.name() == QLatin1String("Red") && red.color(Role::Accent, false) == QColor(255, 0, 0)
                  && red.corner(Style::Corner::Tray) == 3, "its own values");
        check(red.color(Role::Accent, true) == windows.color(Role::Accent, true)
                  && red.corner(Style::Corner::Tile) == windows.corner(Style::Corner::Tile) && red.joinedTabs()
                  && red.fonts(true, false) == windows.fonts(true, false), "the rest is as below");
        const Style serif = Style::load(QStringLiteral("serif"));
        check(serif.color(Role::Accent, false) == QColor(255, 0, 0), "two steps");
        check(serif.fonts(true, true) == QStringList{QStringLiteral("Noto Serif")},
              "no semibold of a font that isn't used");
        user.write(QStringLiteral("red/icons/pen.svg"), "<svg/>");
        check(Style::load(QStringLiteral("serif")).iconFile(QStringLiteral("pen"), true)
                  == user.folder.filePath(QStringLiteral("red/icons/pen.svg")), "icons come from below, too");
        check(serif.iconFile(QStringLiteral("undo"), false) == windows.iconFile(QStringLiteral("undo"), false),
              "down to the app's");
    }

    static void strange()
    {
        UserStyles user;
        user.add(QStringLiteral("a"), R"({"basedOn": "b", "fontSize": 500, "iconSize": -3, "strong": "very",
            "corners": {"tray": 1e99, "tab": -5, "tile": [1]}, "font": "Arial",
            "colors": {"dark": {"text": "red", "page": "#12345", "bar": 7}, "light": 3},
            "shadows": {"light": {"low": [[1,2,3,4],[5,900,7,800],[1],[2],[3]], "high": 9}},
            "looks": {"tabs": 5, "knob": "square", "outlines": "yes"}})");
        user.add(QStringLiteral("b"), R"({"basedOn": "a"})");
        user.add(QStringLiteral("broken"), "{\n \"name\": \"x\",\n oh }");
        user.add(QStringLiteral("empty"), "{}");
        user.add(QStringLiteral("winui"), R"({"name": "Not the real one"})");
        user.add(QStringLiteral("Big Name"), "{}");
        const Style base = Style::load(QStringLiteral("adwaita"));
        const Style a = Style::load(QStringLiteral("a"));
        check(a.fontSize() == 18 && a.iconSize() == 16 && a.strongWeight() == base.strongWeight(), "numbers in limits");
        check(a.corner(Style::Corner::Tray) == 40 && a.corner(Style::Corner::Tab) == 0
                  && a.corner(Style::Corner::Tile) == base.corner(Style::Corner::Tile), "corners in limits");
        check(a.color(Role::Text, true) == base.color(Role::Text, true)
                  && a.color(Role::Page, true) == base.color(Role::Page, true), "only real colours");
        check(a.shadow(false, false).size() == 3 && a.shadow(false, false)[1] == Style::Shadow{5, 40, 7, 100}
                  && a.shadow(true, false) == base.shadow(true, false), "shadows in limits");
        check(a.fonts(false, false) == base.fonts(false, false) && a.knob() == Style::Knob::Full && !a.joinedTabs(),
              "looks that there are");
        const Style broken = Style::load(QStringLiteral("broken"));
        check(broken.id() == Style::usual() && broken.problem().contains(QLatin1String("line 3")), "says where it is broken");
        check(Style::load(QStringLiteral("../adwaita")).id() == Style::usual()
                  && !Style::load(QStringLiteral("gone")).problem().isEmpty(), "there always is one");
        check(Style::load(QStringLiteral("winui")).name() == QLatin1String("WinUI 3"), "the app's own stay");
        check(!Style::available().contains(QStringLiteral("Big Name")), "names of folders");
        check(base.iconFile(QStringLiteral("../style"), false).isEmpty(), "icons are only looked for among icons");
    }

    static void accents()
    {
        const UserStyles none;
        for (const QString& id : all()) {
            const Style plain = Style::load(id);
            check(plain.withAccent(QColor()).color(Role::Accent, false) == plain.color(Role::Accent, false), "none");
            for (const bool dark : {false, true}) {
                const QColor own = plain.color(Role::Accent, dark);
                const QColor same = plain.withAccent(own).color(Role::Accent, dark);
                check(qAbs(same.red() - own.red()) < 4 && qAbs(same.green() - own.green()) < 4
                          && qAbs(same.blue() - own.blue()) < 4, "its own changes nothing");
            }
            for (int hue = 0; hue < 360; hue += 15) {
                for (const QColor& accent : {QColor::fromHsv(hue, 255, 255), QColor::fromHsv(hue, 120, 90),
                                             QColor::fromHsv(hue, 30, 250), QColor(Qt::black), QColor(Qt::white)}) {
                    const Style style = plain.withAccent(accent);
                    for (const bool dark : {false, true}) {
                        const auto still = [&](Role what, Role behind) {
                            const double before = Style::contrast(plain.color(what, dark), plain.color(behind, dark));
                            const double now = Style::contrast(style.color(what, dark), style.color(behind, dark));
                            return now >= qMin(before * 0.93, 6.8);
                        };
                        if (!still(Role::AccentInk, Role::Accent) || !still(Role::AccentText, Role::Surface)
                            || !still(Role::ChosenInk, Role::Chosen) || !still(Role::TabInk, Role::Chosen)
                            || !still(Role::Text, Role::Surface) || !still(Role::Dim, Role::Surface)) {
                            check(false, qPrintable(QStringLiteral("%1 with %2 can be read").arg(id, accent.name())));
                        }
                        check(style.color(Role::Danger, dark) == plain.color(Role::Danger, dark), "danger stays");
                    }
                }
            }
        }
        const Style green = Style::load(QStringLiteral("material")).withAccent(QColor(0x20, 0xa0, 0x40));
        const QColor chosen = green.color(Role::Chosen, false), accent = green.color(Role::Accent, false);
        check(chosen.green() > chosen.red() && chosen.green() > chosen.blue() && accent.green() > accent.blue(),
              "all that has the accent in it goes along");
        const Style gray = Style::load(QStringLiteral("winui")).withAccent(QColor(0x20, 0xa0, 0x40));
        check(gray.color(Role::Surface, false) == QColor(0xfc, 0xfc, 0xfc), "greys stay grey");
    }

    static void icons()
    {
        const UserStyles none;
        QStringList names;
        for (QDirIterator it(QStringLiteral(":/themes/adwaita/icons")); it.hasNext();) {
            names += QFileInfo(it.next()).completeBaseName();
        }
        check(names.size() > 40, "there are icons");
        for (const QString& id : Style::available()) {
            const Style style = Style::load(id);
            for (const QString& name : std::as_const(names)) {
                for (const bool filled : {false, true}) {
                    const QImage icon = ThemeIcons::draw(style.iconFile(name, filled), Qt::red, 48);
                    int red = 0, other = 0;
                    for (int y = 0; y < icon.height(); ++y) {
                        for (int x = 0; x < icon.width(); ++x) {
                            const QColor c = icon.pixelColor(x, y);
                            if (c.alpha() > 60) (c.red() > 245 && c.green() + c.blue() < 12 ? red : other)++;
                        }
                    }
                    if (red < 40 || other > 0) {
                        check(false, qPrintable(QStringLiteral("%1/%2 is drawn in one colour").arg(id, name)));
                    }
                }
            }
        }
        // Nothing of the app's own icons is lost on the way
        for (QDirIterator it(QStringLiteral(":/themes"), {QStringLiteral("*.svg")}, QDir::Files,
                             QDirIterator::Subdirectories); it.hasNext();) {
            QFile file(it.next());
            check(file.open(QIODevice::ReadOnly), "an icon");
            const QByteArray svg = file.readAll();
            QImage as(64, 64, QImage::Format_ARGB32_Premultiplied), is = as;
            as.fill(Qt::transparent);
            is.fill(Qt::transparent);
            QPainter a(&as), b(&is);
            QSvgRenderer(svg).render(&a);
            QSvgRenderer(ThemeIcons::shapes(svg, QColor(0x23, 0x26, 0x29))).render(&b);
            a.end();
            b.end();
            if (as != is) check(false, qPrintable(file.fileName()));
        }
    }

    static void shapes()
    {
        const QByteArray svg = R"svg(<?xml version="1.0"?><svg xmlns="http://www.w3.org/2000/svg"
            xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="0 0 10 10" onload="x()">
            <style>path { fill: url(file:///etc/passwd) }</style>
            <image xlink:href="/etc/passwd" width="10" height="10"/><script>x</script>
            <g fill="url(#a)" stroke="currentColor"><path d="M0 0h10v10z" style="fill:red" fill="#232629"/></g>
            <use xlink:href="other.svg#a"/><text>hello</text></svg>)svg";
        const QByteArray clean = ThemeIcons::shapes(svg, QColor(1, 2, 3));
        for (const char* gone : {"passwd", "image", "style", "script", "use", "url", "href", "hello", "onload"}) {
            check(!clean.contains(gone), gone);
        }
        check(clean.contains("M0 0h10v10z") && clean.count("#010203") == 2, "the shapes are there");
        check(ThemeIcons::shapes("<!DOCTYPE svg [<!ENTITY a \"b\">]><svg/>", Qt::red).isEmpty(), "no entities");
        check(ThemeIcons::shapes("<html/>", Qt::red).isEmpty() && ThemeIcons::shapes("<svg><g>", Qt::red).isEmpty()
                  && ThemeIcons::shapes({}, Qt::red).isEmpty(), "no broken files");
        check(ThemeIcons::shapes("<svg>" + QByteArray("<g>").repeated(50) + QByteArray("</g>").repeated(50) + "</svg>",
                                 Qt::red).isEmpty(), "not too deep");
        check(ThemeIcons::shapes("<svg>" + QByteArray("<g/>").repeated(5000) + "</svg>", Qt::red).isEmpty(),
              "not too many");
        check(ThemeIcons::draw(QStringLiteral("/nowhere.svg"), Qt::red, 20).isNull(), "no file");
    }

    static void shadows()
    {
        const QVector<Style::Shadow> layers{{2, 14, 3, 40}};
        const QImage one = ThemeIcons::shadow(layers, 15, 1.0), two = ThemeIcons::shadow(layers, 15, 2.0);
        const int side = 2 * (ThemeIcons::kShadowRoom + 15) + 4;
        check(one.width() == side && two.width() == 2 * side, "its size");
        check(one.pixelColor(0, side / 2).alpha() == 0 && one.pixelColor(side / 2, 0).alpha() == 0, "nothing at the edge");
        const int middle = one.pixelColor(side / 2, side / 2).alpha();
        check(qAbs(middle - 102) <= 2, "full in the middle");
        const int below = one.pixelColor(side / 2, side - ThemeIcons::kShadowRoom + 2).alpha();
        const int above = one.pixelColor(side / 2, ThemeIcons::kShadowRoom - 3).alpha();
        check(below > above && above > 0, "it falls down");
        check(ThemeIcons::shadow({}, 8, 1.5).pixelColor(30, 30).alpha() == 0, "none");
    }

    static void looks()
    {
        const SettingsFile file;
        ThemeManager& theme = ThemeManager::instance();
        int changes = 0;
        const auto counting = QObject::connect(&theme, &ThemeManager::changed, [&changes] { ++changes; });
        const bool system = theme.isDark();
        for (const Look look : {Look::Dark, Look::Light, Look::Dark, Look::System}) {
            const bool before = theme.isDark();
            changes = 0;
            ThemeManager::setLook(look);
            const bool wanted = look == Look::System ? system : look == Look::Dark;
            check(theme.look() == look && theme.isDark() == wanted, "it is as wanted");
            check(PlatformServices::isPaletteDark() == wanted, "the widgets, too");
            check(before == wanted ? changes == 0 : changes == 1, "said once");
        }
        changes = 0;
        Settings::set(Option::style, QStringLiteral("winui"));
        check(theme.style().id() == QLatin1String("winui") && changes == 1, "another style");
        Settings::set(Option::controlSize, QStringLiteral("dense"));
        check(theme.isDense(), "small things");
        Settings::set(Option::controlSize, QStringLiteral("touch"));
        check(!theme.isDense() && changes >= 2, "large things");
        for (const auto& setting : {Option::style, Option::controlSize, Option::look}) {
            Settings::remove(setting);
        }
        check(theme.style().id() == Style::usual(), "back to the platform's");
        QObject::disconnect(counting);
    }

    struct Colourful : PlatformServices {
        QColor chosen;
        QColor accent() const override { return chosen; }
    };

    /// Plasma's colour schemes
    static void desktopColors()
    {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_HARMONY)
        const QByteArray desktop = qgetenv("XDG_CURRENT_DESKTOP");
        const std::pair<const char*, const char*> desktops[] = {{"KDE", "plasma"}, {"ubuntu:kde", "plasma"}, {"GNOME", "adwaita"}, {"sway", "adwaita"}, {"", "adwaita"}};
        for (const auto& [name, style] : desktops) {
            qputenv("XDG_CURRENT_DESKTOP", name);
            check(Style::usual() == QLatin1String(style) && Style::load(QString()).id() == Style::usual(), name);
        }
        desktop.isNull() ? qunsetenv("XDG_CURRENT_DESKTOP") : qputenv("XDG_CURRENT_DESKTOP", desktop);
#endif
        UserStyles user;
        const Style plain = Style::load(QStringLiteral("plasma"));
        const QColor blue(61, 174, 233), red(218, 68, 83);
        const Style::Scheme light{{239, 240, 241}, {255, 255, 255}, {252, 252, 252}, {222, 224, 226}, {35, 38, 41}, {112, 125, 138}, blue, {255, 255, 255}, red, {}};
        const Style::Scheme dark{{32, 35, 38}, {20, 22, 24}, {41, 44, 48}, {41, 44, 48}, {252, 252, 252}, {161, 169, 177}, blue, {252, 252, 252}, red, {}};
        for (const Style::Scheme& breeze : {light, dark}) {
            // The style's own are Breeze's, for when nobody says what the scheme is
            const bool isDark = breeze.window.lightness() < 128;
            const Style with = plain.withScheme(breeze);
            for (int i = 0; i < Style::kRoles; ++i) {
                const QColor a = plain.color(Role(i), isDark), b = with.color(Role(i), isDark);
                const int apart = qMax(qAbs(a.red() - b.red()), qMax(qAbs(a.green() - b.green()), qAbs(a.blue() - b.blue())));
                check(apart <= 40, qPrintable(QStringLiteral("like Breeze: %1, %2 and %3").arg(i).arg(a.name(), b.name())));
                check(plain.color(Role(i), !isDark) == with.color(Role(i), !isDark), "the other look stays");
            }
            check(with.color(Role::Side, isDark) == breeze.window && with.color(Role::Accent, isDark) == blue, "exactly those colours");
        }
        // Strange ones can still be read
        const Style::Scheme odd[] = {
            {{253, 246, 227}, {238, 232, 213}, {238, 232, 213}, {}, {101, 123, 131}, {147, 161, 161}, {181, 137, 0}, {253, 246, 227}, {220, 50, 47}, {}},  // Solarized
            {{46, 52, 64}, {}, {}, {}, {216, 222, 233}, {}, {136, 192, 208}, {216, 222, 233}, {191, 97, 106}, {}},                                         // Nord
            {{128, 128, 128}, {}, {}, {}, {120, 120, 120}, {}, {130, 130, 130}, {}, {}, {}}, {{255, 255, 0}, {}, {}, {}, {255, 255, 255}, {}, {}, {}, {}, {}}};
        for (const Style::Scheme& scheme : odd) {
            const bool isDark = scheme.window.lightness() < 128;
            const Style with = plain.withScheme(scheme);
            const auto on = [&](Role what, Role behind) { return Style::contrast(with.color(what, isDark), with.color(behind, isDark)); };
            check(on(Role::Text, Role::Surface) >= 4.4 && on(Role::Dim, Role::Surface) >= 4.4 && on(Role::AccentText, Role::Surface) >= 4.4
                      && on(Role::TabInk, Role::Chosen) >= 4.4 && on(Role::AccentInk, Role::Accent) >= 2.3, qPrintable(scheme.window.name()));
        }
        check(plain.withScheme(light, QColor(0x10, 0xa0, 0x10)).color(Role::Accent, false) == QColor(0x10, 0xa0, 0x10), "the user's accent comes first");
        check(plain.withScheme({}).color(Role::Page, false) == plain.color(Role::Page, false), "no scheme");
        Style::Scheme font = light;
        font.font = QStringLiteral("Inter");
        check(plain.withScheme(font).fonts(true, false).first() == QLatin1String("Inter"), "the font, too");
        const Style adwaita = Style::load(QStringLiteral("adwaita"));
        check(adwaita.withScheme(dark).color(Role::Page, true) == adwaita.color(Role::Page, true), "others have their own");
        user.add(QStringLiteral("mine"), R"({"basedOn": "plasma", "colors": {"light": {"page": "#fffff0"}}})");
        user.add(QStringLiteral("round"), R"({"basedOn": "plasma", "corners": {"tray": 20}})");
        check(Style::load(QStringLiteral("mine")).withScheme(light).color(Role::Page, false) == QColor(0xff, 0xff, 0xf0), "one's own colours stay");
        check(Style::load(QStringLiteral("round")).withScheme(light).color(Role::Bar, false) == light.header, "without any they come from the desktop");

        struct Desktop : PlatformServices {
            Scheme now;
            Scheme scheme() const override { return now; }
        } system;
        const SettingsFile file;
        ThemeManager& theme = ThemeManager::instance();
        PlatformServices::replace(&system);
        Settings::set(Option::style, QStringLiteral("plasma"));
        ThemeManager::setLook(Look::Light);
        int changes = 0;
        const auto counting = QObject::connect(&theme, &ThemeManager::changed, [&changes] { ++changes; });
        system.now.window = QColor(250, 240, 230);
        system.now.text = Qt::black;
        theme.refresh();
        theme.refresh();
        check(changes == 1 && theme.style().color(Role::Side, false) == system.now.window, "another scheme is there at once");
        QObject::disconnect(counting);
        PlatformServices::replace(nullptr);
        Settings::remove(Option::style);
        Settings::remove(Option::look);
    }

    static void systemAccent()
    {
        const SettingsFile file;
        ThemeManager& theme = ThemeManager::instance();
        const QColor before = theme.style().color(Role::Accent, false);  // maybe of this computer's system
        const QColor plain = Style::load(QString()).color(Role::Accent, false);
        Colourful system;
        PlatformServices::replace(&system);
        theme.readStyleAgain();
        check(theme.style().color(Role::Accent, false) == plain, "none: the style's");
        system.chosen = QColor(200, 30, 30);
        theme.readStyleAgain();
        const QColor red = theme.style().color(Role::Accent, false);
        check(red.red() > red.blue() + 60, "the system's");
        Settings::set(Option::customAccentColor, QStringLiteral("#10a010"));
        Settings::set(Option::useCustomAccentColor, true);
        const QColor green = theme.style().color(Role::Accent, false);
        check(green.green() > green.red() + 60, "the user's comes first");
        PlatformServices::replace(nullptr);
        Settings::remove(Option::useCustomAccentColor);
        Settings::remove(Option::customAccentColor);
        check(theme.style().color(Role::Accent, false) == before, "as before");
    }
};
