#include "OcrTextObject.h"
#include "../core/UnknownFields.h"
#include "../core/DarkModeUtils.h"
#include "../core/Page.h"
#include "../layers/VectorLayer.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QFontMetricsF>
#include <algorithm>
#include <cmath>

// CJK detection shared with PdfSearchEngine / WindowsInkOcrEngine / DocumentViewport:
// see isCjkLikeChar in OcrTextBlock.h (reached transitively via OcrTextObject.h).

namespace {
// Engines do not share a confidence scale - PP-OCR clusters high on clean text
// while Apple Vision reports much lower numbers for correct handwriting - so
// these two live in one place and are expected to need a tuning pass per
// platform. Marking starts at "warn" and turns red at "bad".
constexpr float kConfidenceWarnThreshold = 0.8f;
constexpr float kConfidenceBadThreshold = 0.5f;
} // namespace

void OcrTextObject::drawLockBadge(QPainter& painter, const QRectF& rect) const
{
    // Images, because pixmaps are for the GUI thread and this may be another
    const auto load = [](const QString& path) {
        return QImage(path).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    };
    static const QImage lightIcon = load(QStringLiteral(":/resources/icons/lock.png"));
    static const QImage darkIcon = load(QStringLiteral(":/resources/icons/lock_reversed.png"));

    constexpr int badgeSize = 18;
    constexpr int iconSize = 12;
    constexpr int margin = 2;

    qreal x = rect.right() - badgeSize - margin;
    qreal y = rect.top() + margin;
    QRectF badgeRect(x, y, badgeSize, badgeSize);

    painter.save();

    bool dark = backgroundColor.lightness() < 100;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(dark ? 255 : 0, dark ? 255 : 0, dark ? 255 : 0, 60));
    painter.drawRoundedRect(badgeRect, 3, 3);

    const QImage& icon = dark ? darkIcon : lightIcon;
    if (!icon.isNull()) {
        qreal off = (badgeSize - iconSize) / 2.0;
        painter.setRenderHint(QPainter::SmoothPixmapTransform);  // it is made smaller
        painter.drawImage(QRectF(x + off, y + off, iconSize, iconSize), icon, QRectF(icon.rect()));
    }

    painter.restore();
}

void OcrTextObject::drawConfidenceUnderline(QPainter& painter, const QRectF& rect, qreal zoom) const
{
    if (confidence >= kConfidenceWarnThreshold)
        return;

    // Confidence is one number for the whole line, so the wave spans the line
    // rect rather than individual words: per-word marking would imply a
    // precision the data does not have.
    const qreal amplitude = qBound(0.8, 1.5 * zoom, 3.0);
    const qreal halfPeriod = amplitude * 2.0;
    if (rect.width() < halfPeriod * 2.0 || rect.height() < amplitude * 2.0)
        return;

    const qreal baseY = rect.bottom() - amplitude;

    QPainterPath wave;
    wave.moveTo(rect.left(), baseY);
    bool up = true;
    for (qreal x = rect.left() + halfPeriod; x <= rect.right(); x += halfPeriod) {
        wave.lineTo(x, baseY + (up ? -amplitude : amplitude));
        up = !up;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);
    QPen pen(confidence < kConfidenceBadThreshold ? QColor(220, 60, 60)
                                                  : QColor(220, 160, 40));
    pen.setWidthF(qBound(0.8, zoom, 2.0));
    painter.setPen(pen);
    painter.drawPath(wave);
    painter.restore();
}

