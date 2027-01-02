#pragma once

// ============================================================================
// OcrBench - How well is handwriting read? The same pages, the same numbers
// ============================================================================
// speedynote --bench-ocr <folder with pages> [result.json]   (debug builds)
//
// For each kind of page:
//   lines     how many lines of writing were found exactly: all of their strokes,
//             no others, and the parts in the right order
//   wrong, given   wrong characters in 100, if the engine is told what a line is
//   wrong, found   wrong characters in 100, if it has to find the lines itself
//   ms        for one line that was given
//   network   lines found exactly and wrong characters, if InkLines finds the lines.
//             Lines over the borders of a canvas' tiles stay whole there
// With OCR_THOROUGH="program;text model;picture model[;device[;threads]]" also, all as the app does it:
//   quick     wrong characters after the quick reading
//   thorough  after the large model; better and worse: lines with fewer and more wrong characters
//             than before; the time for one line
// Spaces, upper and lower case don't count: made-up pages can't tell o from O.
//
// The pages are made by docs/private/ocr_plan/pages.py, six small ones are in
// tests/ocr/pages. A file:
//   {"name","lang","style","layout","canvas",
//    "lines":[{"text","kind":"text|math","lang"}],
//    "strokes":[[line, kind, thickness, start ms, [x,y, x,y, ...]], ...]}
// Thickness and places are in tenths, a point every 8 ms. Kind 0 is writing, 1 marker,
// 2 underline or frame, 3 drawing; 1 to 3 belong to no line (-1).
// ============================================================================

#include "InkLineFinder.h"
#include "OcrEngine.h"
#include "ThoroughReader.h"
#include "../strokes/VectorStroke.h"

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(Q_OS_UNIX)
#include <sys/resource.h>
#endif

namespace OcrBench {

struct Line {
    QString text;
    QString lang;
    bool math = false;
    QSet<QString> strokes;
};

struct Page {
    QString name, lang, style, layout;
    bool canvas = false;
    QVector<Line> lines;
    QVector<VectorStroke> strokes;
    QHash<QString, int> lineOf;
};

inline bool loadPage(const QString& path, Page& page)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    page.name = root["name"].toString();
    page.lang = root["lang"].toString();
    page.style = root["style"].toString();
    page.layout = root["layout"].toString();
    page.canvas = root["canvas"].toBool();
    const QJsonArray lines = root["lines"].toArray();
    for (const QJsonValue& value : lines) {
        const QJsonObject o = value.toObject();
        page.lines.append({o["text"].toString(), o["lang"].toString(), o["kind"].toString() == QLatin1String("math"), {}});
    }
    const QJsonArray strokes = root["strokes"].toArray();
    for (const QJsonValue& value : strokes) {
        const QJsonArray a = value.toArray();
        const QJsonArray numbers = a.at(4).toArray();
        VectorStroke stroke;
        stroke.id = QStringLiteral("s%1").arg(page.strokes.size());
        stroke.baseThickness = a.at(2).toDouble() / 10.0;
        stroke.color = Qt::black;
        // Not 0, which means that the time isn't known
        const qint64 start = 1000000 + qint64(a.at(3).toDouble());
        for (int i = 0; i + 1 < numbers.size(); i += 2) {
            StrokePoint point;
            point.pos = QPointF(numbers.at(i).toDouble() / 10.0, numbers.at(i + 1).toDouble() / 10.0);
            point.pressure = 0.5;
            point.timestamp = start + 4 * i;
            stroke.points.append(point);
        }
        stroke.updateBoundingBox();
        const int line = a.at(0).toInt();
        page.lineOf.insert(stroke.id, line);
        if (line >= 0 && line < page.lines.size())
            page.lines[line].strokes.insert(stroke.id);
        page.strokes.append(stroke);
    }
    return !page.strokes.isEmpty() && !page.lines.isEmpty();
}

