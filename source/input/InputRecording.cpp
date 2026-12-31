// ============================================================================
// InputRecording - Implementation
// ============================================================================

#include "InputRecording.h"

#include <QEvent>
#include <QFile>
#include <QSaveFile>

namespace {

constexpr const char* kFirstLine = "speedynote-input 1";

const char* const kPlatforms[] = {"other", "android", "ios", "macos"};
const char* const kFrames[] = {"begin", "update", "end", "cancel"};
const char* const kStates[] = {"pressed", "updated", "stationary", "released"};
const char* const kKinds[] = {"touch", "pen", "mouse", "wheel", "pinch", "key", "notice", "resize"};

QString number(qreal value)
{
    QString text = QString::number(value, 'f', 3);
    while (text.endsWith(QLatin1Char('0'))) text.chop(1);
    if (text.endsWith(QLatin1Char('.'))) text.chop(1);
    return text == QLatin1String("-0") ? QStringLiteral("0") : text;
}
QString pair(QPointF p) { return number(p.x()) + QLatin1Char(',') + number(p.y()); }

/// Index of @p word in a list of names, or -1.
template <size_t N>
int indexOf(const char* const (&names)[N], const QString& word)
{
    for (size_t i = 0; i < N; ++i) {
        if (word == QLatin1String(names[i])) return int(i);
    }
    return -1;
}

/// "press", "move" or "release"
QString pointerWord(int type)
{
    switch (type) {
        case QEvent::TabletPress:
        case QEvent::MouseButtonPress:
        case QEvent::KeyPress: return QStringLiteral("press");
        case QEvent::TabletRelease:
        case QEvent::MouseButtonRelease:
        case QEvent::KeyRelease: return QStringLiteral("release");
        default: return QStringLiteral("move");
    }
}

using Step = InputRecording::Step;

QString lineOf(const Step& step)
{
    QStringList words{number(step.ns / 1.0e6), QLatin1String(kKinds[step.kind])};
    const auto field = [&words](const char* name, const QString& value) {
        words << QLatin1String(name) + QLatin1Char('=') + value;
    };
    const auto flags = [&](const Step& s) {
        if (s.button) field("button", QString::number(s.button));
        if (s.buttons) field("buttons", QString::number(s.buttons));
        if (s.modifiers) field("mod", QString::number(s.modifiers));
    };
    switch (step.kind) {
        case Step::Touch:
            words << QLatin1String(kFrames[step.touch.kind]);
            if (step.touch.stamp) field("at", QString::number(step.touch.stamp));
            if (step.touch.touchpad) words << QStringLiteral("touchpad");
            if (step.fingers.ageMs >= 0) {
                field("native", QStringLiteral("%1,%2").arg(step.fingers.count).arg(step.fingers.ageMs)
                                    + (step.fingers.positions ? QLatin1Char(',') + pair(step.fingers.first)
                                                                    + QLatin1Char(',') + pair(step.fingers.second)
                                                              : QString()));
            }
            for (const TouchFrame::Point& p : step.touch.points) {
                words << QStringLiteral("%1:%2:%3:%4").arg(p.id).arg(QLatin1String(kStates[p.state]),
                                                                    pair(p.pos), number(p.pressure));
            }
            break;
        case Step::Pen:
            words << pointerWord(step.type) << pair(step.pos);
            field("p", number(step.pressure));
            flags(step);
            if (!step.tilt.isNull()) field("tilt", pair(step.tilt));
            if (step.rotation != 0.0) field("rot", number(step.rotation));
            if (step.eraserTip) words << QStringLiteral("eraser");
            if (step.penIsEraser) words << QStringLiteral("native-eraser");
            break;
        case Step::Mouse:
            words << pointerWord(step.type) << pair(step.pos);
            flags(step);
            if (step.source) field("source", QString::number(step.source));
            if (step.finger) words << QStringLiteral("finger");
            break;
        case Step::Wheel:
            words << pair(step.pos);
            if (!step.angle.isNull()) field("angle", pair(step.angle));
            if (!step.pixels.isNull()) field("pixels", pair(step.pixels));
            if (step.phase) field("phase", QString::number(step.phase));
            flags(step);
            break;
        case Step::Pinch:
            words << pair(step.pos);
            field("type", QString::number(step.type));
            field("value", QString::number(step.value, 'g', 9));
            break;
        case Step::Key:
            words << pointerWord(step.type);
            field("key", QString::number(step.key));
            flags(step);
            if (step.repeated) words << QStringLiteral("repeated");
            break;
        case Step::Notice:
            words << step.text;
            break;
        case Step::Resize:
            words << QStringLiteral("%1,%2").arg(step.size.width()).arg(step.size.height());
            break;
    }
    return words.join(QLatin1Char(' '));
}

bool toPair(const QString& text, QPointF* p)
{
    const QStringList parts = text.split(QLatin1Char(','));
    bool x = false;
    bool y = false;
    if (parts.size() == 2) *p = QPointF(parts[0].toDouble(&x), parts[1].toDouble(&y));
    return x && y;
}

bool stepOf(const QString& line, Step* step)
{
    QStringList words = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    bool ok = false;
    if (words.size() < 3) return false;
    step->ns = qRound64(words.takeFirst().toDouble(&ok) * 1.0e6);
    const int kind = indexOf(kKinds, words.takeFirst());
    if (!ok || kind < 0) return false;
    step->kind = Step::Kind(kind);

    // What comes first is not named
    const QString first = words.takeFirst();
    const auto takePos = [&] { return !words.isEmpty() && toPair(words.takeFirst(), &step->pos); };
    const auto pointerType = [&first](int press, int move, int release) {
        return first == QLatin1String("press") ? press : first == QLatin1String("release") ? release : move;
    };
    QPointF p;
    switch (step->kind) {
        case Step::Touch: {
            const int frame = indexOf(kFrames, first);
            if (frame < 0) return false;
            step->touch.kind = TouchFrame::Kind(frame);
            break;
        }
        case Step::Pen:
            step->type = pointerType(QEvent::TabletPress, QEvent::TabletMove, QEvent::TabletRelease);
            if (!takePos()) return false;
            break;
        case Step::Mouse:
            step->type = pointerType(QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease);
            if (!takePos()) return false;
            break;
        case Step::Key:
            step->type = pointerType(QEvent::KeyPress, QEvent::KeyPress, QEvent::KeyRelease);
            break;
        case Step::Wheel:
        case Step::Pinch:
            if (!toPair(first, &step->pos)) return false;
            break;
        case Step::Notice:
            step->text = first;
            break;
        case Step::Resize:
            if (!toPair(first, &p)) return false;
            step->size = p.toPoint().isNull() ? QSize() : QSize(qRound(p.x()), qRound(p.y()));
            break;
    }

    for (const QString& word : words) {
        const int eq = int(word.indexOf(QLatin1Char('=')));
        const QString name = eq < 0 ? word : word.left(eq);
        const QString value = eq < 0 ? QString() : word.mid(eq + 1);
        if (name == QLatin1String("touchpad")) step->touch.touchpad = true;
        else if (name == QLatin1String("eraser")) step->eraserTip = true;
        else if (name == QLatin1String("native-eraser")) step->penIsEraser = true;
        else if (name == QLatin1String("finger")) step->finger = true;
        else if (name == QLatin1String("repeated")) step->repeated = true;
        else if (name == QLatin1String("at")) step->touch.stamp = value.toLongLong();
        else if (name == QLatin1String("p")) step->pressure = value.toDouble();
        else if (name == QLatin1String("rot")) step->rotation = value.toDouble();
        else if (name == QLatin1String("button")) step->button = value.toInt();
        else if (name == QLatin1String("buttons")) step->buttons = value.toInt();
        else if (name == QLatin1String("mod")) step->modifiers = value.toInt();
        else if (name == QLatin1String("source")) step->source = value.toInt();
        else if (name == QLatin1String("phase")) step->phase = value.toInt();
        else if (name == QLatin1String("type")) step->type = value.toInt();
        else if (name == QLatin1String("value")) step->value = value.toDouble();
        else if (name == QLatin1String("key")) step->key = value.toInt();
        else if (name == QLatin1String("tilt")) { if (!toPair(value, &step->tilt)) return false; }
        else if (name == QLatin1String("angle")) { if (!toPair(value, &p)) return false; step->angle = p.toPoint(); }
        else if (name == QLatin1String("pixels")) { if (!toPair(value, &p)) return false; step->pixels = p.toPoint(); }
        else if (name == QLatin1String("native")) {
            const QStringList parts = value.split(QLatin1Char(','));
            if (parts.size() != 2 && parts.size() != 6) return false;
            step->fingers.count = parts[0].toInt();
            step->fingers.ageMs = parts[1].toLongLong();
            if (parts.size() == 6) {
                step->fingers.positions = true;
                step->fingers.first = QPointF(parts[2].toDouble(), parts[3].toDouble());
                step->fingers.second = QPointF(parts[4].toDouble(), parts[5].toDouble());
            }
        } else {
            const QStringList parts = word.split(QLatin1Char(':'));
            TouchFrame::Point point;
            const int state = parts.size() == 4 ? indexOf(kStates, parts[1]) : -1;
            if (step->kind != Step::Touch || state < 0 || !toPair(parts[2], &point.pos)) return false;
            point.id = parts[0].toInt();
            point.state = TouchFrame::State(state);
            point.pressure = parts[3].toDouble();
            step->touch.points.append(point);
        }
    }
    return true;
}

} // namespace

