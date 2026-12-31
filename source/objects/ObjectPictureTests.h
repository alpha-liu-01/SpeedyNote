#pragma once

// ============================================================================
// ObjectPictureTests - what InsertedObject promises to whoever keeps its picture
// ============================================================================
//
//   speedynote --test-objectpicture
//
// The GPU canvas draws an object once and shows that until pictureKey() differs.
// So for each field that render() uses: change it, and if the picture is another
// one, the key must be too. A new kind of object goes into samples(), a new
// field into changes().
// ============================================================================

#include "ImageObject.h"
#include "InsertedObject.h"
#include "LinkObject.h"
#include "OcrTextObject.h"
#include "TextBoxObject.h"
#include "UnknownObject.h"

#include <QCoreApplication>
#include <QImage>
#include <QPainter>
#include <QSet>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

class ObjectPictureTests {
public:
    struct Sample {
        const char* name;
        std::unique_ptr<InsertedObject> object;
    };

    /// Every kind of object, in every way it can be drawn. All at (100, 100),
    /// at most 240 x 120 units.
    static std::vector<Sample> samples()
    {
        std::vector<Sample> out;
        const auto add = [&out](const char* name, auto object) {
            object->position = QPointF(100, 100);
            out.push_back({name, std::move(object)});
        };
        for (const bool translucent : {false, true}) {
            auto image = std::make_unique<ImageObject>();
            image->setPixmap(QPixmap::fromImage(picture(QSize(300, 200), translucent)));
            image->size = QSizeF(180, 120);
            add(translucent ? "image, translucent" : "image", std::move(image));
        }
        auto lost = std::make_unique<ImageObject>(QStringLiteral("lost.png"));
        lost->size = QSizeF(180, 100);
        add("image, missing", std::move(lost));

        auto text = std::make_unique<TextBoxObject>();
        text->text = QStringLiteral("# Heading\n\nA **bold** word, `code` and\n\n- a list\n- of two");
        text->fontSize = 14;
        text->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
        text->size = QSizeF(220, 40);
        text->reflowToWidth(220);
        text->backgroundColor = QColor(255, 250, 210);
        add("text box", std::move(text));

        auto plain = std::make_unique<TextBoxObject>();
        plain->text = QStringLiteral("One line that fits its box");
        plain->size = QSizeF(200, 30);
        add("text box, old", std::move(plain));

        auto wrapped = std::make_unique<TextBoxObject>();
        wrapped->text = QStringLiteral("An old text box with a font size, wrapped");
        wrapped->fontSize = 15;
        wrapped->size = QSizeF(140, 60);
        wrapped->alignment = TextAlignment::Right;
        add("text box, old, wrapped", std::move(wrapped));

        const auto word = [](const QString& text, const QRectF& rect, bool characters) {
            OcrTextBlock::WordSegment w;
            w.text = text;
            w.boundingRect = rect;
            for (int i = 0; characters && i < text.size(); ++i) {
                const qreal width = rect.width() / text.size();
                w.charBoundingBoxes.append(
                    QRectF(rect.x() + i * width, rect.y(), width, rect.height()));
            }
            return w;
        };
        const auto ocr = [&](bool characters) {
            auto o = std::make_unique<OcrTextObject>();
            o->visible = true;
            o->text = QStringLiteral("two words");
            o->size = QSizeF(200, 32);
            o->wordSegments = {word(QStringLiteral("two"), QRectF(104, 102, 60, 28), characters),
                               word(QStringLiteral("words"), QRectF(190, 102, 100, 28), characters)};
            return o;
        };
        add("read text", ocr(false));
        add("read text, by character", ocr(true));
        auto unsure = ocr(false);
        unsure->showConfidence = true;
        unsure->confidence = 0.1f;
        add("read text, unsure", std::move(unsure));
        auto locked = ocr(false);
        locked->ocrLocked = true;
        locked->backgroundColor = QColor(40, 40, 40);
        locked->fontColor = Qt::white;
        add("read text, locked", std::move(locked));
        auto snapped = ocr(false);
        snapped->ocrSnapEnabled = true;
        add("read text, on a grid", std::move(snapped));
        auto cells = ocr(false);
        cells->ocrSnapEnabled = cells->ocrCjkGridMode = true;
        add("read text, in cells", std::move(cells));

        const auto highlight = [](HighlightRegion::Style style, bool badge) {
            auto l = std::make_unique<LinkObject>();
            l->position = QPointF(100, 100);
            l->setRegionFromPageRects({QRectF(100, 100, 200, 24.5), QRectF(100, 130, 150.4, 24)});
            l->region.style = style;
            l->region.color = QColor(255, 200, 0, HighlightRegion::DEFAULT_OPACITY);
            l->descriptionUserEdited = badge;
            return l;
        };
        add("link", std::make_unique<LinkObject>());
        add("highlight", highlight(HighlightRegion::Style::Cover, true));
        add("highlight, underlined", highlight(HighlightRegion::Style::Underline, false));
        add("highlight, dotted", highlight(HighlightRegion::Style::DottedUnderline, false));

        for (const bool preview : {false, true}) {
            auto unknown = std::make_unique<UnknownObject>(QStringLiteral("shape"));
            unknown->size = QSizeF(180, 90);
            if (preview) {
                unknown->setPreview(picture(QSize(270, 135), true));
            }
            add(preview ? "unknown, with a picture" : "unknown", std::move(unknown));
        }
        return out;
    }

