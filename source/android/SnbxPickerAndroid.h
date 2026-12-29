#pragma once

// ============================================================================
// SnbxPickerAndroid - lets the user choose exported notebooks with Android's own picker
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

} // namespace SnbxPickerAndroid

#endif // Q_OS_ANDROID
