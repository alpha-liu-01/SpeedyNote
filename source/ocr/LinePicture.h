#pragma once

// ============================================================================
// LinePicture - a line of handwriting, drawn for LineReader
// ============================================================================
// The network reads pictures of lines that are 48 pixels high. How a line is put into that
// height matters more than anything else: the small letters have to be large enough. So
// the height is measured from them, and what goes far beyond them, like long loops, is cut
// off rather than making everything else small.
//
// Colour, thickness and pressure of the pen don't matter.
//
// The same strokes give the same pixels on every device: only + - * / and roots are used.
// The line has to be level already (InkReader does that).
// ============================================================================

#include <vector>

struct LinePicture {
    static constexpr int kHeight = 48;

    struct Point { double x, y; };
    using Stroke = std::vector<Point>;

    /// How far above and below the small letters it goes, in their height. These numbers, and
    /// those in the .cpp, were found by trying, on made-up pages and on real notes
    static constexpr double kReach = 1.3;
    /// For a second look at a line that couldn't be read for sure
    static constexpr double kCloser = 0.8;

    int width = 0;
    std::vector<float> ink;     ///< Row by row. 0: paper, 1: ink
    std::vector<int> strokes;   ///< Which of the line are in it
    double left = 0;            ///< Where its first pixel is, along the line
    double scale = 1;           ///< Pixels for each step along the line

    double along(double pixel) const { return left + pixel / scale; }

    /// One after the other, from left to right. Empty, if there is no ink
    static std::vector<LinePicture> of(const std::vector<Stroke>& line, double reach = kReach);

    /// The small letters of a line: between which heights most of the ink is
    struct Small {
        double top = 0, bottom = 0;
        double height() const { return bottom - top; }
    };
    static Small smallLetters(const std::vector<Stroke>& line);
};
