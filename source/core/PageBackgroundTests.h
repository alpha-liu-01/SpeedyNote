#pragma once

// ============================================================================
// PageBackgroundTests - paper templates (R4 Task 4.3); part of --test-page
// ============================================================================

#include "PageBackground.h"

#include <QImage>
#include <QPainter>

#include <cmath>
#include <cstdio>

namespace PageBackgroundTests {

/// Every kind of item, as a template to come might use them: a tinted column,
/// a picture, dots, slanted lines, staves with a curve, a translucent ring.
inline QVector<PageBackground::Item> richTemplate(const QSizeF& size)
{
    using Item = PageBackground::Item;
    const qreal w = size.width(), h = size.height();
    QVector<Item> items;
    items << Item::filled(QRectF(0, 0, 160, h), QColor(255, 240, 200));
    QPixmap picture(80, 60);
    picture.fill(QColor(40, 80, 200));
    {
        QPainter p(&picture);
        p.fillRect(0, 0, 40, 60, QColor(200, 40, 40));
    }
    items << Item::picture(picture, QRectF(200, 40, 160, 120));
    items << Item::picture(picture.copy(40, 0, 40, 60), QRectF(400, 40, 80, 120));
    // On top of the pictures, so the order shows
    items << Item::line({160, 0}, {160, h}, QColor(220, 60, 60), 3.0);
    items << Item::line({0, 100}, {w, 100}, QColor(0, 110, 60));
    items << Item::dot({24, 24}, 3.0, QColor(90, 90, 160)).repeated(5, 28, int(h / 28) - 1, 28);
    items << Item::line({180, 400}, {380, 200}, QColor(120, 120, 120), 2.0).repeated(8, 40, 1, 0);
    items << Item::line({180, 200}, {380, 400}, QColor(60, 160, 200)).repeated(8, 40, 1, 0);
    items << Item::line({180, 430}, {w - 40, 430}, Qt::black, 1.5).repeated(1, 0, 5, 12);
    QPainterPath curve({200, 540});
    curve.cubicTo({300, 440}, {420, 640}, {560, 520});
    curve.lineTo(600, 590);  // a sharp corner
    curve.lineTo(520, 590);
    items << Item::outline(curve, QColor(160, 0, 120), 6.0);
    QPainterPath rings;
    rings.addEllipse(QPointF(280, 700), 60, 60);
    rings.addEllipse(QPointF(340, 700), 60, 60);
    items << Item::outline(rings, QColor(0, 0, 0, 110), 16.0);
    // A shape with a hole, half translucent, and a small one many times
    QPainterPath star;
    for (int i = 0; i < 5; ++i) {
        const qreal angle = i * 4 * 3.14159265358979 / 5;
        const QPointF p(500 + 70 * std::sin(angle), 710 - 70 * std::cos(angle));
        i == 0 ? star.moveTo(p) : star.lineTo(p);
    }
    star.closeSubpath();
    items << Item::shape(star, QColor(230, 150, 0, 150));
    QPainterPath arrow;
    arrow.addPolygon(QPolygonF({{170, 300}, {180, 306}, {170, 312}, {170, 300}}));
    items << Item::shape(arrow, QColor(0, 110, 60)).repeated(1, 0, 6, 20);
    QFont font;
    font.setPixelSize(22);
    items << Item::label(QStringLiteral("A title in the template"), QRectF(200, 6, 400, 30), font,
                         QColor(40, 40, 120), Qt::AlignCenter);
    font.setPixelSize(12);
    items << Item::label(QStringLiteral("Several lines\nof text, wrapped at words"),
                         QRectF(420, 220, 110, 90), font, Qt::black, Qt::AlignRight | Qt::AlignBottom);
    items << Item::label(QStringLiteral("Date:"), QRectF(8, 200, 140, 20), font, Qt::black)
                 .repeated(1, 0, 4, 100);
    // Reaches over the paper's edge, which ends it
    items << Item::label(QStringLiteral("Over the edge of the paper"), QRectF(w - 120, 830, 240, 20),
                         font, Qt::black);
    return items;
}

/// Lines and grids as they were drawn before templates became data.
inline void paintAsBefore(QPainter& painter, const QRectF& rect, const QColor& paper,
                          Page::BackgroundType type, const QColor& color, qreal spacing,
                          qreal penWidth)
{
    painter.fillRect(rect, paper);
    painter.setPen(QPen(color, penWidth));
    if (type == Page::BackgroundType::Grid) {
        for (qreal x = rect.left() + spacing; x < rect.right(); x += spacing) {
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
    }
    if (type == Page::BackgroundType::Grid || type == Page::BackgroundType::Lines) {
        for (qreal y = rect.top() + spacing; y < rect.bottom(); y += spacing) {
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        }
    }
}

inline bool runAllTests()
{
    using Type = Page::BackgroundType;
    using Style = PageBackground::Style;
    printf("=== Paper templates ===\n");
    bool ok = true;
    const auto check = [&ok](bool pass, const char* what) {
        printf("  %s %s\n", pass ? "PASS" : "FAIL", what);
        ok &= pass;
    };
    const auto canvas = [] {
        QImage image(700, 900, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::gray);
        return image;
    };
    // As the canvas does it: zoomed, then moved
    const auto zoomed = [](QPainter& p, qreal zoom, QPointF pan, bool antialiased) {
        p.setRenderHint(QPainter::Antialiasing, antialiased);
        p.translate(-pan * zoom);
        p.scale(zoom, zoom);
    };

    // ----- The same pixels as before -----
    int different = 0, compared = 0;
    for (const Type type : {Type::None, Type::Grid, Type::Lines}) {
        for (const int spacing : {8, 25, 32, 128, 2000}) {
            for (const QRectF& rect : {QRectF(0, 0, 816, 1056), QRectF(0, 0, 793.7, 1122.5),
                                       QRectF(1024, -2048, 1024, 1024)}) {
                for (const qreal zoom : {0.37, 1.0, 2.6}) {
                    for (const bool antialiased : {true, false}) {
                        const QColor line(150, 170, 200), paper(255, 250, 240);
                        const QPointF pan = rect.topLeft() + QPointF(-13.3, 21.7);
                        QImage before = canvas(), now = canvas();
                        {
                            QPainter p(&before);
                            zoomed(p, zoom, pan, antialiased);
                            paintAsBefore(p, rect, paper, type, line, spacing, 1.0 / zoom);
                        }
                        {
                            QPainter p(&now);
                            zoomed(p, zoom, pan, antialiased);
                            const QRectF view(pan - rect.topLeft(), QSizeF(700, 900) / zoom);
                            PageBackground::paintPaper(
                                p, rect, paper,
                                Style{type, line, qreal(spacing), qreal(spacing), QPixmap()},
                                1.0 / zoom, view);
                        }
                        ++compared;
                        different += before != now;
                    }
                }
            }
        }
    }
    check(different == 0 && compared == 270, "blank, grid and lines are the same to the pixel");

    // ----- Everything a template may have -----
    const auto rich = [&](const QRectF& view, qreal zoom, QPointF pan) {
        PageBackground::testTemplate = richTemplate;
        const PageBackground background(Style{Type::Custom, {}, 0, 0, QPixmap()}, {816, 1056});
        PageBackground::testTemplate = nullptr;
        QImage image = canvas();
        QPainter p(&image);
        zoomed(p, zoom, pan, true);
        p.setBrush(Qt::green);
        background.paint(p, QPointF(0, 0), 1.0 / zoom, view);
        if (p.brush().color() != QColor(Qt::green) || !p.testRenderHint(QPainter::Antialiasing)) {
            return QImage();
        }
        return image;
    };
    bool same = true;
    for (const qreal zoom : {0.5, 1.0, 3.0}) {
        for (const QPointF pan : {QPointF(0, 0), QPointF(171, 233), QPointF(300, 480)}) {
            const QImage all = rich(QRectF(), zoom, pan);
            same &= !all.isNull() && all == rich(QRectF(pan, QSizeF(700, 900) / zoom), zoom, pan);
        }
    }
    check(same, "leaving out what is out of view changes nothing");
    const QImage image = rich(QRectF(), 1.0, QPointF(0, 0));
    const auto at = [&](int x, int y) { return image.pixelColor(x, y); };
    check(at(24, 52) == QColor(90, 90, 160) && at(38, 38) == QColor(255, 240, 200)
              && at(210, 60) == QColor(200, 40, 40) && at(350, 60) == QColor(40, 80, 200)
              && at(410, 60) == QColor(40, 80, 200) && at(160, 300) == QColor(220, 60, 60),
          "items are where they should be, in their order");
    // The two rings are one path: no darker where they cross
    int darkest = 255;
    for (int y = 620; y < 780; ++y) {
        for (int x = 200; x < 420; ++x) {
            darkest = std::min(darkest, at(x, y).red());
        }
    }
    check(at(500, 660).red() > at(500, 660).blue() + 60 && at(500, 710) == QColor(Qt::gray)
              && at(173, 306) == QColor(0, 110, 60) && at(173, 406) == QColor(0, 110, 60),
          "shapes are filled, except for their holes");
    int written = 0;
    for (int x = 8; x < 60; ++x) {
        for (int y = 300; y < 320; ++y) {
            written += at(x, y).value() < 100 ? 1 : 0;
        }
    }
    check(written > 20, "and text is there each time it is repeated");
    check(darkest >= at(280, 640).red() - 1, "a path does not blend with itself");

    // ----- Repeats -----
    const PageBackground::Item dots =
        PageBackground::Item::dot({5, 5}, 1, Qt::black).repeated(100, 10, 200, 10);
    const auto count = [&](const QRectF& view) {
        int n = 0;
        dots.forEach(view, [&](const QPointF&) { ++n; });
        return n;
    };
    check(count(QRectF()) == 20000 && count(QRectF(0, 0, 50, 30)) == 15
              && count(QRectF(-500, 0, 100, 100)) == 0 && count(QRectF(990, 1990, 1e9, 1e9)) == 1,
          "only the ones in view are visited");

    // ----- Edge cases -----
    const auto items = [](Type type, qreal spacing, QSizeF size) {
        return PageBackground::make(Style{type, Qt::black, spacing, spacing, QPixmap()}, size);
    };
    check(items(Type::Grid, 0, {800, 600}).isEmpty() && items(Type::Lines, -5, {800, 600}).isEmpty()
              && items(Type::Grid, 32, {0, 0}).isEmpty() && items(Type::PDF, 32, {800, 600}).isEmpty(),
          "no spacing, no size: nothing to draw");
    check(items(Type::Lines, 100, {800, 600}).first().rows == 5, "no line on the far edge");

    // ----- Sharing -----
    const Style grid{Type::Grid, Qt::red, 32, 32, QPixmap()};
    Style wider = grid;
    wider.gridSpacing = 40;
    const auto first = PageBackground::of(grid, {800, 600});
    check(first == PageBackground::of(grid, {800, 600})
              && first != PageBackground::of(wider, {800, 600})
              && first != PageBackground::of(grid, {800, 601}),
          "made once per style and size");
    const std::weak_ptr<const PageBackground> old = PageBackground::of(wider, {1, 2});
    for (int i = 0; i < 100; ++i) {
        PageBackground::of(grid, QSizeF(100 + i, 100));
    }
    check(old.expired(), "however many there are, only the last few are kept");

    printf("%s\n", ok ? "=== Paper templates: PASSED ===" : "=== Paper templates: FAILED ===");
    return ok;
}

} // namespace PageBackgroundTests
