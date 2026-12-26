#include "./KeyCaptureDialog.h"
#include "../../app/Actions.h"
#include "../../app/AppState.h"

#include <QApplication>
#include <QComboBox>
#include <QMouseEvent>
#include <QKeySequence>

KeyCaptureDialog::KeyCaptureDialog(const QString& actionId, QWidget *parent) : QDialog(parent) {
    const ShortcutManager* shortcuts = ShortcutManager::instance();
    keyBefore = capturedSequence = shortcuts->shortcutForAction(actionId);
    capturedMouse = shortcuts->mouseForAction(actionId);

    setWindowTitle(tr("Capture Key Sequence"));
    setMinimumWidth(350);
    setModal(true);
    
    // Ensure we can capture all key events including Tab
    setFocusPolicy(Qt::StrongFocus);
    
    // Create UI elements
    instructionLabel = new QLabel(tr("Press the keys or the mouse button you want to use:"), this);
    instructionLabel->setWordWrap(true);
    
    capturedLabel = new QLabel(this);
    capturedLabel->setStyleSheet("QLabel { padding: 8px; border: 1px solid #ccc; }");
    capturedLabel->setAlignment(Qt::AlignCenter);
    // Room for a key and a mouse button
    capturedLabel->setMinimumHeight(2 * capturedLabel->fontMetrics().lineSpacing() + 20);
    
    // Buttons
    clearButton = new QPushButton(tr("Clear"), this);
    okButton = new QPushButton(tr("OK"), this);
    cancelButton = new QPushButton(tr("Cancel"), this);
    
    okButton->setDefault(true);

    // Tools and what is on or off can do more than being pressed
    const Actions& actions = Actions::instance();
    if (actions.allows(actionId, How::Hold)) {
        howCombo = new QComboBox(this);
        howCombo->addItem(tr("When pressed"), int(How::Press));
        howCombo->addItem(tr("As long as it is held down"), int(How::Hold));
        if (actions.allows(actionId, How::Switch)) {
            howCombo->addItem(tr("Press to switch there, press again to go back"), int(How::Switch));
        }
        howCombo->setCurrentIndex(qMax(0, howCombo->findData(int(shortcuts->how(actionId)))));
        // The keys are for the dialog
        howCombo->setFocusPolicy(Qt::NoFocus);
    }
    
    // Layout
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(instructionLabel);
    mainLayout->addWidget(capturedLabel);
    if (howCombo) {
        mainLayout->addWidget(howCombo);
    }
    
    QHBoxLayout *buttonLayout = new QHBoxLayout();
    buttonLayout->addWidget(clearButton);
    buttonLayout->addStretch();
    buttonLayout->addWidget(okButton);
    buttonLayout->addWidget(cancelButton);
    
    mainLayout->addLayout(buttonLayout);
    
    // Connections
    connect(clearButton, &QPushButton::clicked, this, &KeyCaptureDialog::clearSequence);
    connect(okButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    
    // Set focus to capture keys immediately
    updateDisplay();
    setFocus();
}

KeyCaptureDialog::How KeyCaptureDialog::how() const
{
    return howCombo ? static_cast<How>(howCombo->currentData().toInt()) : How::Press;
}

QString KeyCaptureDialog::mouseText(const QString& mouse)
{
    const int split = mouse.lastIndexOf(QLatin1Char('+')) + 1;
    const QString button = mouse.mid(split);
    QString text;
    if (button.isEmpty()) {
        return {};
    } else if (button == QLatin1String("Middle")) {
        text = tr("Middle mouse button");
    } else if (button == QLatin1String("Back")) {
        text = tr("Back mouse button");
    } else if (button == QLatin1String("Forward")) {
        text = tr("Forward mouse button");
    } else {
        text = tr("Mouse button %1").arg(button.mid(int(qstrlen("Button"))));
    }
    return mouse.left(split) + text;
}

void KeyCaptureDialog::mousePressEvent(QMouseEvent *event)
{
    const QString mouse = ShortcutManager::mouseName(event->modifiers(), event->button());
    if (mouse.isEmpty()) {
        QDialog::mousePressEvent(event);
        return;
    }
    capturedMouse = mouse;
    updateDisplay();
}

void KeyCaptureDialog::keyPressEvent(QKeyEvent *event) {
    // Ignore auto-repeat events (when user holds a key)
    if (event->isAutoRepeat()) {
        event->accept();
        return;
    }
    
    // Don't capture modifier keys alone
    if (event->key() == Qt::Key_Control || event->key() == Qt::Key_Shift ||
        event->key() == Qt::Key_Alt || event->key() == Qt::Key_Meta) {
        return;
    }
    
    // Don't capture Escape (let it close the dialog)
    if (event->key() == Qt::Key_Escape) {
        QDialog::keyPressEvent(event);
        return;
    }
    
    // Build the key combination using Qt's portable format
    // This ensures consistent cross-platform storage
    int key = event->key();
    Qt::KeyboardModifiers mods = event->modifiers();
    
    // When Shift is pressed with number keys, Qt reports the shifted symbol
    // (e.g., Shift+1 → !, Shift+2 → @). We need to convert these back to
    // the base number keys to produce "Ctrl+Shift+1" instead of "Ctrl+Shift+!"
    if (mods & Qt::ShiftModifier) {
        switch (key) {
            case Qt::Key_Exclam:      key = Qt::Key_1; break;  // ! → 1
            case Qt::Key_At:          key = Qt::Key_2; break;  // @ → 2
            case Qt::Key_NumberSign:  key = Qt::Key_3; break;  // # → 3
            case Qt::Key_Dollar:      key = Qt::Key_4; break;  // $ → 4
            case Qt::Key_Percent:     key = Qt::Key_5; break;  // % → 5
            case Qt::Key_AsciiCircum: key = Qt::Key_6; break;  // ^ → 6
            case Qt::Key_Ampersand:   key = Qt::Key_7; break;  // & → 7
            case Qt::Key_Asterisk:    key = Qt::Key_8; break;  // * → 8
            case Qt::Key_ParenLeft:   key = Qt::Key_9; break;  // ( → 9
            case Qt::Key_ParenRight:  key = Qt::Key_0; break;  // ) → 0
            default: break;
        }
    }
    
    // Combine modifiers with the key into a single value for QKeySequence
    int keyWithMods = key;
    if (mods & Qt::ControlModifier) keyWithMods |= Qt::CTRL;
    if (mods & Qt::ShiftModifier) keyWithMods |= Qt::SHIFT;
    if (mods & Qt::AltModifier) keyWithMods |= Qt::ALT;
    if (mods & Qt::MetaModifier) keyWithMods |= Qt::META;
    
    // Use QKeySequence with PortableText for consistent cross-platform format
    // This produces strings like "Ctrl+S", "Shift+F1", "Page Up" etc.
    QKeySequence seq(keyWithMods);
    capturedSequence = seq.toString(QKeySequence::PortableText);
    
    updateDisplay();
    event->accept();
}

bool KeyCaptureDialog::event(QEvent *event) {
    // Intercept Tab/Backtab before Qt's focus navigation handles them
    if (event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent*>(event);
        int key = keyEvent->key();
        
        // Capture Tab and Backtab as shortcuts instead of focus navigation
        if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
            keyPressEvent(keyEvent);
            return true;
        }
    }
    return QDialog::event(event);
}

void KeyCaptureDialog::clearSequence() {
    // An action always has the key it came with, or another one
    capturedSequence = keyBefore;
    capturedMouse.clear();
    updateDisplay();
    setFocus();  // Return focus to dialog for key capture
}

void KeyCaptureDialog::updateDisplay() {
    QStringList captured{capturedSequence, mouseText(capturedMouse)};
    captured.removeAll(QString());
    capturedLabel->setText(captured.isEmpty() ? tr("(No key captured yet)") : captured.join(QLatin1Char('\n')));
}
