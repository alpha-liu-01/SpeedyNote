#pragma once

/**
 * @file IOSPlatformHelper.h
 * @brief iOS platform-specific helper utilities.
 *
 * Provides C++ wrappers for iOS-specific functionality that requires
 * Objective-C++ (UIKit, Foundation) APIs:
 * - System font
 *
 * Used through IOSServices.
 */

#include <QtGlobal>

class QApplication;

namespace IOSPlatformHelper {

/**
 * @brief Apply iOS-appropriate default fonts.
 *
 * Sets San Francisco (the iOS system font) as the application default
 * with appropriate sizing for iPad screens.
 *
 * @param app The QApplication instance.
 */
void applyFonts(QApplication& app);

/**
 * @brief Remove Qt's QIOSTapRecognizer to prevent a use-after-free crash.
 *
 * Qt's iOS text input overlay installs a QIOSTapRecognizer on the root
 * UIView. This recognizer dispatches blocks asynchronously to show the
 * edit menu (copy/paste). If the window is destroyed before the block
 * runs, QPlatformWindow::window() dereferences a stale pointer (SIGSEGV).
 *
 * SpeedyNote is a stylus drawing app and does not need the iOS edit menu.
 * Call this after the window was shown first, so Qt has created its UIView.
 */
void disableEditMenuOverlay();

} // namespace IOSPlatformHelper
