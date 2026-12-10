#include "ObjectSelectActionBar.h"
#include "../widgets/ActionBarButton.h"

#include <QFrame>

ObjectSelectActionBar::ObjectSelectActionBar(QWidget* parent)
    : ActionBar(parent)
{
    setupButtons();
}

void ObjectSelectActionBar::setupButtons()
{
    // === Persistent Select / Add mode ===
    m_actionModeButton = new ActionBarButton(this);
    m_actionModeButton->setCheckable(true);
    addButton(m_actionModeButton);
    updateActionModeButton();
    connect(m_actionModeButton, &ActionBarButton::clicked, this, [this]() {
        const auto nextMode =
            m_actionMode == DocumentViewport::ObjectActionMode::Select
                ? DocumentViewport::ObjectActionMode::Create
                : DocumentViewport::ObjectActionMode::Select;
        setActionModeState(nextMode);
        emit actionModeChanged(nextMode);
    });

    // === Aspect ratio lock (image-only, placed at top) ===
    m_aspectLockButton = new ActionBarButton(this);
    m_aspectLockButton->setToggleIconNames("unlock", "lock");
    m_aspectLockButton->setToolTip(tr("Lock/Unlock Aspect Ratio"));
    m_aspectLockButton->setCheckable(true);
    addButton(m_aspectLockButton);
    connect(m_aspectLockButton, &ActionBarButton::clicked, this, [this]() {
        m_aspectLockButton->setChecked(!m_aspectLockButton->isChecked());
        emit aspectRatioLockRequested();
    });
    
    // === OCR lock (ocr-text-only, placed after aspect lock) ===
    m_ocrLockButton = new ActionBarButton(this);
    m_ocrLockButton->setToggleIconNames("unlock", "lock");
    m_ocrLockButton->setToolTip(tr("Lock/Unlock OCR Text"));
    m_ocrLockButton->setCheckable(true);
    addButton(m_ocrLockButton);
    connect(m_ocrLockButton, &ActionBarButton::clicked, this, [this]() {
        m_ocrLockButton->setChecked(!m_ocrLockButton->isChecked());
        emit ocrLockToggleRequested();
    });

    // === Convert recognized text to an editable text box (ocr-text-only) ===
    m_ocrConvertButton = new ActionBarButton(this);
    m_ocrConvertButton->setIconName("text");
    m_ocrConvertButton->setToolTip(tr("Convert to Editable Text Box"));
    addButton(m_ocrConvertButton);
    connect(m_ocrConvertButton, &ActionBarButton::clicked,
            this, &ObjectSelectActionBar::ocrConvertToTextBoxRequested);
    
    // === Clipboard operations ===
    
    // Create Copy button
    m_copyButton = new ActionBarButton(this);
    m_copyButton->setIconName("copy");
    m_copyButton->setToolTip(tr("Copy (Ctrl+C)"));
    addButton(m_copyButton);
    connect(m_copyButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::copyRequested);
    
    // Create Paste button
    m_pasteButton = new ActionBarButton(this);
    m_pasteButton->setIconName("paste");
    m_pasteButton->setToolTip(tr("Paste (Ctrl+V)"));
    addButton(m_pasteButton);
    connect(m_pasteButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::pasteRequested);
    
    // Create Cancel button (clears clipboard, shown in paste-only mode)
    m_cancelButton = new ActionBarButton(this);
    m_cancelButton->setIconName("cross");
    m_cancelButton->setToolTip(tr("Clear Clipboard (Esc)"));
    addButton(m_cancelButton);
    connect(m_cancelButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::cancelRequested);
    
    // Create Delete button
    m_deleteButton = new ActionBarButton(this);
    m_deleteButton->setIconName("trash");
    m_deleteButton->setToolTip(tr("Delete"));
    addButton(m_deleteButton);
    connect(m_deleteButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::deleteRequested);
    
    // === Separator ===
    // Create separator and store reference for visibility control
    QFrame* separator = new QFrame(this);
    separator->setFrameShape(QFrame::HLine);
    separator->setFrameShadow(QFrame::Sunken);
    separator->setFixedHeight(2);
    // Set initial color based on current theme (unified gray: dark #4d4d4d, light #D0D0D0)
    if (isDarkMode()) {
        separator->setStyleSheet("background-color: #4d4d4d; border: none;");
    } else {
        separator->setStyleSheet("background-color: #D0D0D0; border: none;");
    }
    m_layout->addWidget(separator, 0, Qt::AlignHCenter);
    m_separator = separator;
    
    // === Layer ordering operations ===
    
    // Create Bring Forward button
    m_forwardButton = new ActionBarButton(this);
    m_forwardButton->setIconName("up_arrow");
    m_forwardButton->setToolTip(tr("Bring Forward (Ctrl+])"));
    addButton(m_forwardButton);
    connect(m_forwardButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::bringForwardRequested);
    
    // Create Send Backward button
    m_backwardButton = new ActionBarButton(this);
    m_backwardButton->setIconName("down_arrow");
    m_backwardButton->setToolTip(tr("Send Backward (Ctrl+[)"));
    addButton(m_backwardButton);
    connect(m_backwardButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::sendBackwardRequested);
    
    // Create Increase Affinity button
    m_increaseAffinityButton = new ActionBarButton(this);
    m_increaseAffinityButton->setIconName("layer_uparrow");
    m_increaseAffinityButton->setToolTip(tr("Increase Affinity (Alt+])"));
    addButton(m_increaseAffinityButton);
    connect(m_increaseAffinityButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::increaseAffinityRequested);
    
    // Create Decrease Affinity button
    m_decreaseAffinityButton = new ActionBarButton(this);
    m_decreaseAffinityButton->setIconName("layer_downarrow");
    m_decreaseAffinityButton->setToolTip(tr("Decrease Affinity (Alt+[)"));
    addButton(m_decreaseAffinityButton);
    connect(m_decreaseAffinityButton, &ActionBarButton::clicked, this, &ObjectSelectActionBar::decreaseAffinityRequested);
}

