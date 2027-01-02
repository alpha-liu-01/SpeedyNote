#pragma once

// ============================================================================
// SnbxPickerAndroid - lets the user choose exported notebooks and other files with Android's own picker
// ============================================================================
// ImportHelper.java copies them to the app's storage ("imports") first. Whoever gets them
// deletes these copies.
// ============================================================================

#include <QStringList>

#include <functional>

#ifdef Q_OS_ANDROID

namespace SnbxPickerAndroid {

using Picked = std::function<void(const QStringList& files)>;

/// Returns at once. @p done is called on Qt's thread, or never if the user cancels.
void pickSnbxFiles(const Picked& done);
/// The same for files with one of these @p suffixes. For one with another suffix there is a path, too, but
/// it isn't copied: whoever asked can say what is wrong with it.
void pickFiles(const QStringList& suffixes, const Picked& done);

} // namespace SnbxPickerAndroid

#endif // Q_OS_ANDROID
