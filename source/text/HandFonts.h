#pragma once

// ============================================================================
// HandFonts - the two fonts for handwriting that are in every package
// ============================================================================
// One for Latin, Greek and Cyrillic letters, and one for Chinese and Japanese signs, which
// stands in wherever the first one has no sign. A text box only names the first one.
// They are loaded when something is to be drawn with them (resources/fonts/README.md).
//
// Usable on any thread.
// ============================================================================

#include <QString>
#include <QStringList>

namespace HandFonts {

/// What a text box names
QString family();
/// The same font with those that stand in for it. For others just that one. Loads it if it is ours.
QStringList families(const QString& font);
/// So that they are in lists of fonts
void load();

} // namespace HandFonts