void OcrTextObject::render(QPainter& painter, qreal zoom) const
{
    if (!visible || text.isEmpty())
        return;

    if (wordSegments.isEmpty() || ocrLocked) {
        TextBoxObject::render(painter, zoom);
        if (ocrLocked) {
            QRectF lr(position.x() * zoom, position.y() * zoom,
                      size.width() * zoom, size.height() * zoom);
            drawLockBadge(painter, lr);
        }
        return;
    }

    QRectF lineRect(
        position.x() * zoom,
        position.y() * zoom,
        size.width() * zoom,
        size.height() * zoom
    );

    if (lineRect.width() < 1.0 || lineRect.height() < 1.0)
        return;

    // --- Step 1: sort segments by x position (defensive) ---
    struct Seg {
        QString text;
        QRectF rect;
    };
    QVector<Seg> sorted;
    sorted.reserve(wordSegments.size());
    for (const auto& ws : wordSegments) {
        if (!ws.text.isEmpty() && ws.boundingRect.isValid())
            sorted.append({ws.text, ws.boundingRect});
    }
    if (sorted.isEmpty()) {
        TextBoxObject::render(painter, zoom);
        return;
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const Seg& a, const Seg& b) { return a.rect.x() < b.rect.x(); });

    if (ocrSnapEnabled && !sorted.isEmpty()) {
        // ===== Snap-aware per-segment rendering =====
        painter.save();

        if (backgroundColor.alpha() > 0) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(backgroundColor);
            painter.drawRect(lineRect);
        }

        painter.setPen(fontColor);

        qreal baseFontSize = ocrGridSpacing * zoom * 0.72;
        if (baseFontSize < 1.0)
            baseFontSize = 1.0;

        QFont font;
        if (!fontFamily.isEmpty())
            font.setFamily(fontFamily);

        if (ocrCjkGridMode) {
            font.setPixelSize(qMax(1, static_cast<int>(baseFontSize)));
            painter.setFont(font);

            // Derive the starting cell from the FIRST CHARACTER'S center, not
            // the segment's center.
            //
            // The original formula `floor(center.x() / gs)` only happened to
            // work when each segment was exactly one character wide (as the
            // auto-detect InkAnalyzer path produces for CJK ink). Language-
            // aware InkRecognizer results group strokes into multi-character
            // phrases, so `center.x()` points at the middle of the phrase and
            // the first character ends up floor(W/2) cells too far to the
            // right.
            //
            // An earlier attempted fix used `seg.rect.left() / gs` directly,
            // which was also wrong: for single-character punctuation whose ink
            // doesn't fill its cell (e.g. "。" sitting in the bottom-right of a
            // cell), `left` / `top` can land past the cell's mid-point and
            // rounding pushed the glyph one cell off.
            //
            // The robust rule: if the segment is W characters wide and
            // horizontally centered at `cx`, the first character is centered at
            // `cx - (W-1)*gs/2`. Flooring that / gs gives the correct starting
            // cell for any W and any sub-cell ink placement. W == 1 recovers
            // the original `floor(center.x() / gs)` exactly, so auto-detect
            // behaviour is preserved bit-for-bit.
            //
            // The row formula stays center-based because the snap grouper
            // guarantees seg height == one grid row.
            const qreal gs = static_cast<qreal>(ocrGridSpacing);
            for (const auto& seg : sorted) {
                const int W = qMax(1, seg.text.length());
                const qreal firstCharCx = seg.rect.center().x() - (W - 1) * gs * 0.5;
                int cellCol = static_cast<int>(std::floor(firstCharCx / gs));
                int cellRow = static_cast<int>(std::floor(seg.rect.center().y() / gs));
                for (int ci = 0; ci < seg.text.length(); ++ci) {
                    QRectF cellRect((cellCol + ci) * ocrGridSpacing * zoom,
                                    cellRow * ocrGridSpacing * zoom,
                                    ocrGridSpacing * zoom,
                                    ocrGridSpacing * zoom);
                    painter.drawText(cellRect, Qt::AlignHCenter | Qt::AlignVCenter,
                                     QString(seg.text.at(ci)));
                }
            }
        } else {
            int basePx = qMax(1, static_cast<int>(baseFontSize));
            font.setPixelSize(basePx);

            for (const auto& seg : sorted) {
                QRectF segRect(seg.rect.x() * zoom, seg.rect.y() * zoom,
                               seg.rect.width() * zoom, seg.rect.height() * zoom);

                if (segRect.width() < 1.0 || segRect.height() < 1.0)
                    continue;

                QFontMetricsF fm(font);
                qreal textW = fm.horizontalAdvance(seg.text);
                if (textW > segRect.width() && textW > 0.0) {
                    int shrunkPx = qMax(1, static_cast<int>(baseFontSize * segRect.width() / textW));
                    font.setPixelSize(shrunkPx);
                    painter.setFont(font);
                    painter.drawText(segRect, Qt::AlignHCenter | Qt::AlignVCenter, seg.text);
                    font.setPixelSize(basePx);
                } else {
                    painter.setFont(font);
                    painter.drawText(segRect, Qt::AlignHCenter | Qt::AlignVCenter, seg.text);
                }
            }
        }

        if (ocrLocked)
            drawLockBadge(painter, lineRect);
        else if (showConfidence)
            drawConfidenceUnderline(painter, lineRect, zoom);

        painter.restore();
    } else {
        // ===== Per-character path (OCR Phase 4E) =====
        // When the engine provided real per-character geometry, place each glyph
        // in its own recognized rect instead of interpolating across merged runs.
        // Empty -> the geometry is unavailable (or was not persisted) and we fall
        // through to the run-merging path below.
        const QVector<QRectF> charRects = flattenOcrCharRects(text, wordSegments);
        if (charRects.size() == text.length() && !text.isEmpty()) {
            painter.save();

            if (backgroundColor.alpha() > 0) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(backgroundColor);
                painter.drawRect(lineRect);
            }

            painter.setPen(fontColor);

            QFont font;
            if (!fontFamily.isEmpty())
                font.setFamily(fontFamily);

            // Measure glyphs once at a fixed reference size and scale the advance
            // linearly, so only one QFontMetricsF is built per render (not per
            // character) on the paint path.
            constexpr qreal kRefPx = 100.0;
            QFont refFont = font;
            refFont.setPixelSize(static_cast<int>(kRefPx));
            const QFontMetricsF refFm(refFont);

            for (int i = 0; i < text.length(); ++i) {
                const QChar ch = text.at(i);
                if (ch.isSpace())
                    continue; // gap rect carries no glyph
                const QRectF& cr = charRects[i];
                QRectF r(cr.x() * zoom, cr.y() * zoom,
                         cr.width() * zoom, cr.height() * zoom);
                if (r.width() < 0.5 || r.height() < 0.5)
                    continue;

                // Height-driven size, then shrink to the box width when the
                // actual glyph would overflow. Keeps ~square CJK glyphs inside
                // narrow (tall) boxes while leaving naturally-narrow Latin
                // glyphs (i, l) at full height for a uniform look.
                qreal px = r.height() * 0.72;
                const qreal advAtRef = refFm.horizontalAdvance(ch);
                if (advAtRef > 0.0) {
                    const qreal predictedW = advAtRef * (px / kRefPx);
                    if (predictedW > r.width())
                        px *= r.width() / predictedW;
                }
                if (px < 1.0)
                    px = 1.0;
                font.setPixelSize(static_cast<int>(px));
                painter.setFont(font);
                painter.drawText(r, Qt::AlignHCenter | Qt::AlignVCenter, QString(ch));
            }

            if (ocrLocked)
                drawLockBadge(painter, lineRect);
            else if (showConfidence)
                drawConfidenceUnderline(painter, lineRect, zoom);

            painter.restore();
            return;
        }

        // ===== Original run-merging path (snap disabled) =====

        // --- Step 2: compute average segment height for gap threshold ---
        qreal totalH = 0;
        for (const auto& s : sorted)
            totalH += s.rect.height();
        qreal avgH = totalH / sorted.size();
        qreal gapThreshold = avgH * 1.0;

        // --- Step 3: group into runs by horizontal proximity ---
        struct Run {
            QString text;
            QRectF rect;
        };
        QVector<Run> runs;
        Run cur;
        cur.text = sorted[0].text;
        cur.rect = sorted[0].rect;

        for (int i = 1; i < sorted.size(); ++i) {
            qreal gap = sorted[i].rect.left() - cur.rect.right();
            if (gap < gapThreshold) {
                bool needSpace = true;
                if (!cur.text.isEmpty() && !sorted[i].text.isEmpty()) {
                    if (isCjkLikeChar(cur.text.back()) || isCjkLikeChar(sorted[i].text.front()))
                        needSpace = false;
                }
                if (needSpace)
                    cur.text += QLatin1Char(' ');
                cur.text += sorted[i].text;
                cur.rect = cur.rect.united(sorted[i].rect);
            } else {
                runs.append(cur);
                cur.text = sorted[i].text;
                cur.rect = sorted[i].rect;
            }
        }
        runs.append(cur);

        // --- Step 4: draw background for the full line rect ---
        painter.save();

        if (backgroundColor.alpha() > 0) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(backgroundColor);
            painter.drawRect(lineRect);
        }

        // --- Step 5: render each run with TextBoxObject-style font sizing ---
        painter.setPen(fontColor);

        QFont font;
        if (!fontFamily.isEmpty())
            font.setFamily(fontFamily);

        for (const auto& run : runs) {
            QRectF runScreenRect(
                run.rect.x() * zoom,
                run.rect.y() * zoom,
                run.rect.width() * zoom,
                run.rect.height() * zoom
            );

            if (runScreenRect.width() < 1.0 || runScreenRect.height() < 1.0)
                continue;

            constexpr qreal pad = 2.0;
            QRectF textRect = runScreenRect.adjusted(pad, pad, -pad, -pad);
            if (textRect.width() < 1.0 || textRect.height() < 1.0)
                textRect = runScreenRect;

            qreal effectivePixelSize = run.rect.height() * zoom * 0.75;
            if (effectivePixelSize > 1.0) {
                font.setPixelSize(static_cast<int>(effectivePixelSize));
                QFontMetricsF fm(font);
                qreal textW = fm.horizontalAdvance(run.text);
                if (textW > textRect.width() && textW > 0.0)
                    effectivePixelSize *= textRect.width() / textW;
            }
            if (effectivePixelSize < 1.0)
                effectivePixelSize = 1.0;

            font.setPixelSize(static_cast<int>(effectivePixelSize));
            painter.setFont(font);
            painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, run.text);
        }

        if (ocrLocked)
            drawLockBadge(painter, lineRect);
        else if (showConfidence)
            drawConfidenceUnderline(painter, lineRect, zoom);

        painter.restore();
    }
}