QByteArray InputRecording::toText() const
{
    QStringList lines{QLatin1String(kFirstLine),
                      QStringLiteral("device ") + device,
                      QStringLiteral("gesture ") + gesture,
                      QStringLiteral("platform ") + QLatin1String(kPlatforms[int(platform)]),
                      QStringLiteral("view %1,%2 pan %3 zoom %4")
                          .arg(viewSize.width()).arg(viewSize.height())
                          .arg(pair(startPan), number(startZoom))};
    for (const Step& step : steps) {
        lines << lineOf(step);
        for (const QString& result : step.results) {
            lines << QStringLiteral("= ") + result;
        }
    }
    return lines.join(QLatin1Char('\n')).toUtf8() + '\n';
}

bool InputRecording::fromText(const QByteArray& text, InputRecording* recording, QString* error)
{
    *recording = InputRecording();
    const QStringList lines = QString::fromUtf8(text).split(QLatin1Char('\n'));
    const auto fail = [&](int i) {
        *error = QStringLiteral("line %1: %2").arg(i + 1).arg(lines.value(i));
        return false;
    };
    if (lines.value(0) != QLatin1String(kFirstLine)) return fail(0);
    for (int i = 1; i < lines.size(); ++i) {
        const QString& line = lines[i];
        if (line.isEmpty()) continue;
        const QString word = line.section(QLatin1Char(' '), 0, 0);
        const QString rest = line.section(QLatin1Char(' '), 1);
        if (word == QLatin1String("=")) {
            if (recording->steps.isEmpty()) return fail(i);
            recording->steps.last().results << rest;
        } else if (word == QLatin1String("device")) {
            recording->device = rest;
        } else if (word == QLatin1String("gesture")) {
            recording->gesture = rest;
        } else if (word == QLatin1String("platform")) {
            const int platform = indexOf(kPlatforms, rest);
            if (platform < 0) return fail(i);
            recording->platform = InputSystem::Platform(platform);
        } else if (word == QLatin1String("view")) {
            const QStringList parts = rest.split(QLatin1Char(' '));
            QPointF size;
            if (parts.size() != 5 || !toPair(parts[0], &size) || !toPair(parts[2], &recording->startPan)) {
                return fail(i);
            }
            recording->viewSize = QSize(qRound(size.x()), qRound(size.y()));
            recording->startZoom = parts[4].toDouble();
        } else {
            Step step;
            if (!stepOf(line, &step)) return fail(i);
            recording->steps << step;
        }
    }
    if (recording->viewSize.isEmpty() || recording->startZoom <= 0.0) {
        *error = QStringLiteral("no view");
        return false;
    }
    return true;
}

bool InputRecording::save(const QString& path) const
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(toText()) > 0 && file.commit();
}

bool InputRecording::load(const QString& path, InputRecording* recording, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return false;
    }
    return fromText(file.readAll(), recording, error);
}
