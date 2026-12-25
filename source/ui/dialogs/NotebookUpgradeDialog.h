#pragma once

// ============================================================================
// NotebookUpgradeDialog - what the user sees when a notebook of 1.x is upgraded
// ============================================================================
// Usually nothing but one message, the very first time (see NotebookUpgrade).
// ============================================================================

#include "../../core/NotebookUpgrade.h"

class Document;
class QWidget;

namespace NotebookUpgradeDialog {

/// Makes the copy for 1.x on another thread. Shows how far it is if that takes
/// long, and asks what to do if it isn't possible. False: don't save now.
bool makeOldCopy(QWidget* parent, Document* doc);

/// Tells the user about the new format and the copy, once and never again.
void tellOnce(QWidget* parent, const QString& name, const NotebookUpgrade::Result& copy);

} // namespace NotebookUpgradeDialog