size_t OcrTextObject::pictureKey() const
{
    // The words have places of their own on the page, so the position counts
    size_t key = qHashMulti(TextBoxObject::pictureKey(), position.x(), position.y(), confidence,
                            ocrLocked, showConfidence, ocrSnapEnabled, ocrCjkGridMode,
                            ocrGridSpacing);
    const auto add = [&key](const QRectF& r) {
        key = qHashMulti(key, r.x(), r.y(), r.width(), r.height());
    };
    for (const auto& word : wordSegments) {
        key = qHashMulti(key, word.text, word.charBoundingBoxes.size());
        add(word.boundingRect);
        for (const QRectF& r : word.charBoundingBoxes) {
            add(r);
        }
    }
    return key;
}

QRectF OcrTextObject::pictureBounds() const
{
    QRectF bounds = TextBoxObject::pictureBounds();
    if (ocrLocked) {
        // The badge can be larger than the line
        constexpr qreal badge = 20.0;
        bounds |= QRectF(boundingRect().topRight() - QPointF(badge, 0), QSizeF(badge, badge + 1));
        return bounds;
    }
    for (const auto& word : wordSegments) {
        QRectF r = word.boundingRect;
        for (const QRectF& c : word.charBoundingBoxes) {
            r |= c;
        }
        if (ocrSnapEnabled && ocrCjkGridMode) {
            // One grid cell per character, around the word's centre
            const qreal cell = ocrGridSpacing;
            const QSizeF cells((word.text.size() + 2) * cell, 2 * cell);
            r |= QRectF(r.center() - QPointF(cells.width() / 2, cells.height() / 2), cells);
        }
        bounds |= r;
    }
    return bounds;
}

