#include "LineOcrEngine.h"

#include "../InkLineFinder.h"
#include "../ReaderFiles.h"

#include <QCoreApplication>

#include <algorithm>

void LineOcrEngine::setAlso(const QStringList& scripts)
{
    const QStringList usable = ReaderFiles::usable(scripts);
    if (usable == m_also) {
        return;
    }
    m_also = usable;
    QStringList files;
    for (const QString& script : usable) {
        files.append(ReaderFiles::path(*ReaderFiles::find(script)));
    }
    m_reader.setAlso(files);
}

QStringList LineOcrEngine::broken() const
{
    QStringList scripts;
    for (const QString& script : m_also) {
        if (const ReaderFiles::File* file = ReaderFiles::find(script); file && m_reader.broken().contains(ReaderFiles::path(*file))) {
            scripts.append(script);
        }
    }
    return scripts;
}

void LineOcrEngine::removeStrokes(const QVector<QString>& strokeIds)
{
    m_strokes.removeIf([&](const VectorStroke& stroke) { return strokeIds.contains(stroke.id); });
}

QVector<OcrEngine::Result> LineOcrEngine::analyze()
{
    // Nearly always it is one line, which InkReader has found and straightened. Only the bench
    // asks for more, and gets the same lines
    QVector<QVector<int>> lines;
    if (m_oneLine) {
        QVector<int> all(m_strokes.size());
        std::iota(all.begin(), all.end(), 0);
        lines.append(all);
    } else {
        for (const InkLineFinder::Line& line : InkLineFinder().find(m_strokes)) {
            lines.append(line.strokes);
        }
    }
    QVector<Result> results;
    for (const QVector<int>& line : std::as_const(lines)) {
        const Result result = read(line);
        if (m_reader.failed()) {
            setFailure(QCoreApplication::translate("Ocr", "The handwriting couldn't be read. There may be too little memory."));
            return {};
        }
        if (!result.text.isEmpty()) {
            results.append(result);
        }
    }
    return results;
}

OcrEngine::Result LineOcrEngine::read(const QVector<int>& strokes)
{
    Result result;
    std::vector<LinePicture::Stroke> line;
    double top = 0, bottom = 0;
    bool first = true;
    for (const int i : strokes) {
        LinePicture::Stroke stroke;
        for (const StrokePoint& point : m_strokes[i].points) {
            stroke.push_back({point.pos.x(), point.pos.y()});
            top = first ? point.pos.y() : std::min(top, double(point.pos.y()));
            bottom = first ? point.pos.y() : std::max(bottom, double(point.pos.y()));
            first = false;
        }
        line.push_back(std::move(stroke));
        result.sourceStrokeIds.append(m_strokes[i].id);
    }
    double sure = 0;
    const QVector<LineReader::Word> words = m_reader.read(line);
    for (const LineReader::Word& word : words) {
        if (word.apart) {
            result.text += QLatin1Char(' ');
        }
        result.text += word.text;
        Result::WordSegment segment;
        segment.text = word.text;
        segment.sure = float(word.sure);
        segment.others = word.others;
        for (const LineReader::Character& character : word.characters) {
            const QRectF box(character.from, top, character.to - character.from, bottom - top);
            // One box for each QChar, and rare characters have two
            for (qsizetype k = 0; k < character.text.size(); ++k) {
                const double wide = box.width() / double(character.text.size());
                segment.charBoundingBoxes.append(QRectF(box.left() + wide * double(k), box.top(), wide, box.height()));
            }
            segment.boundingRect = segment.boundingRect.united(box);
        }
        result.boundingRect = result.boundingRect.united(segment.boundingRect);
        sure += word.sure;
        result.wordSegments.append(segment);
    }
    result.confidence = words.isEmpty() ? 0.0f : float(sure / double(words.size()));
    return result;
}
