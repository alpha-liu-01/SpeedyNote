#pragma once

// ============================================================================
// LineReader - reads the picture of a line of handwriting
// ============================================================================
// A network of 10 MB that is part of the program: PP-OCRv6 small by PaddlePaddle (Apache
// 2.0), for Latin letters, Chinese and Japanese, also mixed in one line. It runs on the
// processor with one thread, on every system, and needs nothing else. tools/reader says
// how its file is made.
//
// Other scripts have files of their own, which aren't in the program (setAlso). Each of them
// looks at the line first, and the program's only if none finds its script there.
//
// Then LineWords looks for words in what it says.
//
// It is loaded when the first line is read. Not for more than one thread at a time.
// ============================================================================

#include "LinePicture.h"
#include "LineWords.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

class LineReader
{
public:
    LineReader();
    ~LineReader();
    LineReader(const LineReader&) = delete;
    LineReader& operator=(const LineReader&) = delete;

    struct Character {
        QString text;             ///< One, which may be two QChar. Or a space
        double from = 0, to = 0;  ///< Along the line
        double sure = 1;          ///< 0 to 1
        bool mayHaveDots = false; ///< An a, o or u that the network could also take for ä, ö or ü
    };
    struct Word {                 ///< Or a single character of Chinese and Japanese, as InkWords::split()
        QString text;
        QVector<Character> characters;
        double sure = 1;          ///< As its least sure character
        bool apart = false;       ///< There is a space before it
        QStringList others;       ///< What else it may be, the likeliest first
    };
    /// Files of further scripts, made like the one in the program. One that is missing or broken is
    /// left out, see broken()
    void setAlso(const QStringList& files);
    QStringList broken() const { return m_broken; }

    /// Reads strokes that are one line, and level. Empty if there is nothing to read.
    /// failed() says whether that is so because something is broken
    QVector<Word> read(const std::vector<LinePicture::Stroke>& line);
    bool failed() const { return m_failed; }

    /// Asked before each picture that the network looks at. False: read() gives nothing
    void setPause(std::function<bool()> pause) { m_pause = std::move(pause); }

    /// Gives back the memory (some 50 MB). The next line loads it again.
    void unload();
    bool isLoaded() const { return !m_nets.empty(); }

private:
    struct Net;
    using Choice = LineWords::Choice;
    struct Sign : Character {
        int first = 0, last = 0;  ///< Columns of what the network said
    };
    /// Of a picture
    struct Reading {
        std::vector<std::vector<Choice>> columns;  ///< The likeliest signs of each
        QVector<Sign> signs;
        double doubt = 0;                          ///< The sum over the columns, 0 is none
        const Net* net = nullptr;                  ///< Who says so
        LinePicture place;                         ///< Without its pixels
        std::vector<LineWords::Word> words;        ///< What is known about its words. Signs as in `signs`
        double sure() const;                       ///< On average
    };
    bool load();
    static std::unique_ptr<Net> make(const unsigned char* data, size_t size);
    static double doubt(const std::vector<Reading>& readings);  ///< For each sign
    Reading look(const Net& net, const LinePicture& picture);
    std::vector<Reading> look(const Net& net, const std::vector<LinePicture::Stroke>& line, const LinePicture& picture);
    std::vector<Reading> look(const std::vector<LinePicture::Stroke>& line, const LinePicture& picture);
    void useWords(std::vector<Reading>& line);
    static void findPlaces(Reading& reading);
    QStringList others(const Reading& reading, int from, int to) const;

    std::vector<std::unique_ptr<Net>> m_nets;  ///< That of the program first
    std::unique_ptr<LineWords> m_words;        ///< For that one
    QStringList m_also, m_broken;
    std::function<bool()> m_pause;
    bool m_failed = false, m_stopped = false;
};