/// What is compared. Of formulas only the signs are left, in the order of LaTeX
inline QString plain(QString text, bool math)
{
    if (math) {
        static const QVector<QPair<QString, QString>> names = {
            {"\\frac", ""}, {"\\sqrt", QStringLiteral("√")}, {"\\int", QStringLiteral("∫")}, {"\\sum", QStringLiteral("∑")},
            {"\\infty", QStringLiteral("∞")}, {"\\pm", QStringLiteral("±")}, {"\\cdot", QStringLiteral("·")},
            {"\\leq", QStringLiteral("≤")}, {"\\neq", QStringLiteral("≠")}, {"\\to", QStringLiteral("→")},
            {"\\alpha", QStringLiteral("α")}, {"\\beta", QStringLiteral("β")}, {"\\lambda", QStringLiteral("λ")},
            {"\\sigma", QStringLiteral("σ")}, {"\\pi", QStringLiteral("π")}, {"\\Delta", QStringLiteral("δ")}};
        for (const auto& name : names)
            text.replace(name.first, name.second);
        for (const char c : {'\\', '{', '}', '^', '_', '$'})
            text.remove(QLatin1Char(c));
    }
    text = text.normalized(QString::NormalizationForm_KC).toCaseFolded();
    QString out;
    for (const QChar ch : std::as_const(text)) {
        if (!ch.isSpace())
            out.append(ch);
    }
    return out;
}

/// The same for what the large model writes: it has more commands, and other quotes
inline QString plainer(QString text, bool math)
{
    math = math || text.contains(QLatin1Char('$')) || text.contains(QLatin1Char('\\'));
    if (math) {
        static const QVector<QPair<QString, QString>> names = {
            {"\\times", QStringLiteral("×")}, {"\\rightarrow", QStringLiteral("→")}, {"\\le ", QStringLiteral("≤")}, {"\\ne ", QStringLiteral("≠")},
            {"\\Rightarrow", QStringLiteral("⇒")}, {"\\lim", "lim"}, {"\\sin", "sin"}, {"\\cos", "cos"}, {"\\ln", "ln"}, {"\\log", "log"}};
        static const QRegularExpression form(QStringLiteral(R"x(\\(left|right|quad|qquad|displaystyle|begin\{[a-z*]+\}|end\{[a-z*]+\}|text|mathrm|[,;:! ]))x"));
        text.remove(form);
        for (const auto& name : names) {
            text.replace(name.first, name.second);
        }
    }
    text = plain(text, math);
    for (QChar& c : text) {
        if (QStringLiteral("„“”‘’").contains(c)) {
            c = c == QChar(0x2018) || c == QChar(0x2019) ? QLatin1Char('\'') : QLatin1Char('"');
        } else if (QStringLiteral("–—−").contains(c)) {
            c = QLatin1Char('-');
        } else if (c == QChar(0x3002)) {
            c = QLatin1Char('.');
        } else if (c == QChar(0x3001)) {
            c = QLatin1Char(',');
        }
    }
    return text;
}

inline int distance(const QString& a, const QString& b)
{
    QVector<int> row(b.size() + 1);
    for (int j = 0; j <= b.size(); ++j)
        row[j] = j;
    for (int i = 1; i <= a.size(); ++i) {
        int corner = row[0];
        row[0] = i;
        for (int j = 1; j <= b.size(); ++j) {
            const int up = row[j];
            row[j] = std::min({up + 1, row[j - 1] + 1, corner + (a[i - 1] != b[j - 1] ? 1 : 0)});
            corner = up;
        }
    }
    return row[b.size()];
}

/// The name that the engine has for a language of a page. Empty: it doesn't know it
inline QString languageFor(const QString& lang, const QStringList& available)
{
    static const QMap<QString, QStringList> wanted = {
        {"zh", {"zh-Hans", "zh-CN", "zh-Hani-CN", "zh-Hani", "zh", QStringLiteral("中文(简体)"), QStringLiteral("中文"), "Chinese (Simplified)", "Chinese"}},
        {"en", {"en-US", "en", QStringLiteral("英语(美国)"), QStringLiteral("英语"), "English (US)", "English"}},
        {"de", {"de-DE", "de", QStringLiteral("德语"), "German", "Deutsch"}}};
    const QString key = lang == QLatin1String("mix") ? QStringLiteral("zh") : lang == QLatin1String("math") ? QStringLiteral("en") : lang;
    for (const QString& want : wanted.value(key)) {
        if (available.contains(want))
            return want;
    }
    for (const QString& want : wanted.value(key)) {
        if (want.size() < 4 && want.at(0).isLower())
            continue;  // "de" is in many words
        for (const QString& name : available) {
            if (name.contains(want))
                return name;
        }
    }
    return {};
}

