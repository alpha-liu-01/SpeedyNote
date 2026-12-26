#ifndef KEYCAPTUREDIALOG_H
#define KEYCAPTUREDIALOG_H

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QKeyEvent>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QEvent>

#include "../../core/ShortcutManager.h"

class QComboBox;

/**
 * @brief Asks for the key and the mouse button of an action, and what they do.
 */
class KeyCaptureDialog : public QDialog {
    Q_OBJECT

public:
    using How = ShortcutManager::How;

    /// Starts with what the action has now.
    KeyCaptureDialog(const QString& actionId, QWidget* parent = nullptr);

    QString key() const { return capturedSequence; }
    /// As ShortcutManager::mouseName(). Empty: none
    QString mouse() const { return capturedMouse; }
    How how() const;

    /// "Ctrl+Back" as the user reads it
    static QString mouseText(const QString& mouse);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    bool event(QEvent *event) override;  // For capturing Tab key

private slots:
    void clearSequence();

private:
    QLabel *instructionLabel;
    QLabel *capturedLabel;
    QPushButton *clearButton;
    QPushButton *okButton;
    QPushButton *cancelButton;
    QComboBox *howCombo = nullptr;  ///< Null if the action can only be done once
    QString keyBefore;
    QString capturedSequence;
    QString capturedMouse;
    
    void updateDisplay();
};

#endif // KEYCAPTUREDIALOG_H 