std::unique_ptr<InsertedObject> OcrTextObject::pictureCopy() const
{
    auto copy = std::make_unique<OcrTextObject>();
    copyTextTo(*copy);
    copy->confidence = confidence;
    copy->ocrLocked = ocrLocked;
    copy->showConfidence = showConfidence;
    copy->ocrSnapEnabled = ocrSnapEnabled;
    copy->ocrCjkGridMode = ocrCjkGridMode;
    copy->ocrGridSpacing = ocrGridSpacing;
    copy->wordSegments = wordSegments;
    return copy;
}

std::unique_ptr<InsertedObject> OcrTextObject::exportCopy(bool darken) const
{
    if (!ocrLocked) {
        return nullptr;
    }
    // Locked text is drawn as a text box, plus the lock, which is for the app.
    // (A text box of this kind keeps the old way of fitting its text.)
    auto copy = std::make_unique<OcrTextObject>();
    copyTextTo(*copy);
    if (darken) {
        copy->fontColor = DarkModeUtils::darkenColorForExport(fontColor);
        copy->backgroundColor = DarkModeUtils::lightenColorForExport(backgroundColor);
    }
    return copy;
}

QJsonObject OcrTextObject::toJson() const
{
    QJsonObject obj = TextBoxObject::toJson();

    QJsonArray sids;
    for (const auto& sid : sourceStrokeIds)
        sids.append(sid);
    obj["sourceStrokeIds"] = sids;
    obj["confidence"] = static_cast<double>(confidence);
    obj["engineId"] = engineId;
    obj["ocrDirty"] = ocrDirty;
    if (ocrLocked)
        obj["ocrLocked"] = true;
    if (!wordSegments.isEmpty()) {
        QJsonArray words;
        for (const auto& seg : wordSegments) {
            QJsonObject w;
            w["t"] = seg.text;
            QJsonArray r;
            r.append(seg.boundingRect.x());
            r.append(seg.boundingRect.y());
            r.append(seg.boundingRect.width());
            r.append(seg.boundingRect.height());
            w["r"] = r;
            // Optional per-character quads (OCR Phase 4E); only written when
            // present so the overlay can place glyphs precisely after reload.
            if (!seg.charBoundingBoxes.isEmpty()) {
                QJsonArray chars;
                for (const auto& cb : seg.charBoundingBoxes) {
                    QJsonArray cr;
                    cr.append(cb.x());
                    cr.append(cb.y());
                    cr.append(cb.width());
                    cr.append(cb.height());
                    chars.append(cr);
                }
                w["c"] = chars;
            }
            words.append(w);
        }
        obj["words"] = words;
    }
    return obj;
}