inline double peakMegabytes()
{
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? double(counters.PeakWorkingSetSize) / 1048576.0 : 0;
#elif defined(Q_OS_UNIX)
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
#if defined(Q_OS_DARWIN)
    return double(usage.ru_maxrss) / 1048576.0;
#else
    return double(usage.ru_maxrss) / 1024.0;
#endif
#else
    return 0;
#endif
}

struct Sum {
    int lines = 0, exact = 0, letters = 0, wrongGiven = 0, wrongFound = 0, netExact = 0, wrongNet = 0;
    double ms = 0, msPage = 0, msNet = 0;
    int plainLetters = 0, wrongQuick = 0, wrongThorough = 0, better = 0, worse = 0, asked = 0;
    double seconds = 0;
    void add(const Sum& o)
    {
        lines += o.lines; exact += o.exact; letters += o.letters;
        wrongGiven += o.wrongGiven; wrongFound += o.wrongFound;
        netExact += o.netExact; wrongNet += o.wrongNet;
        ms += o.ms; msPage += o.msPage; msNet += o.msNet;
        plainLetters += o.plainLetters; wrongQuick += o.wrongQuick; wrongThorough += o.wrongThorough;
        better += o.better; worse += o.worse; asked += o.asked; seconds += o.seconds;
    }
    QString row(const QString& name) const
    {
        const double l = qMax(1, letters), n = qMax(1, lines);
        const double p = qMax(1, plainLetters);
        const QString thorough = plainLetters == 0 ? QString() : QStringLiteral("  %1 % %2 % %3 %4 %5 s")
            .arg(100.0 * wrongQuick / p, 6, 'f', 1).arg(100.0 * wrongThorough / p, 6, 'f', 1).arg(better, 5).arg(worse, 5).arg(seconds / qMax(1, asked), 6, 'f', 2);
        return QStringLiteral("%1 %2 %3 % %4 % %5 % %6 %7 % %8 %")
            .arg(name, -22).arg(lines, 5).arg(100.0 * exact / n, 7, 'f', 0).arg(100.0 * wrongGiven / l, 9, 'f', 1)
            .arg(100.0 * wrongFound / l, 9, 'f', 1).arg(ms / n, 8, 'f', 0)
            .arg(100.0 * netExact / n, 9, 'f', 1).arg(100.0 * wrongNet / l, 9, 'f', 1) + thorough;
    }
};

inline QRectF inkOf(const QVector<QString>& ids, const QHash<QString, const VectorStroke*>& byId)
{
    QRectF all;
    for (const QString& id : ids) {
        if (const VectorStroke* stroke = byId.value(id)) {
            for (const StrokePoint& point : stroke->points)
                all = all.isNull() ? QRectF(point.pos, QSizeF(.01, .01)) : all.united(QRectF(point.pos, QSizeF(.01, .01)));
        }
    }
    return all;
}

/// Joins what was read for one line, from left to right
inline QString joined(QVector<OcrEngine::Result> parts)
{
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.boundingRect.left() < b.boundingRect.left(); });
    QString text;
    for (const auto& part : parts)
        text += part.text + QLatin1Char(' ');
    return text.trimmed();
}

/// OCR_ONLY_GIVEN=1: only the lines that are given, a third of the time. For comparing devices
inline bool onlyGiven()
{
    return qEnvironmentVariableIsSet("OCR_ONLY_GIVEN");
}

/// The large model, if it is there
struct Thorough {
    InkReader reader;
    ThoroughReader large;
    QString failure;
    QJsonArray pieces;   ///< Each piece that was asked for, with both answers: for finding better limits

