#pragma once

// ============================================================================
// DarkPaper - how paper and ink look in the dark (beta1 8.3)
// ============================================================================
// Dark is only a way of showing a page, nothing in the file changes:
//
//   light paper                 dark, with the same tint
//   ink and text on it          lightness turned around, colour kept
//   markers on it               the same colour, but thinner where it is bright: light
//                               text has to be readable below them
//   dark paper, and ink on it   as they are
//   PDF pages                   turned around by the PDF tiles, their pictures not
//   photos                      as they are
//   exported, printed           as stored
//
// Everything that shows a page takes its colours from here: both canvases, small
// pictures of pages, the map of a canvas, and the pens in the tray.
// ============================================================================

#include <QColor>

class Page;

/// What a view darkens.
struct DarkMode {
    bool paper = false;  ///< Light paper, and the ink on whatever is darkened
    bool pdf = false;    ///< Pages of PDFs
    bool operator==(const DarkMode& o) const { return paper == o.paper && pdf == o.pdf; }
    bool operator!=(const DarkMode& o) const { return !(*this == o); }
};

namespace DarkPaper {

/// Lightness turned around, hue and strength kept. Twice gives exactly the same colour again.
QColor turned(const QColor& color);
/// Ink as it is shown: turned(), but see-through ink in its own colour and thinner.
QColor ink(const QColor& color);
/// What lies behind text, like turned(), but not darker than the paper: a white box can't
/// be told from it.
QColor ground(const QColor& color);
/// Dark paper stays as it is.
QColor paper(const QColor& color);
/// Lines and squares on paper that is darkened
QColor lines(const QColor& color);

} // namespace DarkPaper

/// How one page is shown.
struct PaperLook {
    bool dark = false;    ///< It looks dark, whether it is or is only shown so
    bool turned = false;  ///< It is light: its ink is shown turned around

    QColor ink(const QColor& stored) const { return turned ? DarkPaper::ink(stored) : stored; }
    /// What to store so that it is shown as @p seen
    QColor stored(const QColor& seen) const { return turned && seen.alpha() == 255 ? DarkPaper::turned(seen) : seen; }
    bool operator==(const PaperLook& o) const { return dark == o.dark && turned == o.turned; }
    bool operator!=(const PaperLook& o) const { return !(*this == o); }

    static PaperLook of(const Page& page, DarkMode mode);
    static PaperLook ofPaper(const QColor& paper, DarkMode mode);
    static PaperLook ofPdf(DarkMode mode) { return {mode.pdf, mode.pdf && mode.paper}; }
};