bool OcrTextObject::knowsField(const QString& name) const
{
    static constexpr const char* kFields[] = {
        "sourceStrokeIds", "confidence", "engineId", "ocrDirty", "ocrLocked", "words"};
    return UnknownFields::contains(kFields, name) || TextBoxObject::knowsField(name);
}

void OcrTextObject::loadFromJson(const QJsonObject& obj)
{
    TextBoxObject::loadFromJson(obj);
    sourceStrokeIds.clear();
    for (const auto& val : obj["sourceStrokeIds"].toArray())
        sourceStrokeIds.append(val.toString());
    // Missing score means "unknown", which must not read as "worst possible"
    // now that low confidence is drawn.
    confidence = static_cast<float>(obj["confidence"].toDouble(1.0));
    engineId = obj["engineId"].toString();
    ocrDirty = obj["ocrDirty"].toBool(false);
    ocrLocked = obj["ocrLocked"].toBool(false);
    wordSegments.clear();
    for (const auto& val : obj["words"].toArray()) {
        QJsonObject w = val.toObject();
        OcrTextBlock::WordSegment seg;
        seg.text = w["t"].toString();
        QJsonArray r = w["r"].toArray();
        if (r.size() == 4)
            seg.boundingRect = QRectF(r[0].toDouble(), r[1].toDouble(),
                                      r[2].toDouble(), r[3].toDouble());
        for (const auto& cval : w["c"].toArray()) {
            QJsonArray cr = cval.toArray();
            if (cr.size() == 4)
                seg.charBoundingBoxes.append(QRectF(cr[0].toDouble(), cr[1].toDouble(),
                                                    cr[2].toDouble(), cr[3].toDouble()));
        }
        wordSegments.append(seg);
    }
}

