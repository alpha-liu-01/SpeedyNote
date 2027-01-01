#include "OldRecognizedText.h"

#include "InkText.h"
#include "../core/Page.h"
#include "../objects/TextBoxObject.h"
#include "../strokes/Says.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace OldRecognizedText {

namespace {

template <typename Function>
void forStrokes(Page& page, Function function)
{
    for (const auto& layer : page.vectorLayers) {
        if (!layer) {
            continue;
        }
        const QVector<VectorStroke>& strokes = std::as_const(*layer).strokes();
        for (qsizetype i = 0; i < strokes.size(); ++i) {
            function(*layer, i, strokes[i]);
        }
    }
}

QSet<QString> idsIn(const QJsonValue& list)
{
    QSet<QString> ids;
    const QJsonArray array = list.toArray();
    for (const auto& id : array) {
        ids.insert(id.toString());
    }
    return ids;
}

/// A piece of a stroke that goes on in another tile. It may come back into this one
bool isCut(const VectorStroke& stroke)
{
    return !stroke.joints.isEmpty()
        || std::any_of(stroke.points.cbegin(), stroke.points.cend(), [](const StrokePoint& point) {
               return point.pos.x() < 0 || point.pos.y() < 0 || point.pos.x() >= 1024 || point.pos.y() >= 1024;
           });
}

/// Text whose ink is gone is all that is left of it.
std::unique_ptr<TextBoxObject> asTextBox(const QJsonObject& box)
{
    auto text = std::make_unique<TextBoxObject>();
    text->loadFromJson(box);
    text->visible = true;
    text->textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
    // It was as high as the writing
    QVector<double> heights;
    const QJsonArray words = box.value(QLatin1String("words")).toArray();
    for (const auto& word : words) {
        if (const double h = word.toObject().value(QLatin1String("r")).toArray().at(3).toDouble(); h > 0) {
            heights.append(h);
        }
    }
    std::sort(heights.begin(), heights.end());
    const double height = heights.isEmpty() ? text->size.height() : heights[heights.size() / 2];
    text->fontSize = height > 0 ? std::round(qBound(8.0, height * 0.75, 96.0) * 2) / 2 : TextBoxObject::DEFAULT_BASE_FONT_SIZE;
    text->reflowToWidth(qMax(text->size.width(), TextBoxObject::MINIMUM_WIDTH));
    return text;
}

} // namespace

bool isBox(const QJsonObject& object)
{
    return object.value(QLatin1String("type")).toString() == QLatin1String("ocr_text");
}

void adoptBoxes(Page& page, const QVector<QJsonObject>& boxes, bool isTile)
{
    for (const QJsonObject& box : boxes) {
        const QString id = box.value(QLatin1String("id")).toString();
        const QString text = box.value(QLatin1String("text")).toString().simplified();
        if (!box.value(QLatin1String("ocrLocked")).toBool() || text.isEmpty() || id.isEmpty()) {
            page.replacedObjects.append(id);
            continue;
        }
        const QSet<QString> ids = idsIn(box.value(QLatin1String("sourceStrokeIds")));
        int there = 0, free = 0;
        bool known = false, cut = false;
        forStrokes(page, [&](const VectorLayer&, qsizetype, const VectorStroke& stroke) {
            if (ids.contains(stroke.id)) {
                const Says says = Says::of(stroke);
                ++there;
                free += !says.isValid();
                known = known || says.word == id;
                cut = cut || (isTile && isCut(stroke));
            }
        });
        if (there == 0) {
            auto left = asTextBox(box);
            if (box.contains(QLatin1String("layer"))) {
                page.tieToLayer(*left, box.value(QLatin1String("layer")).toString());
            }
            page.objects.push_back(std::move(left));
            continue;
        }
        page.replacedObjects.append(id);
        if (known || free == 0) {
            continue;  // another device was first
        }
        const Says says{text, id, cut ? 0 : free};
        forStrokes(page, [&](VectorLayer& layer, qsizetype i, const VectorStroke& stroke) {
            if (ids.contains(stroke.id) && !Says::isOn(stroke)) {
                says.writeTo(layer.strokes()[i]);
            }
        });
    }
}

void readSidecar(Page& page, const QJsonObject& sidecar, bool isTile)
{
    page.inkText = InkText::fromJson(sidecar);
    if (sidecar.value(QLatin1String("version")).toInt() >= 2) {
        return;
    }
    if (const QSet<QString> notRead = idsIn(sidecar.value(QLatin1String("suppressedStrokeIds"))); !notRead.isEmpty()) {
        bool any = false;
        forStrokes(page, [&](VectorLayer& layer, qsizetype i, const VectorStroke& stroke) {
            if (notRead.contains(stroke.id) && !Says::isOn(stroke)) {
                // Each by itself, as nobody knows which belonged together
                Says{QString(), stroke.id, isTile && isCut(stroke) ? 0 : 1}.writeTo(layer.strokes()[i]);
                any = true;
            }
        });
        if (any) {
            page.noteFileContent(isTile);
            page.saysFromSidecar = true;
        }
    }
    // What was locked was only in the boxes
    struct Typed {
        QString text;
        QRectF box;
        QVector<QString> strokes;
    };
    QHash<QString, Typed> typed;
    QSet<QString> taken;
    forStrokes(page, [&](const VectorLayer&, qsizetype, const VectorStroke& stroke) {
        if (const Says says = Says::of(stroke); says.isValid()) {
            Typed& word = typed[says.word];
            word.text = says.text;
            word.box = word.box.united(stroke.boundingBox);
            word.strokes.append(stroke.id);
            taken.insert(stroke.id);
        }
    });
    if (typed.isEmpty()) {
        return;
    }
    QVector<InkLine>& lines = page.inkText.lines;
    lines.erase(std::remove_if(lines.begin(), lines.end(), [&](const InkLine& line) {
        return std::any_of(line.strokes.cbegin(), line.strokes.cend(), [&](const QString& id) { return taken.contains(id); });
    }), lines.end());
    for (const Typed& word : std::as_const(typed)) {
        if (word.text.isEmpty()) {
            continue;
        }
        InkLine line;
        line.at = QPointF(word.box.left(), word.box.center().y());
        line.top = -word.box.height() / 2;
        line.bottom = word.box.height() / 2;
        line.strokes = word.strokes;
        InkWord ofLine;
        ofLine.text = word.text;
        ofLine.to = word.box.width();
        ofLine.typed = true;
        line.words.append(ofLine);
        lines.append(line);
    }
    std::sort(lines.begin(), lines.end(), [](const InkLine& a, const InkLine& b) {
        return a.at.y() != b.at.y() ? a.at.y() < b.at.y() : a.at.x() < b.at.x();
    });
}

} // namespace OldRecognizedText