    /// Empty: none
    static std::unique_ptr<Thorough> fromEnvironment()
    {
        const QStringList words = qEnvironmentVariable("OCR_THOROUGH").split(QLatin1Char(';'));
        if (words.size() < 3) {
            return nullptr;
        }
        auto it = std::make_unique<Thorough>();
        it->reader.initEngine();
        it->large.setUp({words[0], words[1], words[2], words.value(3), words.value(4).toInt()});
        return it;
    }
    static QVector<OcrEngine::Result> linesOf(const InkText& text)
    {
        QVector<OcrEngine::Result> all;
        for (const InkLine& line : text.lines) {
            OcrEngine::Result result;
            result.text = line.text();
            result.sourceStrokeIds = line.strokes;
            all.append(result);
        }
        return all;
    }
    /// What the page says at first, and then
    std::pair<QVector<OcrEngine::Result>, QVector<OcrEngine::Result>> read(const Page& page, Sum& sum)
    {
        InkPieces::Container container;
        container.layers = {page.strokes};
        container.ink = page.name;
        const auto once = [&](bool thorough) {
            InkReader::Job job;
            job.page = page.name;
            job.thorough = thorough;
            job.containers[{0, 0}] = [&container] { return container; };
            const InkReader::Result result = reader.readNow(job);
            if (!result.read.isEmpty()) {
                container.text = result.read.first().text;
            }
            return result.wanted;
        };
        const QVector<InkReader::Wanted> wanted = once(true);
        const QVector<OcrEngine::Result> quick = linesOf(container.text);
        QHash<QString, QJsonArray> sureOf;
        for (const InkLine& line : std::as_const(container.text.lines)) {
            for (const QString& id : line.strokes) {
                for (const InkWord& word : line.words) {
                    sureOf[id].append(QJsonArray{word.text, word.sure});
                }
            }
        }
        if (!wanted.isEmpty()) {
            QEventLoop loop;
            const auto said = QObject::connect(&large, &ThoroughReader::learned, &loop, [&](const QVector<InkThorough>& lines, double seconds) {
                reader.learn(lines);
                sum.asked += int(lines.size());
                sum.seconds += seconds;
            });
            QObject::connect(&large, &ThoroughReader::finished, &loop, &QEventLoop::quit);
            QObject::connect(&large, &ThoroughReader::failed, &loop, [&](ThoroughReader::Trouble, const QString& why) {
                failure = why;
                loop.quit();
            });
            QTimer::singleShot(0, &loop, [&] { large.read(wanted); });
            loop.exec();
            QObject::disconnect(said);
            once(true);
            QHash<QString, QString> small;
            for (const InkReader::Wanted& line : wanted) {
                small.insert(line.ink, line.small);
            }
            for (const InkLine& line : std::as_const(container.text.lines)) {
                QMap<int, int> votes;
                for (const QString& id : line.strokes) {
                    ++votes[page.lineOf.value(id, -1)];
                }
                int truth = -1;
                for (auto it = votes.cbegin(); it != votes.cend(); ++it) {
                    truth = it.key() >= 0 && (truth < 0 || it.value() > votes[truth]) ? it.key() : truth;
                }
                for (const InkThorough& piece : line.thorough) {
                    pieces.append(QJsonObject{{"page", page.name}, {"truth", truth >= 0 ? page.lines[truth].text : QString()}, {"small", small.value(piece.ink)},
                        {"large", piece.text}, {"sure", QString::fromLatin1(piece.sure)}, {"words", line.strokes.isEmpty() ? QJsonArray() : sureOf.value(line.strokes.first())},
                        {"of", int(line.thorough.size())}});
                }
            }
        }
        return {quick, linesOf(container.text)};
    }
};