std::unique_ptr<OcrTextObject> OcrTextObject::createFromBlock(
    const OcrTextBlock& block,
    const QColor& strokeColor,
    bool darkMode)
{
    auto obj = std::make_unique<OcrTextObject>();
    obj->id = block.id;
    obj->position = block.boundingRect.topLeft();
    obj->size = block.boundingRect.size();
    obj->text = block.text;
    obj->confidence = block.confidence;
    obj->sourceStrokeIds = block.sourceStrokeIds;
    obj->engineId = block.engineId;
    obj->ocrDirty = block.dirty;
    obj->wordSegments = block.wordSegments;
    obj->fontColor = strokeColor;
    obj->backgroundColor = TextBoxObject::defaultBackgroundColor(darkMode);
    obj->visible = false;
    return obj;
}

qreal OcrTextObject::estimateBaseFontSize() const
{
    // Same 0.75 glyph-height factor the run-merging renderer applies.
    constexpr qreal kGlyphHeightFactor = 0.75;
    constexpr qreal kMinimumSize = 8.0;
    constexpr qreal kMaximumSize = 96.0;

    QVector<qreal> heights;
    heights.reserve(wordSegments.size());
    for (const auto& segment : wordSegments) {
        if (segment.boundingRect.height() > 0.0)
            heights.append(segment.boundingRect.height());
    }

    qreal reference = 0.0;
    if (!heights.isEmpty()) {
        std::sort(heights.begin(), heights.end());
        reference = heights[heights.size() / 2];
    } else if (size.height() > 0.0) {
        reference = size.height();
    }

    if (reference <= 0.0)
        return DEFAULT_BASE_FONT_SIZE;

    const qreal estimated = qBound(kMinimumSize,
                                   reference * kGlyphHeightFactor,
                                   kMaximumSize);
    return std::round(estimated * 2.0) / 2.0;
}

QColor OcrTextObject::dominantStrokeColor(const Page* page,
                                          const QVector<QString>& strokeIds)
{
    if (!page || strokeIds.isEmpty())
        return QColor(60, 60, 60);

    QHash<QRgb, int> colorCounts;
    QSet<QString> idSet(strokeIds.begin(), strokeIds.end());

    for (const auto& layer : page->vectorLayers) {
        if (!layer)
            continue;
        for (const auto& stroke : layer->strokes()) {
            if (idSet.contains(stroke.id)) {
                QRgb rgb = stroke.color.rgb();
                colorCounts[rgb]++;
            }
        }
    }

    if (colorCounts.isEmpty())
        return QColor(60, 60, 60);

    QRgb best = 0;
    int bestCount = 0;
    for (auto it = colorCounts.constBegin(); it != colorCounts.constEnd(); ++it) {
        if (it.value() > bestCount) {
            bestCount = it.value();
            best = it.key();
        }
    }
    return QColor::fromRgb(best);
}

int OcrTextObject::resolveLayerAffinity(const Page* page,
                                        const QVector<QString>& strokeIds)
{
    if (!page || strokeIds.isEmpty())
        return -1;

    QSet<QString> idSet(strokeIds.begin(), strokeIds.end());
    int bestLayerIdx = 0;
    int bestCount = 0;

    for (int i = 0; i < static_cast<int>(page->vectorLayers.size()); ++i) {
        const auto& layer = page->vectorLayers[i];
        if (!layer) continue;
        int count = 0;
        for (const auto& stroke : layer->strokes()) {
            if (idSet.contains(stroke.id))
                ++count;
        }
        if (count > bestCount) {
            bestCount = count;
            bestLayerIdx = i;
        }
    }

    // affinity = layerIndex - 1: objects with affinity K have their visibility
    // controlled by Layer K+1, so to tie to Layer N we use affinity N-1.
    return bestLayerIdx - 1;
}
