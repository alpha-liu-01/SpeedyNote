#pragma once

#include <QStringList>

namespace SnbxPickerAndroid {

/// Copies what the user picks into the app and waits for it. Empty if they cancel.
QStringList pickSnbxFiles();

} // namespace SnbxPickerAndroid