inline Sum readPage(OcrEngine& engine, const Page& page, QJsonArray& details, Thorough* thorough = nullptr)
{
    Sum sum;
    QHash<QString, const VectorStroke*> byId;
    for (const VectorStroke& stroke : page.strokes)
        byId.insert(stroke.id, &stroke);

    // And those that the network finds. Like the app, it also says how a line has to be turned
    QElapsedTimer timer;
    timer.start();
    const QVector<InkLineFinder::Line> lines = InkLineFinder().find(page.strokes);
    sum.msNet = double(timer.nsecsElapsed()) / 1e6;
    QHash<QString, double> slopeOf;
    for (const InkLineFinder::Line& line : lines) {
        for (const int i : line.strokes)
            slopeOf.insert(page.strokes[i].id, line.slope);
    }
    const auto level = [&](QVector<VectorStroke> ink) {
        QVector<double> slopes;
        for (const VectorStroke& stroke : std::as_const(ink))
            slopes.append(slopeOf.value(stroke.id, 0));
        std::sort(slopes.begin(), slopes.end());
        const double slope = slopes.isEmpty() ? 0 : slopes[slopes.size() / 2];
        const double along = 1 / std::sqrt(1 + slope * slope), across = slope * along;
        for (VectorStroke& stroke : ink) {
            for (StrokePoint& point : stroke.points)
                point.pos = {point.pos.x() * along + point.pos.y() * across, point.pos.y() * along - point.pos.x() * across};
            stroke.updateBoundingBox();
        }
        return ink;
    };

    // Lines that are given
    QVector<QString> given(page.lines.size());
    engine.setOneLine(true);
    for (int i = 0; i < page.lines.size(); ++i) {
        QVector<VectorStroke> ink;
        for (const VectorStroke& stroke : page.strokes) {
            if (page.lines[i].strokes.contains(stroke.id))
                ink.append(stroke);
        }
        engine.clearStrokes();
        timer.start();
        engine.addStrokes(level(ink));
        given[i] = joined(engine.analyze());
        sum.ms += double(timer.nsecsElapsed()) / 1e6;
    }
    engine.setOneLine(false);

    if (onlyGiven()) {
        for (int i = 0; i < page.lines.size(); ++i) {
            const QString want = plain(page.lines[i].text, page.lines[i].math);
            sum.lines += 1;
            sum.letters += int(want.size());
            sum.wrongGiven += qMin(int(want.size()), distance(plain(given[i], page.lines[i].math), want));
            details.append(QJsonObject{{"page", page.name}, {"want", page.lines[i].text}, {"given", given[i]}});
        }
        return sum;
    }

    // Lines that are found. A canvas is read tile by tile, as the app does it
    QMap<QPair<int, int>, QVector<VectorStroke>> places;
    for (const VectorStroke& stroke : page.strokes) {
        const QPointF p = stroke.points.first().pos;
        places[page.canvas ? qMakePair(int(std::floor(p.y() / 1024)), int(std::floor(p.x() / 1024))) : qMakePair(0, 0)].append(stroke);
    }
    QVector<OcrEngine::Result> found;
    timer.start();
    for (const auto& ink : std::as_const(places)) {
        engine.clearStrokes();
        engine.addStrokes(ink);
        found += engine.analyze();
    }
    sum.msPage = double(timer.nsecsElapsed()) / 1e6;
    engine.clearStrokes();

    // And with the lines of the network
    QVector<OcrEngine::Result> byNetwork;
    engine.setOneLine(true);
    for (const InkLineFinder::Line& line : lines) {
        QVector<VectorStroke> ink;
        OcrEngine::Result result;
        for (const int i : line.strokes) {
            ink.append(page.strokes[i]);
            result.sourceStrokeIds.append(page.strokes[i].id);
        }
        engine.clearStrokes();
        engine.addStrokes(level(ink));
        result.text = joined(engine.analyze());
        byNetwork.append(result);
    }
    engine.setOneLine(false);
    engine.clearStrokes();

    const auto compare = [&](QVector<OcrEngine::Result> results, int& exactLines, int& wrong, QVector<QString>& texts, QVector<bool>& exacts) {
        // Each result belongs to the line that most of its strokes are from
        QVector<QVector<OcrEngine::Result>> partsOf(page.lines.size());
        for (OcrEngine::Result& result : results) {
            QMap<int, int> votes;
            for (const QString& id : std::as_const(result.sourceStrokeIds))
                ++votes[page.lineOf.value(id, -1)];
            int best = -1, most = 0;
            for (auto it = votes.cbegin(); it != votes.cend(); ++it) {
                if (it.value() > most) {
                    most = it.value();
                    best = it.key();
                }
            }
            if (best < 0)
                continue;
            result.boundingRect = inkOf(result.sourceStrokeIds, byId);
            partsOf[best].append(result);
        }
        for (int i = 0; i < page.lines.size(); ++i) {
            const Line& line = page.lines[i];
            auto& parts = partsOf[i];
            std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.boundingRect.left() < b.boundingRect.left(); });
            QSet<QString> all;
            int count = 0;
            bool apart = true;
            for (int k = 0; k < parts.size(); ++k) {
                count += parts[k].sourceStrokeIds.size();
                for (const QString& id : std::as_const(parts[k].sourceStrokeIds))
                    all.insert(id);
                apart = apart && (k == 0 || parts[k - 1].boundingRect.right() < parts[k].boundingRect.left());
            }
            const bool exact = apart && count == line.strokes.size() && all == line.strokes;
            const QString want = plain(line.text, line.math);
            const QString text = joined(parts);
            exactLines += exact;
            wrong += qMin(int(want.size()), distance(plain(text, line.math), want));
            texts.append(text);
            exacts.append(exact);
        }
    };
    QVector<QString> foundTexts, netTexts;
    QVector<bool> foundExact, netExact;
    compare(found, sum.exact, sum.wrongFound, foundTexts, foundExact);
    compare(byNetwork, sum.netExact, sum.wrongNet, netTexts, netExact);
    QVector<QString> quickTexts, thoroughTexts;
    if (thorough) {
        const auto read = thorough->read(page, sum);
        int count = 0, wrong = 0;
        QVector<bool> exacts;
        compare(read.first, count, wrong, quickTexts, exacts);
        compare(read.second, count, wrong, thoroughTexts, exacts);
    }
    for (int i = 0; i < page.lines.size(); ++i) {
        const Line& line = page.lines[i];
        const QString want = plain(line.text, line.math);
        sum.lines += 1;
        sum.letters += int(want.size());
        sum.wrongGiven += qMin(int(want.size()), distance(plain(given[i], line.math), want));
        QJsonObject detail{{"page", page.name}, {"want", line.text}, {"given", given[i]}, {"found", foundTexts[i]}, {"exact", bool(foundExact[i])},
                           {"network", netTexts[i]}, {"networkExact", bool(netExact[i])}};
        if (thorough) {
            const QString truth = plainer(line.text, line.math);
            const int quick = qMin(int(truth.size()), distance(plainer(quickTexts[i], line.math), truth));
            const int large = qMin(int(truth.size()), distance(plainer(thoroughTexts[i], line.math), truth));
            sum.plainLetters += int(truth.size());
            sum.wrongQuick += quick;
            sum.wrongThorough += large;
            sum.better += large < quick;
            sum.worse += large > quick;
            detail["quick"] = quickTexts[i];
            detail["thorough"] = thoroughTexts[i];
            detail["wrong"] = QJsonArray{quick, large, int(truth.size())};
        }
        details.append(detail);
    }
    return sum;
}

