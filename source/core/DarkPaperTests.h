#pragma once

// ============================================================================
// DarkPaperTests - how pages look in the dark (beta1 8.3)
// ============================================================================
// Run with: speedynote --test-dark-paper (debug-output builds)
//
// Whole pages are in ViewportGoldenTests ("darkened_..."), on both canvases.
// ============================================================================

#include "DarkPaper.h"
#include "Document.h"
#include "Page.h"
#include "../app/Notebooks.h"
#include "../app/Settings.h"
#include "../app/ToolState.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"
#include "../theme/ThemeManager.h"

#include <QImage>
#include <QPainter>

#include <cmath>
#include <cstdio>

class DarkPaperTests {
public:
    static bool runAllTests()
    {
        printf("\n=== Dark paper ===\n");
        s_ok = true;
        colors();
        paper();
        pages();
        inkFromBefore();
        objects();
        pens();
        notebooks();
        printf("%s\n", s_ok ? "=== Dark paper: PASSED ===" : "=== Dark paper: FAILED ===");
        return s_ok;
    }

private:
    static inline bool s_ok = true;
    static void check(bool ok, const char* what)
    {
        printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
        s_ok = s_ok && ok;
    }

    static qreal bright(const QColor& c) { return 0.299 * c.redF() + 0.587 * c.greenF() + 0.114 * c.blueF(); }
    /// As it is with WCAG
    static qreal contrast(const QColor& a, const QColor& b)
    {
        const auto light = [](const QColor& c) {
            const auto part = [](qreal v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * part(c.redF()) + 0.7152 * part(c.greenF()) + 0.0722 * part(c.blueF()) + 0.05;
        };
        return std::max(light(a), light(b)) / std::min(light(a), light(b));
    }

    static void colors()
    {
        bool same = true, hue = true, inside = true;
        for (int r = 0; r < 256; r += 5) {
            for (int g = 0; g < 256; g += 5) {
                for (int b = 0; b < 256; b += 5) {
                    const QColor c(r, g, b), t = DarkPaper::turned(c);
                    same = same && t.isValid() && DarkPaper::turned(t) == c;
                    inside = inside && std::abs(c.lightnessF() + t.lightnessF() - 1.0) < 0.01;
                    const int off = std::abs(c.hslHue() - t.hslHue());
                    hue = hue && (c.hslHue() < 0 ? t.hslHue() < 0 : std::min(off, 360 - off) <= 1);
                }
            }
        }
        check(same, "turned twice every colour is the same again, to the last bit");
        check(inside && hue, "another lightness, the same hue");
        check(DarkPaper::turned(Qt::black) == QColor(Qt::white) && DarkPaper::turned(QColor(0xee, 0xee, 0)) == QColor(0xff, 0xff, 0x11)
                  && DarkPaper::turned(Qt::red) == QColor(Qt::red), "black is white, red stays red");
        check(!DarkPaper::turned(QColor()).isValid() && DarkPaper::turned(QColor(1, 2, 3, 40)).alpha() == 40, "no colour, and see-through ones");
        const QColor marker(255, 255, 0, 128), shown = DarkPaper::ink(marker);
        check(shown.rgb() == marker.rgb() && shown.alpha() < 90 && shown.alpha() > 60 && DarkPaper::ink(QColor(0, 0, 80, 128)).alpha() >= 100, "markers keep their colour, and are thinner if it is bright");
        const auto over = [](const QColor& top, const QColor& below) {
            const qreal a = top.alphaF();
            const auto mix = [a](qreal t, qreal b) { return a * t + (1 - a) * b; };
            return QColor::fromRgbF(mix(top.redF(), below.redF()), mix(top.greenF(), below.greenF()), mix(top.blueF(), below.blueF()));
        };
        const QColor dark = DarkPaper::paper(Qt::white);
        check(contrast(over(shown, dark), over(shown, Qt::white)) > 4.5, "and white text can be read below them");
        check(contrast(over(shown, dark), dark) > 1.5, "while they can be seen");
    }

    static void paper()
    {
        for (const char* name : {"#ffffff", "#fdf8ea", "#eef4ea", "#e0f0ff", "#808080", "#ffd0d0"}) {
            const QColor light(QString::fromLatin1(name)), dark = DarkPaper::paper(light);
            const int off = std::abs(light.hslHue() - dark.hslHue());
            check(dark.lightness() < 100 && contrast(dark, Qt::white) > 6
                      && (light.hslHue() < 0 || std::min(off, 360 - off) < 12)
                      && std::max({dark.red(), dark.green(), dark.blue()}) - std::min({dark.red(), dark.green(), dark.blue()})
                             <= std::max({light.red(), light.green(), light.blue()}) - std::min({light.red(), light.green(), light.blue()}) + 1,
                  name);
        }
        check(DarkPaper::paper(QColor(0x2b, 0x2b, 0x2b)) == QColor(0x2b, 0x2b, 0x2b), "dark paper is as it is");
        const QColor lines = DarkPaper::lines(QColor(0xc8, 0xc8, 0xc8)), white = DarkPaper::paper(Qt::white);
        check(contrast(lines, white) > 1.3 && contrast(lines, white) < 2.2, "lines can be seen, and are in nobody's way");
    }

    static void pages()
    {
        const DarkMode all{true, true}, onlyPaper{true, false}, light;
        Page page;
        check(PaperLook::of(page, all) == PaperLook{true, true} && PaperLook::of(page, light) == PaperLook{}, "light paper");
        page.backgroundColor = QColor(0x2b, 0x2b, 0x2b);
        check(PaperLook::of(page, all) == PaperLook{true, false} && PaperLook::of(page, light) == PaperLook{true, false}, "dark paper");
        page.backgroundType = Page::BackgroundType::PDF;
        check(PaperLook::of(page, all) == PaperLook{true, true} && PaperLook::of(page, onlyPaper) == PaperLook{} && PaperLook::of(page, light) == PaperLook{},
              "a page of a PDF, whatever colour its paper has");
        page.backgroundType = Page::BackgroundType::Custom;
        page.customBackground = QPixmap(8, 8);
        check(PaperLook::of(page, all) == PaperLook{}, "a picture");
        const PaperLook turned{true, true}, plain{true, false};
        check(turned.stored(Qt::white) == QColor(Qt::black) && turned.ink(turned.stored(QColor(0xee, 0xee, 0))) == QColor(0xee, 0xee, 0)
                  && plain.stored(Qt::white) == QColor(Qt::white), "what is picked is what is seen");
    }

    static VectorStroke stroke(const QColor& color)
    {
        VectorStroke s;
        s.color = color;
        s.baseThickness = 4;
        s.points = {{QPointF(10, 10), 1.0}, {QPointF(80, 80), 1.0}};
        s.updateBoundingBox();
        return s;
    }

    /// Ink on PDFs from older versions was chosen for the darkened page.
    static void inkFromBefore()
    {
        const auto again = [](const QList<QColor>& ink, Page::BackgroundType type, bool known) {
            Page page;
            page.backgroundType = type;
            for (const QColor& color : ink) {
                page.activeLayer()->addStroke(stroke(color));
            }
            QJsonObject json = page.toJson();
            if (!known) {
                json.remove(QStringLiteral("inkForDark"));
            }
            return Page::fromJson(json);
        };
        using Type = Page::BackgroundType;
        const DarkMode all{true, true};
        const QColor pink(0xff, 0xaa, 0xaa, 128);
        check(PaperLook::of(*again({Qt::white, QColor(0x66, 0xcc, 0xff), Qt::red}, Type::PDF, false), all) == PaperLook{true, false}, "light ink stays light");
        check(PaperLook::of(*again({Qt::black, Qt::blue, Qt::white}, Type::PDF, false), all) == PaperLook{true, true}, "dark ink is turned");
        check(PaperLook::of(*again({pink, pink}, Type::PDF, false), all) == PaperLook{true, true}, "markers say nothing");
        check(PaperLook::of(*again({Qt::white, Qt::white}, Type::Grid, false), all) == PaperLook{true, true}, "on a PDF only");
        const auto now = again({Qt::white, Qt::white}, Type::PDF, true);
        check(!now->inkForDark && PaperLook::of(*now, all) == PaperLook{true, true}, "not what this version has written");
        const auto old = again({Qt::white}, Type::PDF, false);
        old->activeLayer()->addStroke(stroke(Qt::black));
        old->activeLayer()->addStroke(stroke(Qt::black));
        check(Page::fromJson(old->toJson())->inkForDark, "and it stays decided, whatever is written on it");
        check(!Page().toJson().contains(QStringLiteral("inkForDark")), "other pages don't mention it");
    }

    static void objects()
    {
        TextBoxObject box;
        box.text = QStringLiteral("Dark");
        box.fontColor = Qt::black;
        box.backgroundColor = QColor(255, 255, 255, 180);
        box.position = QPointF(40, 50);
        box.size = QSizeF(200, 40);
        const auto& shown = static_cast<const TextBoxObject&>(box.shown(true));
        check(&shown != &box && shown.fontColor == QColor(Qt::white) && shown.backgroundColor.rgb() == DarkPaper::paper(Qt::white).rgb() && shown.backgroundColor.alpha() == 180
                  && box.fontColor == QColor(Qt::black) && &box.shown(false) == &box, "text is turned, but only shown so");
        const InsertedObject* first = &box.shown(true);
        box.position = QPointF(90, 90);
        const InsertedObject* moved = &box.shown(true);
        check(first == moved && moved->position == box.position, "moving it makes nothing new");
        box.text = QStringLiteral("Darker");
        check(static_cast<const TextBoxObject&>(box.shown(true)).text == box.text, "changing it does");
        box.turnInk();
        box.turnInk();
        check(box.fontColor == QColor(Qt::black) && box.backgroundColor == QColor(255, 255, 255, 180), "there and back");

        LinkObject link;
        link.region.style = HighlightRegion::Style::Cover;
        link.region.color = QColor(255, 255, 0, 128);
        check(&link.shown(true) == &link, "a sign alone is as it is");
        link.region.rects = {QRectF(0, 0, 100, 20)};
        check(static_cast<const LinkObject&>(link.shown(true)).region.color == DarkPaper::ink(link.region.color), "highlights are thinner");
        ImageObject image;
        check(&image.shown(true) == &image, "photos are as they are");
    }

    static void pens()
    {
        ToolState& tools = ToolState::instance();
        for (const bool dark : {false, true}) {
            Settings::set(Setting<QString>{QStringLiteral("tools/colorsFor")}, dark ? QStringLiteral("dark") : QStringLiteral("light"));
            tools.load();
            const QColor pen = tools.colors(Kit::Pen).last();
            check(tools.seen(Kit::Pen, pen, false) == QColor(Qt::black) && tools.seen(Kit::Pen, pen, true) == QColor(Qt::white),
                  dark ? "pens for the dark: black on light paper" : "pens for light paper: white in the dark");
        }
        const QColor yellow(Qt::yellow);
        check(tools.seen(Kit::Marker, yellow, true) == yellow && tools.seen(Kit::Laser, yellow, true) == yellow, "markers and laser");
        ToolChoice choice;
        choice.pickColor(Kit::Pen, 0);
        check(choice.seen(Kit::Pen, true) == choice.color(Kit::Pen) && choice.seen(Kit::Pen, false) == DarkPaper::turned(choice.color(Kit::Pen)), "in the hand, too");
        Settings::remove(Setting<QString>{QStringLiteral("tools/colorsFor")});
        tools.load();
    }

    static void notebooks()
    {
        const auto notebook = Document::createNew(QStringLiteral("Dark"));
        Notebooks::usePaper(*notebook);
        check(notebook->defaultBackgroundColor == QColor(Qt::white) && notebook->page(0)->backgroundColor == QColor(Qt::white), "new ones have light paper");
        check(Notebooks::darkMode(notebook.get(), true) == DarkMode{true, true} && Notebooks::darkMode(notebook.get(), false) == DarkMode{}, "darkened with the app");
        Settings::set(Option::pdfDarkMode, false);
        check(Notebooks::darkMode(notebook.get(), true) == DarkMode{true, false}, "PDFs can stay out of it");
        Settings::remove(Option::pdfDarkMode);
        notebook->asOnPaper = true;
        check(Notebooks::darkMode(notebook.get(), true) == DarkMode{}, "and a notebook altogether");
    }
};
