#pragma once

// ============================================================================
// HandFonts - the two fonts for handwriting that are in every package, and the user's own
// ============================================================================
// One for Latin, Greek and Cyrillic letters, and one for Chinese and Japanese signs, which
// stands in wherever the first one has no sign. A text box only names the first one.
// They are loaded when something is to be drawn with them (resources/fonts/README.md).
// Font files in the folder "fonts" of the app's data are loaded, too, as soon as text names a font
// or somebody looks at the list. A file that isn't a font is left out.
//
// Usable on any thread.
// ============================================================================

#include <QString>
#include <QStringList>

namespace HandFonts {

/// What a text box names
QString family();
/// The same font with those that stand in for it: ours for Chinese, behind our other one and the
/// user's own. For those of the system just that one. Loads what is needed.
QStringList families(const QString& font);
/// So that they are in lists of fonts
void load();

/// The families in the user's folder, sorted
QStringList own();
QString userFolder();
void setUserFolder(const QString& folder);  ///< Tests. Empty: the usual one. What was there is forgotten.

} // namespace HandFonts