inline int run(const QString& folder, const QString& resultFile)
{
    std::unique_ptr<OcrEngine> engine = OcrEngine::createBest();
    if (!engine || !engine->isAvailable()) {
        printf("No engine for handwriting in this build\n");
        return 1;
    }
    const QStringList languages = engine->availableLanguages();
    engine->setAlso(QString::fromLocal8Bit(qgetenv("OCR_ALSO")).split(QLatin1Char(','), Qt::SkipEmptyParts));
    QString text = QStringLiteral("engine: %1\nlanguages: %2\n").arg(engine->engineId(), languages.size() > 40 ? QString::number(languages.size()) : languages.join(QStringLiteral(", ")));

    QVector<Page> pages;
    const QStringList files = QDir(folder).entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString& file : files) {
        Page page;
        if (loadPage(QDir(folder).filePath(file), page))
            pages.append(page);
        else
            text += QStringLiteral("can't read %1\n").arg(file);
    }
    if (pages.isEmpty()) {
        printf("No pages in %s\n", qPrintable(folder));
        return 1;
    }
    // Changing the language loads something, so one after the other
    std::stable_sort(pages.begin(), pages.end(), [](const Page& a, const Page& b) { return a.lang < b.lang; });

    const std::unique_ptr<Thorough> thorough = Thorough::fromEnvironment();
    const double before = peakMegabytes();
    QMap<QString, Sum> byKind;
    QMap<QString, QString> used;
    Sum all;
    QJsonArray details;
    QString language;
    for (const Page& page : std::as_const(pages)) {
        if (!used.contains(page.lang)) {
            used[page.lang] = languageFor(page.lang, languages);
            engine->setLanguage(used[page.lang].isEmpty() ? QStringLiteral("auto") : used[page.lang]);
            QJsonArray warm;
            QElapsedTimer timer;
            timer.start();
            readPage(*engine, page, warm);  // the first time it loads its model
            if (used.size() == 1)
                text += QStringLiteral("the first page with loading: %1 ms, %2 lines\n").arg(timer.elapsed()).arg(page.lines.size());
        }
        const Sum sum = readPage(*engine, page, details, thorough.get());
        const QString failure = engine->takeFailure();
        if (!failure.isEmpty())
            text += QStringLiteral("%1: %2\n").arg(page.name, failure);
        const QString kind = page.layout == QLatin1String("plain") ? page.lang + QLatin1Char(' ') + page.style : page.layout + QLatin1Char(' ') + page.lang;
        byKind[kind].add(sum);
        if (page.layout != QLatin1String("math"))
            all.add(sum);
    }
    if (thorough && !thorough->failure.isEmpty())
        text += QStringLiteral("the large model failed: %1\n").arg(thorough->failure);
    for (auto it = used.cbegin(); it != used.cend(); ++it)
        text += QStringLiteral("%1: %2\n").arg(it.key(), it.value().isEmpty() ? QStringLiteral("not known, left to the engine") : it.value());
    text += QStringLiteral("\n%1 %2 %3 %4 %5 %6").arg(QStringLiteral("pages"), -22).arg(QStringLiteral("lines"), 5).arg(QStringLiteral("exact"), 9)
                .arg(QStringLiteral("given"), 11).arg(QStringLiteral("found"), 11).arg(QStringLiteral("ms"), 8) + QStringLiteral("     network: exact, wrong")
        + (thorough ? QStringLiteral("     quick, thorough, better, worse, a line\n") : QStringLiteral("\n"));
    for (auto it = byKind.cbegin(); it != byKind.cend(); ++it)
        text += it.value().row(it.key()) + QLatin1Char('\n');
    text += all.row(QStringLiteral("all but formulas")) + QLatin1Char('\n');
    text += QStringLiteral("memory: %1 MB before, %2 MB at most\n").arg(before, 0, 'f', 0).arg(peakMegabytes(), 0, 'f', 0);
    fputs(text.toUtf8().constData(), stdout);
    fflush(stdout);

    if (!resultFile.isEmpty()) {
        QJsonObject kinds;
        for (auto it = byKind.cbegin(); it != byKind.cend(); ++it) {
            const Sum& s = it.value();
            kinds[it.key()] = QJsonArray{s.lines, s.exact, s.letters, s.wrongGiven, s.wrongFound, s.ms, s.msPage, s.netExact, s.wrongNet, s.msNet};
        }
        QFile file(resultFile);
        if (!file.open(QIODevice::WriteOnly)) {
            printf("Can't write %s\n", qPrintable(resultFile));
            return 1;
        }
        file.write(QJsonDocument(QJsonObject{{"engine", engine->engineId()}, {"text", text}, {"kinds", kinds}, {"lines", details}, {"pieces", thorough ? thorough->pieces : QJsonArray()}}).toJson());
    }
    return 0;
}

} // namespace OcrBench