void ObjectSelectActionBar::updateButtonStates()
{
    // Add/Select is the persistent entry point for ObjectSelect, including idle
    // state, but means nothing under a tool that never reads the mode.
    if (m_actionModeButton) {
        m_actionModeButton->setVisible(m_objectToolActive);
    }

    // Aspect lock: visible only when a single ImageObject is selected
    if (m_aspectLockButton) {
        m_aspectLockButton->setVisible(m_hasSelection && m_isImageSelected);
    }
    
    // OCR lock and conversion: visible only when a single OcrTextObject is selected
    if (m_ocrLockButton) {
        m_ocrLockButton->setVisible(m_hasSelection && m_isOcrTextSelected);
    }
    if (m_ocrConvertButton) {
        m_ocrConvertButton->setVisible(m_hasSelection && m_isOcrTextSelected);
    }
    
    // Copy covers a text selection too, so it is the one button that can be the
    // whole bar: under the Highlighter with text selected and nothing else, every
    // rule below leaves only this one standing.
    if (m_copyButton) {
        m_copyButton->setVisible(m_hasSelection || m_hasTextSelection);
        m_copyButton->setToolTip(copySubjectIsText() ? tr("Copy Text (Ctrl+C)")
                                                    : tr("Copy (Ctrl+C)"));
    }

    // Delete and layer ordering buttons: visible only when selection exists
    if (m_deleteButton) {
        m_deleteButton->setVisible(m_hasSelection);
    }
    if (m_separator) {
        m_separator->setVisible(m_hasSelection);
    }
    if (m_forwardButton) {
        m_forwardButton->setVisible(m_hasSelection);
    }
    if (m_backwardButton) {
        m_backwardButton->setVisible(m_hasSelection);
    }
    if (m_increaseAffinityButton) {
        m_increaseAffinityButton->setVisible(m_hasSelection);
    }
    if (m_decreaseAffinityButton) {
        m_decreaseAffinityButton->setVisible(m_hasSelection);
    }
    
    // Paste and Cancel are object-clipboard actions, and pasting an object is
    // not something another tool's user is asking for -- pasteForObjectSelect()
    // would insert one and leave them in the Highlighter. Same reasoning as the
    // Add/Select toggle above.
    if (m_pasteButton) {
        m_pasteButton->setVisible(m_objectToolActive
                                  && (m_hasObjectInClipboard || m_hasImageInClipboard));
    }
    
    // Cancel button: visible when clipboard has content and no selection (paste-only mode)
    // This allows dismissing the action bar without keyboard
    if (m_cancelButton) {
        m_cancelButton->setVisible(m_objectToolActive && m_hasObjectInClipboard
                                   && !m_hasSelection);
    }
    
    // Trigger re-layout to adjust height
    adjustSize();
    updateGeometry();
}

