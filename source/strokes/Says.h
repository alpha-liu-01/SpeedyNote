#pragma once

// ============================================================================
// Says - what a person typed for a piece of ink
// ============================================================================
// If handwriting is read wrong, the user types what it says. That is kept in the
// strokes of the word themselves, in their field "says" (docs/FORMAT_V4.md), so it
// goes with them: moved, copied, undone, brought by sync, and also through older
// versions of SpeedyNote.
//
// All strokes of a word have the same note, with an id of the word and how many they
// are. It counts as long as all of them are there. See InkReader.
// ============================================================================

#include "VectorStroke.h"

#include <QHash>

struct Says {
    QString text;     ///< Empty: it isn't writing. May end with a space that was typed
    QString word;     ///< Id. Within a line, it is that of the line with a number, see wordIn()
    int strokes = 0;  ///< On a canvas: joined ones, not pieces. 0: as many as there are
    QString line;     ///< Of all words that were typed together. May be empty

    bool isValid() const { return !word.isEmpty(); }
    bool operator==(const Says& o) const { return text == o.text && word == o.word && strokes == o.strokes && line == o.line; }
    bool operator!=(const Says& o) const { return !(*this == o); }

    /// Id of a word of a line. They sort as they were typed
    static QString wordIn(const QString& line, int number) { return line + QStringLiteral(".%1").arg(number, 4, 10, QLatin1Char('0')); }

    static QString field() { return QStringLiteral("says"); }
    /// Quick, for nearly all strokes that have none
    static bool isOn(const VectorStroke& stroke) { return !stroke.unknown.isEmpty() && stroke.unknown.contains(QLatin1String("says")); }
    static Says of(const VectorStroke& stroke)
    {
        if (!isOn(stroke)) {
            return {};
        }
        const QJsonObject o = stroke.unknown.value(QLatin1String("says")).toObject();
        return {o.value(QLatin1String("text")).toString(), o.value(QLatin1String("word")).toString(),
                o.value(QLatin1String("strokes")).toInt(), o.value(QLatin1String("line")).toString()};
    }
    /// One that isn't valid takes the field away.
    void writeTo(VectorStroke& stroke) const
    {
        if (isValid()) {
            QJsonObject o{{QStringLiteral("text"), text}, {QStringLiteral("word"), word}};
            if (strokes > 0) {
                o[QStringLiteral("strokes")] = strokes;
            }
            if (!line.isEmpty()) {
                o[QStringLiteral("line")] = line;
            }
            stroke.unknown[field()] = o;
        } else {
            stroke.unknown.remove(field());
        }
    }

    /// For strokes that are copied or moved: each word and line gets another id. So what is
    /// left of a word, or of a line, doesn't belong to them any more. Use one for all that are copied together.
    class NewWords {
    public:
        void rename(VectorStroke& copy)
        {
            if (!copy.was.isEmpty()) {
                copy.was = copy.was.withId(NewId::make());  // the ink below it is another one, too
            }
            Says says = of(copy);
            if (says.isValid()) {
                const QString line = another(says.line);
                const bool isInLine = !line.isEmpty() && says.word.startsWith(says.line + QLatin1Char('.'));
                says.word = isInLine ? line + says.word.mid(says.line.size()) : another(says.word);
                says.line = line;
                says.writeTo(copy);
            }
        }
    private:
        QString another(const QString& id)
        {
            QString& now = m_ids[id];
            if (now.isEmpty() && !id.isEmpty()) {
                now = NewId::make();
            }
            return now;
        }
        QHash<QString, QString> m_ids;
    };
};