    /// Something whose shifts, turns and blurs show.
    static QImage picture(const QSize& size, bool translucent)
    {
        QImage image(size, translucent ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
        image.fill(translucent ? QColor(0, 120, 60, 90) : QColor(235, 225, 200));
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal unit = size.height() / 10.0;
        p.setPen(QPen(QColor(120, 20, 40), unit / 2));
        p.drawEllipse(QRectF(unit, unit, 5 * unit, 8 * unit));
        p.fillRect(QRectF(size.width() - 4 * unit, unit, 3 * unit, 2 * unit), QColor(20, 60, 160));
        p.setPen(QPen(Qt::black, unit / 5));
        p.drawLine(QPointF(0, 0), QPointF(size.width(), size.height()));
        return image;
    }

    static bool runAllTests()
    {
        printf("\n=== Pictures of objects ===\n");
        bool ok = true;
        const auto check = [&ok](bool pass, const char* object, const char* what) {
            if (!pass) {
                printf("  FAIL %s: %s\n", object, what);
            }
            ok &= pass;
        };
        QSet<quint64> instances;
        int count = 0;
        int changed = 0;
        for (Sample& s : samples()) {
            InsertedObject& o = *s.object;
            instances.insert(o.instance());
            ++count;
            const size_t key = o.pictureKey();
            const QImage before = drawn(o);
            check(before != blank(), s.name, "it draws nothing");
            check(o.pictureKey() == key, s.name, "drawing it changed the key");
            check(within(o), s.name, "it draws outside of its bounds");

            QImage copied;
            size_t copyKey = 0;
            {
                const std::unique_ptr<InsertedObject> copy = o.pictureCopy();
                check(copy->instance() != o.instance(), s.name, "the copy is not one of its own");
                const auto draw = [&] {
                    copy->prepareLayout();
                    copyKey = copy->pictureKey();
                    copied = drawn(*copy);
                };
                const auto* image = dynamic_cast<const ImageObject*>(&o);
                if (image && image->isLoaded()) {
                    draw();  // other threads take its pixmap()
                } else {
                    std::thread(draw).join();
                }
            }
            check(copied == before, s.name, "a copy draws something else");
            check(copyKey == key, s.name, "a copy has another key");

            for (Change& change : changes(o)) {
                const QSizeF size = o.size;
                change.apply();
                const bool other = drawn(o) != before;
                changed += other ? 1 : 0;
                const bool otherKey = o.pictureKey() != key;
                if (other && !otherKey) {
                    printf("  FAIL %s: another %s changes the picture, not the key\n", s.name,
                           change.name);
                    ok = false;
                }
                change.undo();
                o.size = size;  // a new layout may have made it higher
                check(o.pictureKey() == key, s.name, "the key does not come back");
            }

            // Where the same picture goes is not part of it
            o.rotation = 30;
            check(o.pictureKey() == key, s.name, "the rotation is in the key");
            QImage upright = blank();
            QPainter p(&upright);
            prepare(p);
            o.renderUpright(p);
            p.end();
            check(upright == before && o.rotation == 30, s.name, "renderUpright() turns it");
            o.rotation = 0;
            if (!dynamic_cast<OcrTextObject*>(&o)) {
                o.position += QPointF(8, 16);
                check(o.pictureKey() == key, s.name, "the position is in the key");
            }
        }
        check(instances.size() == count, "all", "two have the same instance()");
        printf("  %s %d objects, %d changes that show\n", ok && changed > 60 ? "PASS" : "FAIL", count,
               changed);
        ok &= changed > 60;
        printf("%s\n", ok ? "=== Pictures of objects: PASSED ===" : "=== Pictures of objects: FAILED ===");
        return ok;
    }

private:
    struct Change {
        const char* name;
        std::function<void()> apply;
        std::function<void()> undo;
    };

    template <typename T, typename V>
    static void change(std::vector<Change>& out, const char* name, T& field, const V& value)
    {
        const T was = field;
        out.push_back({name, [&field, value] { field = value; }, [&field, was] { field = was; }});
    }

    static std::vector<Change> changes(InsertedObject& o)
    {
        std::vector<Change> out;
        change(out, "width", o.size, QSizeF(o.size.width() - 30, o.size.height()));
        change(out, "height", o.size, QSizeF(o.size.width(), o.size.height() + 12));
        if (auto* text = dynamic_cast<TextBoxObject*>(&o)) {
            change(out, "text", text->text, QStringLiteral("other words"));
            change(out, "font family", text->fontFamily, QStringLiteral("monospace"));
            change(out, "font size", text->fontSize, 9.0);
            change(out, "font colour", text->fontColor, QColor(200, 0, 0));
            change(out, "background", text->backgroundColor, QColor(0, 200, 255));
            change(out, "alignment", text->alignment, TextAlignment::Center);
            change(out, "border", text->showBorder, !text->showBorder);
            change(out, "layout version", text->textLayoutVersion, 1 - text->textLayoutVersion);
        }
        if (auto* ocr = dynamic_cast<OcrTextObject*>(&o)) {
            auto words = ocr->wordSegments;
            words.last().boundingRect.translate(10, 6);
            for (QRectF& r : words.last().charBoundingBoxes) {
                r.translate(10, 6);
            }
            change(out, "word's place", ocr->wordSegments, words);
            words = ocr->wordSegments;
            words.first().text = QStringLiteral("one");
            change(out, "word", ocr->wordSegments, words);
            change(out, "position", ocr->position, ocr->position + QPointF(5, 3));
            change(out, "confidence", ocr->confidence, 0.45f);
            change(out, "lock", ocr->ocrLocked, !ocr->ocrLocked);
            change(out, "confidence mark", ocr->showConfidence, !ocr->showConfidence);
            change(out, "snapping", ocr->ocrSnapEnabled, !ocr->ocrSnapEnabled);
            change(out, "cells", ocr->ocrCjkGridMode, !ocr->ocrCjkGridMode);
            change(out, "grid", ocr->ocrGridSpacing, 24);
        }
        if (auto* image = dynamic_cast<ImageObject*>(&o); image && image->isLoaded()) {
            // The size stretches it: not another picture
            out.clear();
            const QPixmap was = image->pixmap();
            const QSizeF size = image->size;
            out.push_back({"image",
                           [=] {
                               image->setPixmap(QPixmap::fromImage(picture(QSize(90, 90), false)));
                               image->size = size;
                           },
                           [=] {
                               image->setPixmap(was);
                               image->size = size;
                           }});
        } else if (image) {
            change(out, "path", image->imagePath, QString());
        }
        if (auto* link = dynamic_cast<LinkObject*>(&o)) {
            auto rects = link->region.rects;
            if (!rects.isEmpty()) {
                rects.last().setWidth(60);
                change(out, "line", link->region.rects, rects);
                rects.removeLast();
                change(out, "number of lines", link->region.rects, rects);
            }
            change(out, "highlight colour", link->region.color, QColor(0, 200, 100, 90));
            change(out, "style", link->region.style,
                   link->region.style == HighlightRegion::Style::Cover
                       ? HighlightRegion::Style::Underline : HighlightRegion::Style::Cover);
            change(out, "icon colour", link->iconColor, QColor(200, 0, 0));
            change(out, "description", link->descriptionUserEdited, !link->descriptionUserEdited);
            LinkSlot url;
            url.type = LinkSlot::Type::Url;
            change(out, "slot", link->linkSlots[1], url);
        }
        return out;
    }

    static constexpr int kSide = 640;
    static QImage blank()
    {
        QImage image(kSide, kSide, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        return image;
    }
    static void prepare(QPainter& p)
    {
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        p.scale(1.5, 1.5);
    }
    static QImage drawn(const InsertedObject& o)
    {
        QImage image = blank();
        QPainter p(&image);
        prepare(p);
        o.render(p, 1.0);
        return image;
    }
    static bool within(const InsertedObject& o)
    {
        const QImage image = drawn(o);
        const QRectF b = o.pictureBounds();
        const QRect in = QRectF(b.topLeft() * 1.5, b.size() * 1.5).toAlignedRect();
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                if (qAlpha(image.pixel(x, y)) > 0 && !in.contains(x, y)) {
                    return false;
                }
            }
        }
        return true;
    }
};