void ObjectSelectActionBar::setHasObjectInClipboard(bool hasObject)
{
    if (m_hasObjectInClipboard != hasObject) {
        m_hasObjectInClipboard = hasObject;
        updateButtonStates();
    }
}

void ObjectSelectActionBar::setHasImageInClipboard(bool hasImage)
{
    if (m_hasImageInClipboard != hasImage) {
        m_hasImageInClipboard = hasImage;
        updateButtonStates();
    }
}

void ObjectSelectActionBar::setActionModeState(DocumentViewport::ObjectActionMode mode)
{
    if (m_actionMode == mode)
        return;

    m_actionMode = mode;
    updateActionModeButton();
}

void ObjectSelectActionBar::updateActionModeButton()
{
    if (!m_actionModeButton)
        return;

    const bool createMode = m_actionMode == DocumentViewport::ObjectActionMode::Create;
    m_actionModeButton->setChecked(createMode);
    m_actionModeButton->setIconName(createMode ? QStringLiteral("addtab")
                                               : QStringLiteral("select"));
    m_actionModeButton->setToolTip(
        createMode
            ? tr("Add mode (click to switch to Select) (Ctrl+6)")
            : tr("Select mode (click to switch to Add) (Ctrl+7)"));
}

void ObjectSelectActionBar::setHasSelection(bool hasSelection)
{
    if (m_hasSelection != hasSelection) {
        m_hasSelection = hasSelection;
        updateButtonStates();
    }
}

void ObjectSelectActionBar::setObjectToolActive(bool active)
{
    if (m_objectToolActive != active) {
        m_objectToolActive = active;
        updateButtonStates();
    }
}

void ObjectSelectActionBar::setHasTextSelection(bool hasTextSelection)
{
    if (m_hasTextSelection != hasTextSelection) {
        m_hasTextSelection = hasTextSelection;
        updateButtonStates();
    }
}

bool ObjectSelectActionBar::copySubjectIsText() const
{
    // An annotation's copyable content is its text, and a bare text selection
    // obviously is. Everything else copies the objects themselves.
    return m_isLinkSelected || (!m_hasSelection && m_hasTextSelection);
}

void ObjectSelectActionBar::updateImageSelection(bool isImage, bool aspectLocked)
{
    m_isImageSelected = isImage;
    if (m_aspectLockButton) {
        m_aspectLockButton->setChecked(aspectLocked);
    }
    updateButtonStates();
}

void ObjectSelectActionBar::updateLinkSelection(bool isLink)
{
    if (m_isLinkSelected == isLink)
        return;

    m_isLinkSelected = isLink;
    updateButtonStates();
}

void ObjectSelectActionBar::updateOcrLockSelection(bool isOcrText, bool isLocked)
{
    m_isOcrTextSelected = isOcrText;
    if (m_ocrLockButton) {
        m_ocrLockButton->setChecked(isLocked);
    }
    updateButtonStates();
}

void ObjectSelectActionBar::setDarkMode(bool darkMode)
{
    // Call base class implementation (updates background, shadow, separators)
    ActionBar::setDarkMode(darkMode);
    
    // Propagate to all buttons
    if (m_actionModeButton) {
        m_actionModeButton->setDarkMode(darkMode);
    }
    if (m_aspectLockButton) {
        m_aspectLockButton->setDarkMode(darkMode);
    }
    if (m_ocrLockButton) {
        m_ocrLockButton->setDarkMode(darkMode);
    }
    if (m_copyButton) {
        m_copyButton->setDarkMode(darkMode);
    }
    if (m_pasteButton) {
        m_pasteButton->setDarkMode(darkMode);
    }
    if (m_deleteButton) {
        m_deleteButton->setDarkMode(darkMode);
    }
    if (m_forwardButton) {
        m_forwardButton->setDarkMode(darkMode);
    }
    if (m_backwardButton) {
        m_backwardButton->setDarkMode(darkMode);
    }
    if (m_increaseAffinityButton) {
        m_increaseAffinityButton->setDarkMode(darkMode);
    }
    if (m_decreaseAffinityButton) {
        m_decreaseAffinityButton->setDarkMode(darkMode);
    }
    if (m_cancelButton) {
        m_cancelButton->setDarkMode(darkMode);
    }
}

