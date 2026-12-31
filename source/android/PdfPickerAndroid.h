#pragma once

// ============================================================================
// PdfPickerAndroid - lets the user choose a PDF with Android's own picker
// ============================================================================
// Android lends the file only for a moment, so PdfFileHelper.java copies it to the app's
// storage ("pdfs") first.
// ============================================================================

#include <QString>

#include <functional>

#ifdef Q_OS_ANDROID

namespace PdfPickerAndroid {

using Picked = std::function<void(const QString& file)>;

/// Returns at once. @p done is called on Qt's thread, or never if the user cancels.
void pickPdfFile(const Picked& done);

} // namespace PdfPickerAndroid

#endif // Q_OS_ANDROID
