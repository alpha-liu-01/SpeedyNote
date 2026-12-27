#ifndef CONTROLPANELDIALOG_H
#define CONTROLPANELDIALOG_H

#include <QDialog>
#include <QTabWidget>
#include <QComboBox>
#include <QPushButton>
#include <QCheckBox>
#include <QLabel>
#include <QColor>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTreeWidget>

#include "app/Settings.h"

class DocumentViewport;
class Ocr;

/**
 * @brief The settings of the app.
 *
 * It only stores them, in Settings. Whoever a setting is for listens there.
 */
class ControlPanelDialog : public QDialog {
    Q_OBJECT

public:
    /// @p ocr knows the languages, @p view (may be null) how pages are drawn.
    ControlPanelDialog(const Ocr* ocr, const DocumentViewport* view, QWidget* parent = nullptr);
    
    /**
     * @brief Switch to the Keyboard Shortcuts tab.
     * Used by keyboard shortcut Ctrl+Alt+Shift+K.
     */
    void switchToKeyboardShortcutsTab();

signals:
    /// Other paper than before was applied, not only another size.
    void paperChanged(const Settings::Paper& paper);

protected:
    /**
     * @brief Override done() to fix Android keyboard crash (BUG-A001).
     * Hides the virtual keyboard before dialog destruction.
     */
    void done(int result) override;

private slots:
    void applyChanges();
    void chooseAccentColor();
    void chooseBackgroundColor();
    void chooseGridColor();
    void loadSettings();

private:
    friend class WindowTests;
    const Ocr* m_ocr;
    const DocumentViewport* m_view;
    Settings::Paper m_paper;  ///< As it is stored
    Settings::Paper chosenPaper() const;

    // === Dialog widgets ===
    QTabWidget *tabWidget;
    QPushButton *applyButton;
    QPushButton *okButton;
    QPushButton *cancelButton;

    // === Background tab ===
    QWidget *backgroundTab;
    QComboBox *styleCombo;
    QComboBox *pageSizeCombo;
    QLabel *pageSizeDimLabel;
    QPushButton *bgColorButton;
    QPushButton *gridColorButton;
    QSpinBox *gridSpacingSpin;
    QSpinBox *lineSpacingSpin;
    QColor selectedBgColor;
    QColor selectedGridColor;
    void createBackgroundTab();
    void onPageSizePresetChanged(int index);

    // === Tools tab ===
    QWidget *toolsTab;
    QDoubleSpinBox *wheelScrollSpeedSpin;
    QCheckBox *panOutsidePagesCheck = nullptr;
    QCheckBox *softStartCheck = nullptr;
    QCheckBox *ocrCjkGridModeCheck = nullptr;
    QComboBox *eraserUndoGroupingCombo = nullptr;
    QComboBox *canvasRendererCombo = nullptr;  // null in builds without the GPU canvas
    QComboBox *canvasRateCombo = nullptr;      // the same
    void createToolsTab();

    // === Theme tab ===
    QWidget *themeTab;
    QComboBox *lookCombo;
    QCheckBox *newUiCheckbox = nullptr;  ///< Only in builds that have it
    QCheckBox *useCustomAccentCheckbox;
    QPushButton *accentColorButton;
    QColor selectedAccentColor;
    QCheckBox *pdfDarkModeCheckbox;
    QCheckBox *skipImageMaskingCheckbox;
    void createThemeTab();

    // === Language tab ===
    QWidget *languageTab;
    QComboBox *languageCombo;
    QCheckBox *useSystemLanguageCheckbox;
    QComboBox *ocrLanguageCombo = nullptr;
    void createLanguageTab();

    // === Cache tab ===
    QWidget *cacheTab;
    QCheckBox *autoSaveCheck = nullptr;
    void createCacheTab();

    // === About tab ===
    QWidget *aboutTab;
    void createAboutTab();

    // === Keyboard Shortcuts tab (Phase 5.1) ===
    QWidget *shortcutsTab;
    QTreeWidget *shortcutsTree;
    QPushButton *resetAllShortcutsButton;
    QPushButton *openConfigFolderButton;
    void createShortcutsTab();
    void populateShortcutsTree();
    void onShortcutItemDoubleClicked(QTreeWidgetItem* item, int column);
    void onEditShortcut();
    void onResetShortcut();
    void onResetAllShortcuts();
    void onOpenConfigFolder();
    void updateShortcutDisplay(QTreeWidgetItem* item, const QString& actionId);

#ifdef Q_OS_LINUX
    // === Stylus tab (Linux only) ===
    QWidget *stylusTab;
    QCheckBox *palmRejectionCheckbox;
    QSpinBox *palmRejectionDelaySpinBox;
    void createStylusTab();
#endif
};

#endif // CONTROLPANELDIALOG_H
