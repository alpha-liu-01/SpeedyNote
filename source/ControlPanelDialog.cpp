#include "ControlPanelDialog.h"
#include "app/Ocr.h"
#include "core/Page.h"
#include "core/ShortcutManager.h"
#include "core/DocumentViewport.h"
#include "core/StorageCare.h"
#include "ui/SplitViewManager.h"
#include "ui/dialogs/KeyCaptureDialog.h"
#include "viewport/CanvasChoice.h"
#include "theme/ThemeManager.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QCheckBox>
#include <QComboBox>
#include <QSpacerItem>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QHeaderView>
#include <QPushButton>
#include <QColorDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QApplication>
#include <QMetaObject>
#include <QIcon>
#include <QStandardPaths>
#include <QSettings>
#include <QTimer>
#include <QTabletEvent>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QSvgRenderer>
#include <QPainter>
#include <QCoreApplication>
#include <QLocale>
#include <QRegularExpression>
#include <QHash>
#include <QSet>
#include <QColor>
#include <algorithm>

#ifdef Q_OS_HARMONY
#include "harmony/HarmonyEnvironment.h"
#include "harmony/HarmonyPersistentGrant.h"
#include "ui/dialogs/DialogSizing.h"
#include "pdf/PdfTileCache.h"
#endif

// Android/iOS keyboard fix (BUG-A001)
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
#include <QGuiApplication>
#include <QInputMethod>
#endif

namespace {

struct LanguageEntry {
    QString code;         // "en", "es", "fr", "zh", "de", ...
    QString displayName;  // "English", "Español (Spanish)", "中文 (Chinese Simplified)", ...
    bool installed;       // false => saved-but-missing, label gets "(not installed)" suffix
};

// Small override map for cases where QLocale's defaults are unhelpful:
//  - "en": Qt < 6.7 returns "American English" from nativeLanguageName() (QTBUG-94460),
//          producing "American English (English)". We want just "English".
//  - "zh": bare "zh" doesn't disambiguate Simplified vs Traditional.
//  - "pt": bare "pt" defaults to European Portuguese names, but our translation
//          targets Brazilian Portuguese.
QString overrideDisplayName(const QString& code) {
    static const QHash<QString, QString> overrides = {
        {QStringLiteral("en"), QStringLiteral("English")},
        {QStringLiteral("zh"), QStringLiteral("中文 (Chinese Simplified)")},
        {QStringLiteral("pt"), QStringLiteral("Português (Portuguese, Brazil)")},
    };
    return overrides.value(code);
}

QString buildDisplayName(const QString& code) {
    const QString override = overrideDisplayName(code);
    if (!override.isEmpty()) return override;

    const QLocale locale(code);
    QString native  = locale.nativeLanguageName();
    const QString english = QLocale::languageToString(locale.language());

    // QLocale returns lowercase native names for some languages (e.g. "español").
    if (!native.isEmpty()) native[0] = native[0].toUpper();

    // Fall back cascade: native+english > native > english > raw code.
    if (native.isEmpty() && english.isEmpty()) return code;
    if (native.isEmpty())                      return english;
    if (english.isEmpty() || english == native) return native;
    return QStringLiteral("%1 (%2)").arg(native, english);
}

QStringList translationSearchPaths() {
    return {
        QCoreApplication::applicationDirPath(),
        QCoreApplication::applicationDirPath() + QStringLiteral("/translations"),
        QStringLiteral("/usr/share/speedynote/translations"),
        QStringLiteral("/usr/local/share/speedynote/translations"),
        QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                               QStringLiteral("speedynote/translations"),
                               QStandardPaths::LocateDirectory),
        QStringLiteral(":/resources/translations"),
    };
}

QList<LanguageEntry> discoverAvailableLanguages(const QString& savedOverrideCode) {
    QSet<QString> codes;
    QList<LanguageEntry> entries;

    // English is always available — it's the source language, no .qm needed.
    entries.append({QStringLiteral("en"), buildDisplayName(QStringLiteral("en")), true});
    codes.insert(QStringLiteral("en"));

    static const QRegularExpression qmRegex(
        QStringLiteral("^app_([A-Za-z]{2,3}(?:_[A-Za-z]{2,4})?)\\.qm$"));

    for (const QString& path : translationSearchPaths()) {
        if (path.isEmpty()) continue;
        QDir dir(path);
        if (!dir.exists()) continue;
        const QFileInfoList files = dir.entryInfoList(
            {QStringLiteral("app_*.qm")}, QDir::Files);
        for (const QFileInfo& fi : files) {
            const auto m = qmRegex.match(fi.fileName());
            if (!m.hasMatch()) continue;
            QString raw  = m.captured(1);
            QString code = raw.section('_', 0, 0).toLower();  // "zh_CN" -> "zh"
            if (codes.contains(code)) continue;
            codes.insert(code);
            entries.append({code, buildDisplayName(code), true});
        }
    }

    // Sort: English first, rest alphabetical by display name (locale-aware).
    if (entries.size() > 1) {
        std::sort(entries.begin() + 1, entries.end(),
            [](const LanguageEntry& a, const LanguageEntry& b) {
                return a.displayName.localeAwareCompare(b.displayName) < 0;
            });
    }

    // If the saved override points at a language we didn't find, surface it
    // anyway marked "(not installed)" so the user sees their saved choice.
    if (!savedOverrideCode.isEmpty() && !codes.contains(savedOverrideCode)) {
        entries.append({
            savedOverrideCode,
            QStringLiteral("%1 (not installed)").arg(buildDisplayName(savedOverrideCode)),
            false
        });
    }
    return entries;
}

} // namespace

ControlPanelDialog::ControlPanelDialog(const Ocr* ocr, const DocumentViewport* view, QWidget *parent)
    : QDialog(parent), m_ocr(ocr), m_view(view) {

    setWindowTitle(tr("Settings"));
    resize(450, 400);

    tabWidget = new QTabWidget(this);

    // === Working Tabs ===
    createBackgroundTab();  // Background settings (first tab for importance)
    createToolsTab();       // Stroke tool settings
    createShortcutsTab();   // Phase 5.1: Keyboard shortcuts tab

    createThemeTab();
    createLanguageTab();
#ifdef Q_OS_LINUX
    createStylusTab();
#endif
    createCacheTab();
    createAboutTab();
    
    // === Buttons ===
    applyButton = new QPushButton(tr("Apply"));
    okButton = new QPushButton(tr("OK"));
    cancelButton = new QPushButton(tr("Cancel"));

    connect(applyButton, &QPushButton::clicked, this, &ControlPanelDialog::applyChanges);
    connect(okButton, &QPushButton::clicked, this, [this]() {
        applyChanges();
        accept();
    });
    connect(cancelButton, &QPushButton::clicked, this, &ControlPanelDialog::reject);

    // === Layout ===
    QHBoxLayout *buttonLayout = new QHBoxLayout();
    buttonLayout->addStretch();
    buttonLayout->addWidget(applyButton);
    buttonLayout->addWidget(okButton);
    buttonLayout->addWidget(cancelButton);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(tabWidget);
    mainLayout->addLayout(buttonLayout);
    
    // Load current settings into UI
    loadSettings();
}

void ControlPanelDialog::switchToKeyboardShortcutsTab()
{
    // Find the "Shortcuts" tab and switch to it
    for (int i = 0; i < tabWidget->count(); ++i) {
        if (tabWidget->tabText(i) == tr("Shortcuts")) {
            tabWidget->setCurrentIndex(i);
            return;
        }
    }
}

void ControlPanelDialog::done(int result)
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // BUG-A001 Fix: Defer dialog close to let Android/iOS keyboard operations complete.
    // Qt 6.7.x has a bug where closing a dialog with text inputs causes a crash
    // in QtInputDelegate.resetSoftwareKeyboard() - the async lambda accesses 
    // QtEditText.m_optionsChanged after the widget is destroyed.
    // 
    // Solution: Hide keyboard, clear focus, then defer the actual close by 150ms
    // to give the Android/iOS UI thread time to complete keyboard operations.
    
    // Prevent re-entry if already deferring
    static bool isDeferring = false;
    if (isDeferring) {
        QDialog::done(result);
        return;
    }
    
    // Clear focus from current widget
    if (QWidget* focused = QApplication::focusWidget()) {
        focused->clearFocus();
    }
    
    // Hide keyboard
    if (QGuiApplication::inputMethod()) {
        QGuiApplication::inputMethod()->hide();
        QGuiApplication::inputMethod()->commit();
    }
    
    // Defer the actual close
    isDeferring = true;
    int savedResult = result;
    QTimer::singleShot(150, this, [this, savedResult]() {
        isDeferring = false;
        QDialog::done(savedResult);
    });
    return;  // Don't call base done() immediately
#else
    QDialog::done(result);
#endif
}

void ControlPanelDialog::loadSettings()
{
    const Settings::Paper paper = Settings::paper(ThemeManager::instance().isDark());
    const QSizeF savedSize = paper.size;
    
    // Find the matching preset (or default to US Letter if no match)
    int pageSizeIndex = 5;  // Default: US Letter (index 5)
    for (int i = 0; i < pageSizeCombo->count(); ++i) {
        QSizeF presetSize = pageSizeCombo->itemData(i).toSizeF();
        if (qFuzzyCompare(presetSize.width(), savedSize.width()) &&
            qFuzzyCompare(presetSize.height(), savedSize.height())) {
            pageSizeIndex = i;
            break;
        }
    }
    pageSizeCombo->setCurrentIndex(pageSizeIndex);
    onPageSizePresetChanged(pageSizeIndex);
    
    // Load background settings
    int comboIndex = styleCombo->findData(paper.type);
    if (comboIndex >= 0) {
        styleCombo->setCurrentIndex(comboIndex);
    }
    
    selectedBgColor = paper.color;
    bgColorButton->setStyleSheet(QString("background-color: %1").arg(selectedBgColor.name()));
    
    selectedGridColor = paper.gridColor;
    gridColorButton->setStyleSheet(QString("background-color: %1").arg(selectedGridColor.name()));
    
    gridSpacingSpin->setValue(paper.gridSpacing);
    lineSpacingSpin->setValue(paper.lineSpacing);
    m_paper = chosenPaper();
    
    // Load theme settings
    lookCombo->setCurrentIndex(qMax(0, lookCombo->findData(Settings::get(Option::look))));
    if (newUiCheckbox) {
        newUiCheckbox->setChecked(Settings::get(Option::newUi));
    }
    useCustomAccentCheckbox->setChecked(Settings::get(Option::useCustomAccentColor));
    selectedAccentColor = QColor(Settings::get(Option::customAccentColor));
    if (!selectedAccentColor.isValid()) {
        selectedAccentColor = QColor(Option::customAccentColor.fallback);
    }
    accentColorButton->setStyleSheet(QString("background-color: %1").arg(selectedAccentColor.name()));
    accentColorButton->setEnabled(useCustomAccentCheckbox->isChecked());
    
    // Load PDF dark mode setting (defaults to true)
    pdfDarkModeCheckbox->setChecked(Settings::get(Option::pdfDarkMode));
    skipImageMaskingCheckbox->setChecked(Settings::get(Option::skipImageMasking));
    
    // Load language settings
    const bool useSystemLang = Settings::get(Option::useSystemLanguage);
    const QString overrideLang = Settings::get(Option::language);
    
    useSystemLanguageCheckbox->setChecked(useSystemLang);
    languageCombo->setEnabled(!useSystemLang);
    
    for (int i = 0; i < languageCombo->count(); ++i) {
        if (languageCombo->itemData(i).toString() == overrideLang) {
            languageCombo->setCurrentIndex(i);
            break;
        }
    }
}

void ControlPanelDialog::applyChanges()
{
    const Settings::Together together;

    Settings::set(Option::autoSave, autoSaveCheck->isChecked());

    // Left alone, colors nobody has chosen go on following dark mode.
    const Settings::Paper paper = chosenPaper();
    if (!(paper == m_paper)) {
        const bool onlySize = [&] {
            Settings::Paper other = paper;
            other.size = m_paper.size;
            return other == m_paper;
        }();
        Settings::setPaper(paper);
        m_paper = paper;
        if (!onlySize) {
            emit paperChanged(paper);
        }
    }

    Settings::set(Option::look, lookCombo->currentData().toString());
    if (newUiCheckbox) {
        Settings::set(Option::newUi, newUiCheckbox->isChecked());
    }
    Settings::set(Option::useCustomAccentColor, useCustomAccentCheckbox->isChecked());
    Settings::set(Option::customAccentColor, selectedAccentColor.name());
    Settings::set(Option::pdfDarkMode, pdfDarkModeCheckbox->isChecked());
    Settings::set(Option::skipImageMasking, skipImageMaskingCheckbox->isChecked());

    Settings::set(Option::wheelScrollSpeed, wheelScrollSpeedSpin->value());
    Settings::set(Option::panOutsidePages, panOutsidePagesCheck->isChecked());
    Settings::set(Option::softStart, softStartCheck->isChecked());
    Settings::set(Option::eraserUndoGrouping, eraserUndoGroupingCombo->currentIndex());
    // Only if it was chosen now: after a crash of the GPU, choosing means trying it again
    if (canvasRendererCombo && canvasRendererCombo->currentData().toString() != Settings::get(Option::canvasRenderer)) {
        Settings::set(Option::canvasRenderer, canvasRendererCombo->currentData().toString());
        Settings::set(Option::canvasFrameRate, canvasRateCombo->currentData().toString());
    }

    Settings::set(Option::useSystemLanguage, useSystemLanguageCheckbox->isChecked());
    if (!useSystemLanguageCheckbox->isChecked()) {
        Settings::set(Option::language, languageCombo->currentData().toString());
    }
    Settings::set(Option::ocrLanguage, ocrLanguageCombo->currentData().toString());
    Settings::set(Option::ocrCjkGridMode, ocrCjkGridModeCheck->isChecked());
}

Settings::Paper ControlPanelDialog::chosenPaper() const
{
    return {pageSizeCombo->currentData().toSizeF(), styleCombo->currentData().toInt(),
            selectedBgColor, selectedGridColor, gridSpacingSpin->value(), lineSpacingSpin->value()};
}

void ControlPanelDialog::createBackgroundTab() {
    backgroundTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(backgroundTab);
    
    // Add some spacing at the top
    layout->addSpacing(10);
    
    // Title
    QLabel *titleLabel = new QLabel(tr("Default Page & Background Settings"), backgroundTab);
    titleLabel->setStyleSheet("font-size: 16px; font-weight: bold;");
    layout->addWidget(titleLabel);
    
    QLabel *descLabel = new QLabel(tr("These settings apply to newly created documents only. "
                                      "Background changes will also be applied to the current document."), backgroundTab);
    descLabel->setWordWrap(true);
    descLabel->setStyleSheet("color: gray; font-size: 11px; margin-bottom: 15px;");
    layout->addWidget(descLabel);
    
    // ========== PAGE SIZE SECTION ==========
    QLabel *pageSectionLabel = new QLabel(tr("Default Page Size"), backgroundTab);
    pageSectionLabel->setStyleSheet("font-weight: bold; margin-top: 5px;");
    layout->addWidget(pageSectionLabel);
    
    // Page Size Preset
    QHBoxLayout *pageSizeLayout = new QHBoxLayout();
    QLabel *pageSizeLabel = new QLabel(tr("Paper Size:"), backgroundTab);
    pageSizeLabel->setMinimumWidth(120);
    pageSizeLayout->addWidget(pageSizeLabel);
    
    pageSizeCombo = new QComboBox(backgroundTab);
    // ISO/JIS sizes (commonly used internationally)
    // Format: "Name", QVariant with QSizeF(width, height) at 96 DPI
    // mm to px at 96 DPI: mm * 96 / 25.4
    pageSizeCombo->addItem(tr("A3 (297 × 420 mm)"), QSizeF(1123, 1587));
    pageSizeCombo->addItem(tr("B4 (250 × 353 mm)"), QSizeF(945, 1334));
    pageSizeCombo->addItem(tr("A4 (210 × 297 mm)"), QSizeF(794, 1123));
    pageSizeCombo->addItem(tr("B5 (176 × 250 mm)"), QSizeF(665, 945));
    pageSizeCombo->addItem(tr("A5 (148 × 210 mm)"), QSizeF(559, 794));
    // US Imperial sizes (commonly used in US)
    pageSizeCombo->addItem(tr("US Letter (8.5 × 11 in)"), QSizeF(816, 1056));
    pageSizeCombo->addItem(tr("US Legal (8.5 × 14 in)"), QSizeF(816, 1344));
    pageSizeCombo->addItem(tr("US Tabloid (11 × 17 in)"), QSizeF(1056, 1632));
    
    connect(pageSizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ControlPanelDialog::onPageSizePresetChanged);
    pageSizeLayout->addWidget(pageSizeCombo, 1);
    layout->addLayout(pageSizeLayout);
    
    // Page Size Dimensions (read-only display)
    QHBoxLayout *pageDimLayout = new QHBoxLayout();
    QLabel *pageDimLabel = new QLabel(tr("Dimensions:"), backgroundTab);
    pageDimLabel->setMinimumWidth(120);
    pageDimLayout->addWidget(pageDimLabel);
    
    pageSizeDimLabel = new QLabel(backgroundTab);
    pageSizeDimLabel->setStyleSheet("color: #666; font-style: italic;");
    pageDimLayout->addWidget(pageSizeDimLabel);
    pageDimLayout->addStretch();
    layout->addLayout(pageDimLayout);
    
    layout->addSpacing(15);
    
    // ========== BACKGROUND SECTION ==========
    QLabel *bgSectionLabel = new QLabel(tr("Default Background"), backgroundTab);
    bgSectionLabel->setStyleSheet("font-weight: bold;");
    layout->addWidget(bgSectionLabel);
    
    // Background Style
    QHBoxLayout *styleLayout = new QHBoxLayout();
    QLabel *styleLabel = new QLabel(tr("Background Style:"), backgroundTab);
    styleLabel->setMinimumWidth(120);
    styleLayout->addWidget(styleLabel);
    
    styleCombo = new QComboBox(backgroundTab);
    // Values must match Page::BackgroundType enum: None=0, PDF=1, Custom=2, Grid=3, Lines=4
    styleCombo->addItem(tr("None"), static_cast<int>(Page::BackgroundType::None));     // 0
    styleCombo->addItem(tr("Grid"), static_cast<int>(Page::BackgroundType::Grid));     // 3
    styleCombo->addItem(tr("Lines"), static_cast<int>(Page::BackgroundType::Lines));   // 4
    styleLayout->addWidget(styleCombo, 1);
    layout->addLayout(styleLayout);
    
    layout->addSpacing(10);
    
    // Background Color
    QHBoxLayout *bgColorLayout = new QHBoxLayout();
    QLabel *bgColorLabel = new QLabel(tr("Background Color:"), backgroundTab);
    bgColorLabel->setMinimumWidth(120);
    bgColorLayout->addWidget(bgColorLabel);
    
    bgColorButton = new QPushButton(backgroundTab);
    bgColorButton->setFixedSize(100, 30);
    bgColorButton->setStyleSheet("background-color: #ffffff");
    connect(bgColorButton, &QPushButton::clicked, this, &ControlPanelDialog::chooseBackgroundColor);
    bgColorLayout->addWidget(bgColorButton);
    bgColorLayout->addStretch();
    layout->addLayout(bgColorLayout);
    
    // Grid/Line Color
    QHBoxLayout *gridColorLayout = new QHBoxLayout();
    QLabel *gridColorLabel = new QLabel(tr("Grid/Line Color:"), backgroundTab);
    gridColorLabel->setMinimumWidth(120);
    gridColorLayout->addWidget(gridColorLabel);
    
    gridColorButton = new QPushButton(backgroundTab);
    gridColorButton->setFixedSize(100, 30);
    gridColorButton->setStyleSheet("background-color: #c8c8c8");
    connect(gridColorButton, &QPushButton::clicked, this, &ControlPanelDialog::chooseGridColor);
    gridColorLayout->addWidget(gridColorButton);
    gridColorLayout->addStretch();
    layout->addLayout(gridColorLayout);
    
    layout->addSpacing(10);
    
    // Grid Spacing
    QHBoxLayout *gridSpacingLayout = new QHBoxLayout();
    QLabel *gridSpacingLabel = new QLabel(tr("Grid Spacing:"), backgroundTab);
    gridSpacingLabel->setMinimumWidth(120);
    gridSpacingLayout->addWidget(gridSpacingLabel);
    
    gridSpacingSpin = new QSpinBox(backgroundTab);
    gridSpacingSpin->setRange(8, 128);
    gridSpacingSpin->setSingleStep(8);
    gridSpacingSpin->setSuffix(" px");
    gridSpacingSpin->setValue(32);
    gridSpacingLayout->addWidget(gridSpacingSpin);
    gridSpacingLayout->addStretch();
    layout->addLayout(gridSpacingLayout);
    
    // Line Spacing
    QHBoxLayout *lineSpacingLayout = new QHBoxLayout();
    QLabel *lineSpacingLabel = new QLabel(tr("Line Spacing:"), backgroundTab);
    lineSpacingLabel->setMinimumWidth(120);
    lineSpacingLayout->addWidget(lineSpacingLabel);
    
    lineSpacingSpin = new QSpinBox(backgroundTab);
    lineSpacingSpin->setRange(8, 128);
    lineSpacingSpin->setSingleStep(8);
    lineSpacingSpin->setSuffix(" px");
    lineSpacingSpin->setValue(32);
    lineSpacingLayout->addWidget(lineSpacingSpin);
    lineSpacingLayout->addStretch();
    layout->addLayout(lineSpacingLayout);
    
    // Note about 32px default
    QLabel *noteLabel = new QLabel(tr("Note: 32px spacing is recommended as it divides evenly into "
                                      "the 1024px tile size used by the edgeless canvas."), backgroundTab);
    noteLabel->setWordWrap(true);
    noteLabel->setStyleSheet("color: gray; font-size: 10px; margin-top: 15px;");
    layout->addWidget(noteLabel);
    
    layout->addStretch();
    
    // Initialize colors
    selectedBgColor = QColor("#ffffff");
    selectedGridColor = QColor("#c8c8c8");
    
    // Initialize page size display
    onPageSizePresetChanged(pageSizeCombo->currentIndex());
    
    tabWidget->addTab(backgroundTab, tr("Page"));
}

// ============================================================================
// Tools Tab
// ============================================================================

void ControlPanelDialog::createToolsTab()
{
    toolsTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(toolsTab);

    // The old global "Minimum stroke width" row has moved to the Pen
    // thickness-preset editor (each preset owns its own min width now).

    // --- Panning settings group ---
    QGroupBox *panGroup = new QGroupBox(tr("Panning"), toolsTab);
    QFormLayout *panLayout = new QFormLayout(panGroup);

    wheelScrollSpeedSpin = new QDoubleSpinBox(panGroup);
    wheelScrollSpeedSpin->setRange(5.0, 200.0);
    wheelScrollSpeedSpin->setSingleStep(5.0);
    wheelScrollSpeedSpin->setDecimals(1);
    wheelScrollSpeedSpin->setSuffix(tr(" px"));
    wheelScrollSpeedSpin->setValue(Settings::get(Option::wheelScrollSpeed));

    panLayout->addRow(tr("Mouse wheel scroll speed:"), wheelScrollSpeedSpin);

    QLabel *panHint = new QLabel(
        tr("Distance the viewport moves per mouse wheel click, in document units. "
           "Applies to vertical panning (wheel / `+wheel) and horizontal panning (Shift+wheel). "
           "Does not affect touchpad scrolling."),
        panGroup);
    panHint->setWordWrap(true);
    panHint->setStyleSheet("color: gray; font-size: 11px;");
    panLayout->addRow(panHint);

    panOutsidePagesCheck = new QCheckBox(
        tr("Pan the view by dragging the empty space around pages"), panGroup);
    panOutsidePagesCheck->setChecked(
        Settings::get(Option::panOutsidePages));
    panLayout->addRow(panOutsidePagesCheck);

    QLabel *offPagePanHint = new QLabel(
        tr("Lets you move the view with a stylus alone, without holding a key or "
           "switching to the hand tool. Drawing tools are unaffected because they "
           "only work on the pages themselves. A tap in the empty space still "
           "clears the current selection, and a drag that starts on a page always "
           "continues as drawing. Does not apply to the edgeless canvas."),
        panGroup);
    offPagePanHint->setWordWrap(true);
    offPagePanHint->setStyleSheet("color: gray; font-size: 11px;");
    panLayout->addRow(offPagePanHint);

    layout->addWidget(panGroup);

    // --- Pen settings group ---
    QGroupBox *penGroup = new QGroupBox(tr("Pen"), toolsTab);
    QFormLayout *penLayout = new QFormLayout(penGroup);

    softStartCheck = new QCheckBox(tr("Soft start"), penGroup);
    softStartCheck->setChecked(Settings::get(Option::softStart));
    penLayout->addRow(softStartCheck);

    QLabel *softStartHint = new QLabel(
        tr("Every line begins thin and reaches its full thickness within a few "
           "points, even if the pen lands hard. For pens with which lines begin "
           "too thick."),
        penGroup);
    softStartHint->setWordWrap(true);
    softStartHint->setStyleSheet("color: gray; font-size: 11px;");
    penLayout->addRow(softStartHint);

    layout->addWidget(penGroup);

    // --- Eraser settings group ---
    QGroupBox *eraserGroup = new QGroupBox(tr("Eraser"), toolsTab);
    QFormLayout *eraserLayout = new QFormLayout(eraserGroup);

    eraserUndoGroupingCombo = new QComboBox(eraserGroup);
    eraserUndoGroupingCombo->addItem(
        tr("One step per erase pass"), 0);   // EraserUndoGrouping::PerGesture
    eraserUndoGroupingCombo->addItem(
        tr("One step per stroke"), 1);       // EraserUndoGrouping::PerStroke
    eraserUndoGroupingCombo->setCurrentIndex(
        Settings::get(Option::eraserUndoGrouping) == 1 ? 1 : 0);
    eraserLayout->addRow(tr("Undo for the stroke eraser:"), eraserUndoGroupingCombo);

    QLabel *eraserUndoHint = new QLabel(
        tr("Applies to the whole-stroke eraser. \"One step per erase pass\" makes a "
           "single press-drag-release undo as a unit, however many strokes it "
           "removed; \"One step per stroke\" brings strokes back one at a time. "
           "The partial eraser always undoes a whole pass, because its fragments "
           "only make sense together with the stroke they were cut from."),
        eraserGroup);
    eraserUndoHint->setWordWrap(true);
    eraserUndoHint->setStyleSheet("color: gray; font-size: 11px;");
    eraserLayout->addRow(eraserUndoHint);

    layout->addWidget(eraserGroup);

    // --- Canvas renderer group ---
    if (CanvasChoice::gpuBuilt()) {
        QGroupBox *canvasGroup = new QGroupBox(tr("Canvas"), toolsTab);
        QFormLayout *canvasLayout = new QFormLayout(canvasGroup);

        canvasRendererCombo = new QComboBox(canvasGroup);
        canvasRendererCombo->addItem(tr("Automatic"), QStringLiteral("auto"));
        canvasRendererCombo->addItem(tr("Graphics processor (GPU)"), QStringLiteral("gpu"));
        canvasRendererCombo->addItem(tr("Main processor (CPU)"), QStringLiteral("cpu"));
        canvasRendererCombo->setCurrentIndex(
            qMax(0, canvasRendererCombo->findData(Settings::get(Option::canvasRenderer))));
        canvasLayout->addRow(tr("Draw pages with:"), canvasRendererCombo);

        canvasRateCombo = new QComboBox(canvasGroup);
        canvasRateCombo->addItem(tr("Automatic"), QStringLiteral("auto"));
        canvasRateCombo->addItem(tr("Once per screen refresh"), QStringLiteral("once"));
        canvasRateCombo->addItem(tr("Twice per screen refresh"), QStringLiteral("twice"));
        canvasRateCombo->setCurrentIndex(
            qMax(0, canvasRateCombo->findData(Settings::get(Option::canvasFrameRate))));
        canvasRateCombo->setEnabled(CanvasChoice::canPaintTwice());
        canvasLayout->addRow(tr("GPU drawing rate:"), canvasRateCombo);

        QLabel *canvasHint = new QLabel(canvasGroup);
        const QString now = m_view ? tr("In use now: %1.").arg(m_view->canvasRendererName())
                                     : QString();
        canvasHint->setText((now + QLatin1Char(' ')
                             + tr("The GPU is usually smoother; choose the CPU if pages look "
                                  "wrong. Drawing twice per refresh follows the pen more "
                                  "closely on a fast enough GPU, but can use more battery. A "
                                  "change takes effect after restarting "
                                  "SpeedyNote.")).trimmed());
        canvasHint->setWordWrap(true);
        canvasHint->setStyleSheet("color: gray; font-size: 11px;");
        canvasLayout->addRow(canvasHint);

        if (CanvasChoice::gpuCrashed()) {
            QPushButton *again = new QPushButton(tr("Try the GPU again"), canvasGroup);
            connect(again, &QPushButton::clicked, this, [again] {
                CanvasChoice::tryGpuAgain();
                again->setEnabled(false);
                again->setText(tr("It will be tried at the next start"));
            });
            canvasLayout->addRow(again);
        }
        layout->addWidget(canvasGroup);
    }

    // --- OCR settings group ---
    QGroupBox *ocrGroup = new QGroupBox(tr("OCR (Handwriting Recognition)"), toolsTab);
    QVBoxLayout *ocrLayout = new QVBoxLayout(ocrGroup);

    ocrCjkGridModeCheck = new QCheckBox(tr("CJK grid-cell mode (box-by-box character detection)"), ocrGroup);
    ocrCjkGridModeCheck->setChecked(Settings::get(Option::ocrCjkGridMode));
    ocrLayout->addWidget(ocrCjkGridModeCheck);

    QLabel *ocrHint = new QLabel(
        tr("When \"Snap OCR to Grid/Lines\" is enabled and the background is a grid, "
           "this option makes each grid cell detect one CJK character. Adjacent "
           "characters are merged into sentences. Leave unchecked for line-based "
           "detection (suitable for most languages). This is the default for "
           "documents that have not overridden it in Current Document Settings > OCR."),
        ocrGroup);
    ocrHint->setWordWrap(true);
    ocrHint->setStyleSheet("color: gray; font-size: 11px;");
    ocrLayout->addWidget(ocrHint);

    layout->addWidget(ocrGroup);
    layout->addStretch();

    tabWidget->addTab(toolsTab, tr("Tools"));
}

// ============================================================================
// Phase 5.1: Keyboard Shortcuts Tab
// ============================================================================

void ControlPanelDialog::createShortcutsTab()
{
    shortcutsTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(shortcutsTab);
    
    // Add some spacing at the top
    layout->addSpacing(10);
    
    // Title
    QLabel *titleLabel = new QLabel(tr("Keyboard Shortcuts"), shortcutsTab);
    titleLabel->setStyleSheet("font-size: 16px; font-weight: bold;");
    layout->addWidget(titleLabel);
    
    QLabel *descLabel = new QLabel(tr("Double-click a shortcut to edit. Changes are saved automatically."), shortcutsTab);
    descLabel->setWordWrap(true);
    descLabel->setStyleSheet("color: gray; font-size: 11px; margin-bottom: 10px;");
    layout->addWidget(descLabel);
    
    // Tree widget for shortcuts (organized by category)
    shortcutsTree = new QTreeWidget(shortcutsTab);
    shortcutsTree->setHeaderLabels({tr("Action"), tr("Shortcut"), tr("Default")});
    shortcutsTree->setColumnCount(3);
    shortcutsTree->setRootIsDecorated(true);
    shortcutsTree->setAlternatingRowColors(true);
    shortcutsTree->setSelectionMode(QAbstractItemView::SingleSelection);
    
    // Set column widths
    shortcutsTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    shortcutsTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    shortcutsTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    shortcutsTree->setMinimumWidth(350);
    
    // Connect double-click to edit
    connect(shortcutsTree, &QTreeWidget::itemDoubleClicked,
            this, &ControlPanelDialog::onShortcutItemDoubleClicked);
    
    layout->addWidget(shortcutsTree, 1);  // stretch factor 1
    
    // Button row
    QHBoxLayout *buttonLayout = new QHBoxLayout();
    
    QPushButton *editButton = new QPushButton(tr("Edit"), shortcutsTab);
    editButton->setToolTip(tr("Edit the selected shortcut"));
    connect(editButton, &QPushButton::clicked, this, &ControlPanelDialog::onEditShortcut);
    buttonLayout->addWidget(editButton);
    
    QPushButton *resetButton = new QPushButton(tr("Reset"), shortcutsTab);
    resetButton->setToolTip(tr("Reset the selected shortcut to default"));
    connect(resetButton, &QPushButton::clicked, this, &ControlPanelDialog::onResetShortcut);
    buttonLayout->addWidget(resetButton);
    
    buttonLayout->addStretch();
    
    resetAllShortcutsButton = new QPushButton(tr("Reset All to Defaults"), shortcutsTab);
    resetAllShortcutsButton->setToolTip(tr("Reset all shortcuts to their default values"));
    connect(resetAllShortcutsButton, &QPushButton::clicked, 
            this, &ControlPanelDialog::onResetAllShortcuts);
    buttonLayout->addWidget(resetAllShortcutsButton);
    
    layout->addLayout(buttonLayout);
    
    // Open config folder button
    QHBoxLayout *folderLayout = new QHBoxLayout();
    folderLayout->addStretch();
    
    openConfigFolderButton = new QPushButton(tr("Open Config Folder"), shortcutsTab);
    openConfigFolderButton->setToolTip(tr("Open the folder containing shortcuts.json"));
    connect(openConfigFolderButton, &QPushButton::clicked,
            this, &ControlPanelDialog::onOpenConfigFolder);
    folderLayout->addWidget(openConfigFolderButton);
    
    layout->addLayout(folderLayout);
    
    // Populate the tree with shortcuts
    populateShortcutsTree();
    
    tabWidget->addTab(shortcutsTab, tr("Shortcuts"));
}

void ControlPanelDialog::populateShortcutsTree()
{
    shortcutsTree->clear();
    
    ShortcutManager* sm = ShortcutManager::instance();
    QStringList categories = sm->allCategories();
    
    // Create category items
    QMap<QString, QTreeWidgetItem*> categoryItems;
    
    for (const QString& category : categories) {
        QTreeWidgetItem* catItem = new QTreeWidgetItem(shortcutsTree);
        catItem->setText(0, category);
        catItem->setFlags(catItem->flags() & ~Qt::ItemIsSelectable);
        catItem->setExpanded(true);
        
        // Style category header
        QFont boldFont = catItem->font(0);
        boldFont.setBold(true);
        catItem->setFont(0, boldFont);
        
        categoryItems[category] = catItem;
    }
    
    // Add action items under their categories
    for (const QString& category : categories) {
        QStringList actions = sm->actionsInCategory(category);
        QTreeWidgetItem* catItem = categoryItems[category];
        
        for (const QString& actionId : actions) {
            QTreeWidgetItem* item = new QTreeWidgetItem(catItem);
            item->setData(0, Qt::UserRole, actionId);  // Store actionId
            
            updateShortcutDisplay(item, actionId);
        }
    }
}

void ControlPanelDialog::updateShortcutDisplay(QTreeWidgetItem* item, const QString& actionId)
{
    ShortcutManager* sm = ShortcutManager::instance();
    
    QString displayName = sm->displayNameForAction(actionId);
    QString currentShortcut = sm->shortcutForAction(actionId);
    QString defaultShortcut = sm->defaultShortcutForAction(actionId);
    const QString mouse = sm->mouseForAction(actionId);
    bool isOverridden = sm->isUserOverridden(actionId);
    
    QStringList current{currentShortcut, KeyCaptureDialog::mouseText(mouse)};
    current.removeAll(QString());
    QString text = current.join(QStringLiteral(", "));
    if (!text.isEmpty() && sm->how(actionId) == ShortcutManager::How::Hold) {
        text = tr("%1 (hold)").arg(text);
    } else if (!text.isEmpty() && sm->how(actionId) == ShortcutManager::How::Switch) {
        text = tr("%1 (switch)").arg(text);
    }
    item->setText(0, displayName);
    item->setText(1, text);
    item->setText(2, defaultShortcut);
    
    // Highlight if overridden
    if (isOverridden) {
        item->setForeground(1, QColor("#e67e22"));  // Orange for custom
        QFont font = item->font(1);
        font.setBold(true);
        item->setFont(1, font);
    } else {
        item->setForeground(1, QColor("#999999"));  // Default color
        QFont font = item->font(1);
        font.setBold(false);
        item->setFont(1, font);
    }
    
    // Check for conflicts
    QStringList conflicts = sm->findConflicts(currentShortcut, actionId) + sm->findMouseConflicts(mouse, actionId);
    if (!conflicts.isEmpty()) {
        item->setForeground(1, QColor("#e74c3c"));  // Red for conflict
        QString conflictNames;
        for (const QString& conflictId : conflicts) {
            if (!conflictNames.isEmpty()) conflictNames += ", ";
            conflictNames += sm->displayNameForAction(conflictId);
        }
        item->setToolTip(1, tr("Conflict with: %1").arg(conflictNames));
    } else {
        item->setToolTip(1, QString());
    }
}

void ControlPanelDialog::onShortcutItemDoubleClicked(QTreeWidgetItem* item, int column)
{
    Q_UNUSED(column)
    
    if (!item) return;
    
    QString actionId = item->data(0, Qt::UserRole).toString();
    if (actionId.isEmpty()) return;  // Category item
    
    KeyCaptureDialog dialog(actionId, this);
    dialog.setWindowTitle(tr("Capture Shortcut for: %1").arg(item->text(0)));
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    ShortcutManager* sm = ShortcutManager::instance();
    const bool newKey = dialog.key() != sm->shortcutForAction(actionId);
    const bool newMouse = dialog.mouse() != sm->mouseForAction(actionId);
    const auto mayUse = [&](const QString& shortcut, const QStringList& conflicts) {
        if (conflicts.isEmpty()) {
            return true;
        }
        QStringList names;
        for (const QString& conflictId : conflicts) {
            names.append(QStringLiteral("• ") + sm->displayNameForAction(conflictId));
        }
        return QMessageBox::warning(this, tr("Shortcut Conflict"),
                   tr("The shortcut '%1' is already used by:\n%2\n\nDo you want to use it anyway?")
                       .arg(shortcut, names.join(QLatin1Char('\n'))),
                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
    };
    if ((newKey && !mayUse(dialog.key(), sm->findConflicts(dialog.key(), actionId)))
        || (newMouse && !mayUse(KeyCaptureDialog::mouseText(dialog.mouse()),
                                sm->findMouseConflicts(dialog.mouse(), actionId)))) {
        return;
    }
    if (newKey) {
        sm->setUserShortcut(actionId, dialog.key());
    }
    sm->setMouse(actionId, dialog.mouse());
    sm->setHow(actionId, dialog.how());
    sm->saveUserShortcuts();
    updateShortcutDisplay(item, actionId);
}

void ControlPanelDialog::onEditShortcut()
{
    QTreeWidgetItem* item = shortcutsTree->currentItem();
    if (item) {
        onShortcutItemDoubleClicked(item, 0);
    } else {
        QMessageBox::information(this, tr("No Selection"),
            tr("Please select a shortcut to edit."));
    }
}

void ControlPanelDialog::onResetShortcut()
{
    QTreeWidgetItem* item = shortcutsTree->currentItem();
    if (!item) {
        QMessageBox::information(this, tr("No Selection"),
            tr("Please select a shortcut to reset."));
        return;
    }
    
    QString actionId = item->data(0, Qt::UserRole).toString();
    if (actionId.isEmpty()) return;  // Category item
    
    ShortcutManager* sm = ShortcutManager::instance();
    
    if (!sm->isUserOverridden(actionId)) {
        QMessageBox::information(this, tr("Already Default"),
            tr("This shortcut is already using the default value."));
        return;
    }
    
    sm->clearUserShortcut(actionId);
    sm->saveUserShortcuts();
    
    // Update display
    updateShortcutDisplay(item, actionId);
}

void ControlPanelDialog::onResetAllShortcuts()
{
    QMessageBox::StandardButton reply = QMessageBox::question(
        this,
        tr("Reset All Shortcuts"),
        tr("Are you sure you want to reset all shortcuts to their default values?\n\n"
           "This cannot be undone."),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No
    );
    
    if (reply == QMessageBox::Yes) {
        ShortcutManager* sm = ShortcutManager::instance();
        sm->resetAllToDefaults();
        sm->saveUserShortcuts();
        
        // Refresh the entire tree
        populateShortcutsTree();
        
        QMessageBox::information(this, tr("Shortcuts Reset"),
            tr("All shortcuts have been reset to their default values."));
    }
}

void ControlPanelDialog::onOpenConfigFolder()
{
    ShortcutManager* sm = ShortcutManager::instance();
    QString configPath = sm->configFilePath();
    
    // Get the directory containing the config file
    QFileInfo fileInfo(configPath);
    QString folderPath = fileInfo.absolutePath();
    
    // Ensure the directory exists
    QDir dir(folderPath);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    
    // Open in file manager
    QDesktopServices::openUrl(QUrl::fromLocalFile(folderPath));
}

void ControlPanelDialog::onPageSizePresetChanged(int index) {
    if (index < 0 || !pageSizeCombo || !pageSizeDimLabel) return;
    
    QSizeF size = pageSizeCombo->itemData(index).toSizeF();
    pageSizeDimLabel->setText(tr("%1 × %2 px (at 96 DPI)")
        .arg(static_cast<int>(size.width()))
        .arg(static_cast<int>(size.height())));
}

void ControlPanelDialog::chooseBackgroundColor() {
    QColor chosen = QColorDialog::getColor(selectedBgColor, this, tr("Select Background Color"));
    if (chosen.isValid()) {
        selectedBgColor = chosen;
        bgColorButton->setStyleSheet(QString("background-color: %1").arg(selectedBgColor.name()));
    }
}

void ControlPanelDialog::chooseGridColor() {
    QColor chosen = QColorDialog::getColor(selectedGridColor, this, tr("Select Grid/Line Color"));
    if (chosen.isValid()) {
        selectedGridColor = chosen;
        gridColorButton->setStyleSheet(QString("background-color: %1").arg(selectedGridColor.name()));
    }
}

void ControlPanelDialog::createThemeTab() {
    themeTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(themeTab);
    
    lookCombo = new QComboBox(themeTab);
    lookCombo->addItem(tr("As the system"), QStringLiteral("system"));
    lookCombo->addItem(tr("Light"), QStringLiteral("light"));
    lookCombo->addItem(tr("Dark"), QStringLiteral("dark"));
    QHBoxLayout *lookLayout = new QHBoxLayout();
    lookLayout->addWidget(new QLabel(tr("Light or dark:"), themeTab));
    lookLayout->addWidget(lookCombo);
    lookLayout->addStretch();
    layout->addLayout(lookLayout);
    
#ifdef SPEEDYNOTE_QUICK
    // Not translated: only in test builds, until the new UI is finished (beta1)
    newUiCheckbox = new QCheckBox(QStringLiteral("New interface, unfinished (after a restart)"), themeTab);
    layout->addWidget(newUiCheckbox);
#endif
    
    // Custom accent color
    useCustomAccentCheckbox = new QCheckBox(tr("Use Custom Accent Color"), themeTab);
    layout->addWidget(useCustomAccentCheckbox);
    
    QLabel *accentColorLabel = new QLabel(tr("Accent Color:"), themeTab);
    accentColorButton = new QPushButton(themeTab);
    accentColorButton->setFixedSize(100, 30);
    connect(accentColorButton, &QPushButton::clicked, this, &ControlPanelDialog::chooseAccentColor);
    
    QHBoxLayout *accentColorLayout = new QHBoxLayout();
    accentColorLayout->addWidget(accentColorLabel);
    accentColorLayout->addWidget(accentColorButton);
    accentColorLayout->addStretch();
    layout->addLayout(accentColorLayout);
    
    QLabel *accentColorNote = new QLabel(tr("When enabled, use a custom accent color instead of the system accent color for the toolbar, dial, and tab selection."));
    accentColorNote->setWordWrap(true);
    accentColorNote->setStyleSheet("color: gray; font-size: 10px;");
    layout->addWidget(accentColorNote);
    
    // Enable/disable accent color button based on checkbox
    connect(useCustomAccentCheckbox, &QCheckBox::toggled, accentColorButton, &QPushButton::setEnabled);
    connect(useCustomAccentCheckbox, &QCheckBox::toggled, accentColorLabel, &QLabel::setEnabled);
    

    layout->addSpacing(15);
    
    // PDF dark mode (lightness inversion)
    pdfDarkModeCheckbox = new QCheckBox(tr("Invert PDF Lightness in Dark Mode"), themeTab);
    layout->addWidget(pdfDarkModeCheckbox);

    QLabel *pdfDarkModeNote = new QLabel(tr("When enabled and dark mode is active, PDF page backgrounds are darkened "
        "by inverting lightness (HSL). White pages become dark and dark text becomes "
        "light, while colours keep their hue. Disable this if you prefer the original "
        "PDF colours."), themeTab);
    pdfDarkModeNote->setWordWrap(true);
    pdfDarkModeNote->setStyleSheet("color: gray; font-size: 10px;");
    layout->addWidget(pdfDarkModeNote);

    layout->addSpacing(5);

    // Image region detection bypass (sub-option of PDF dark mode)
    skipImageMaskingCheckbox = new QCheckBox(tr("Invert entire page including images"), themeTab);
    layout->addWidget(skipImageMaskingCheckbox);

    QLabel *skipImageMaskingNote = new QLabel(tr("By default, embedded photos and figures are detected and excluded from "
        "inversion. Enable this to invert every pixel on the page. Useful for PDFs "
        "that consist mainly of black-and-white diagrams or graphs."), themeTab);
    skipImageMaskingNote->setWordWrap(true);
    skipImageMaskingNote->setStyleSheet("color: gray; font-size: 10px;");
    layout->addWidget(skipImageMaskingNote);

    // Only enable the sub-option when PDF dark mode is checked
    auto updateSkipEnabled = [this]() {
        bool on = pdfDarkModeCheckbox->isChecked();
        skipImageMaskingCheckbox->setEnabled(on);
    };
    connect(pdfDarkModeCheckbox, &QCheckBox::toggled, this, updateSkipEnabled);
    updateSkipEnabled();

    // --- Scroll bar placement (Plan SB4) -----------------------------------
    layout->addSpacing(15);

    QLabel *scrollBarSectionLabel = new QLabel(tr("Scroll Bar"), themeTab);
    scrollBarSectionLabel->setStyleSheet("font-weight: bold; margin-top: 10px;");
    layout->addWidget(scrollBarSectionLabel);

    // Page-axis (vertical) bar edge: Left / Right.
    QHBoxLayout *vEdgeLayout = new QHBoxLayout();
    QLabel *vEdgeLabel = new QLabel(tr("Page scroll bar side:"), themeTab);
    QComboBox *vEdgeCombo = new QComboBox(themeTab);
    vEdgeCombo->addItem(tr("Left"));
    vEdgeCombo->addItem(tr("Right"));
    vEdgeLayout->addWidget(vEdgeLabel);
    vEdgeLayout->addWidget(vEdgeCombo);
    vEdgeLayout->addStretch();
    layout->addLayout(vEdgeLayout);

    // Cross-axis (horizontal) bar edge: Top / Bottom.
    QHBoxLayout *hEdgeLayout = new QHBoxLayout();
    QLabel *hEdgeLabel = new QLabel(tr("Horizontal scroll bar side:"), themeTab);
    QComboBox *hEdgeCombo = new QComboBox(themeTab);
    hEdgeCombo->addItem(tr("Top"));
    hEdgeCombo->addItem(tr("Bottom"));
    hEdgeLayout->addWidget(hEdgeLabel);
    hEdgeLayout->addWidget(hEdgeCombo);
    hEdgeLayout->addStretch();
    layout->addLayout(hEdgeLayout);

    QCheckBox *pinScrollBarsCheckbox = new QCheckBox(tr("Keep scroll bars always visible"), themeTab);
    layout->addWidget(pinScrollBarsCheckbox);

    QLabel *scrollBarNote = new QLabel(tr("Choose which edge each scroll bar docks against (right-side placement can "
        "help avoid accidental palm input for pen users). When not pinned, bars float in on pen or cursor "
        "proximity and fade out after a moment."), themeTab);
    scrollBarNote->setWordWrap(true);
    scrollBarNote->setStyleSheet("color: gray; font-size: 10px;");
    layout->addWidget(scrollBarNote);

    vEdgeCombo->setCurrentIndex(Settings::get(Option::scrollBarVerticalEdge) == QLatin1String("Right") ? 1 : 0);
    hEdgeCombo->setCurrentIndex(Settings::get(Option::scrollBarHorizontalEdge) == QLatin1String("Bottom") ? 1 : 0);
    pinScrollBarsCheckbox->setChecked(
        Settings::get(Option::scrollBarPinned, SplitViewManager::defaultScrollBarsPinned()));

    // Right away, to see what it is like
    connect(vEdgeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [](int index) {
        Settings::set(Option::scrollBarVerticalEdge, index == 1 ? QStringLiteral("Right") : QStringLiteral("Left"));
    });
    connect(hEdgeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [](int index) {
        Settings::set(Option::scrollBarHorizontalEdge, index == 1 ? QStringLiteral("Bottom") : QStringLiteral("Top"));
    });
    connect(pinScrollBarsCheckbox, &QCheckBox::toggled, this,
            [](bool checked) { Settings::set(Option::scrollBarPinned, checked); });

    layout->addStretch();
    
    tabWidget->addTab(themeTab, tr("Theme"));
}

void ControlPanelDialog::chooseAccentColor() {
    QColor chosen = QColorDialog::getColor(selectedAccentColor, this, tr("Select Accent Color"));
    if (chosen.isValid()) {
        selectedAccentColor = chosen;
        accentColorButton->setStyleSheet(QString("background-color: %1").arg(selectedAccentColor.name()));
    }
}


void ControlPanelDialog::createAboutTab() {
    aboutTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(aboutTab);
    
    // Add some spacing at the top
    layout->addSpacing(20);
    
    // Application icon — render SVG explicitly via QSvgRenderer so it works
    // both as a raw executable and inside a .app bundle (QPixmap relies on
    // the SVG image-format plugin which macdeployqt may not bundle).
    QLabel *iconLabel = new QLabel(aboutTab);
    QSvgRenderer svgRenderer(QString(":/resources/icons/mainicon.svg"));
    if (svgRenderer.isValid()) {
        const int iconSize = 128;
        const qreal dpr = iconLabel->devicePixelRatioF();
        QPixmap iconPixmap(QSize(iconSize, iconSize) * dpr);
        iconPixmap.setDevicePixelRatio(dpr);
        iconPixmap.fill(Qt::transparent);
        QPainter painter(&iconPixmap);
        svgRenderer.render(&painter, QRectF(0, 0, iconSize, iconSize));
        painter.end();
        iconLabel->setPixmap(iconPixmap);
    } else {
        // Fallback text if icon can't be loaded
        iconLabel->setText("📝");
        iconLabel->setStyleSheet("font-size: 64px;");
    }
    iconLabel->setAlignment(Qt::AlignCenter);
    layout->addWidget(iconLabel);
    
    layout->addSpacing(10);
    
    // Application name
    QLabel *appNameLabel = new QLabel(tr("SpeedyNote"), aboutTab);
    appNameLabel->setAlignment(Qt::AlignCenter);
    appNameLabel->setStyleSheet("font-size: 24px; font-weight: bold");
    layout->addWidget(appNameLabel);
    
    layout->addSpacing(5);
    
    // Version
    QLabel *versionLabel = new QLabel(tr("Version %1").arg(APP_VERSION), aboutTab);
    versionLabel->setAlignment(Qt::AlignCenter);
    versionLabel->setStyleSheet("font-size: 14px; color: #7f8c8d;");
    layout->addWidget(versionLabel);
    
    layout->addSpacing(15);
    
    // Description
    QLabel *descriptionLabel = new QLabel(tr("A fast and intuitive note-taking application with PDF annotation support"), aboutTab);
    descriptionLabel->setAlignment(Qt::AlignCenter);
    descriptionLabel->setWordWrap(true);
    descriptionLabel->setStyleSheet("font-size: 12px; padding: 0 20px;");
    layout->addWidget(descriptionLabel);
    
    layout->addSpacing(20);
    
    // Author information
    QLabel *authorLabel = new QLabel(tr("Developed by GitHub @alpha-liu-01 and various contributors"), aboutTab);
    authorLabel->setAlignment(Qt::AlignCenter);
    authorLabel->setStyleSheet("font-size: 12px");
    layout->addWidget(authorLabel);
    
    layout->addSpacing(10);
    
    // Copyright
    QLabel *copyrightLabel = new QLabel(tr("© 2026 SpeedyNote. All rights reserved."), aboutTab);
    copyrightLabel->setAlignment(Qt::AlignCenter);
    copyrightLabel->setStyleSheet("font-size: 10px; color: #95a5a6;");
    layout->addWidget(copyrightLabel);

#ifdef Q_OS_HARMONY
    // Where notebooks are stored cannot be worked out from the app on HarmonyOS.
    // A device without user-folder support has no /storage in its sandbox at all,
    // so the file dialog simply offers fewer places to look and nothing says why;
    // the first tester to hit it went looking through 计算机/data for a folder that
    // was never going to be there. The state is put here because a screenshot of
    // this tab is something a tester can send, unlike a hilog capture, and because
    // an unsupported device and a refused permission need opposite advice.
    layout->addSpacing(15);

    QLabel *storageLabel = new QLabel(aboutTab);
    storageLabel->setAlignment(Qt::AlignCenter);
    storageLabel->setWordWrap(true);
    storageLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    storageLabel->setStyleSheet("color: #7f8c8d;");
    storageLabel->setFont(DialogSizing::scaledFont(storageLabel->font(), 0.85));

    QString storageText = HarmonyEnvironment::hasUserDocumentsAccess()
                              ? tr("Notebooks are saved in your Documents folder:")
                              : tr("Notebooks are saved in private app storage:");
    storageText += QLatin1Char('\n') + HarmonyEnvironment::writableDocumentsRoot();

    const QString storageDetail = HarmonyEnvironment::accessFailureDetail();
    if (!storageDetail.isEmpty()) {
        storageText += QLatin1Char('\n') + storageDetail;
    }

    // Only worth showing where it decides something: with real Documents access,
    // PDFs are opened by path and persistent grants are moot.
    if (!HarmonyEnvironment::hasUserDocumentsAccess()) {
        storageText += QLatin1Char('\n') + HarmonyPersistentGrant::capabilityDetail();
    }
    storageLabel->setText(storageText);
    layout->addWidget(storageLabel);
#endif
    
    // Add stretch to push everything to the top
    layout->addStretch();
    
    // Built with Qt info
    QLabel *qtLabel = new QLabel(tr("Built with Qt %1").arg(QT_VERSION_STR), aboutTab);
    qtLabel->setAlignment(Qt::AlignCenter);
    qtLabel->setStyleSheet("font-size: 9px; color: #bdc3c7;");
    layout->addWidget(qtLabel);
    
    layout->addSpacing(10);
    
    tabWidget->addTab(aboutTab, tr("About"));
}

void ControlPanelDialog::createCacheTab() {
    cacheTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(cacheTab);

    autoSaveCheck = new QCheckBox(tr("Save notebooks automatically"), cacheTab);
    autoSaveCheck->setChecked(Settings::get(Option::autoSave));
    layout->addWidget(autoSaveCheck);
    QLabel *autoSaveNote = new QLabel(
        tr("Otherwise they are only saved when you do it, and closing one asks."), cacheTab);
    autoSaveNote->setWordWrap(true);
    autoSaveNote->setStyleSheet("color: gray; font-size: 11px;");
    layout->addWidget(autoSaveNote);

    // Earlier versions, and everything else that is kept outside of notebooks
    layout->addSpacing(20);
    QLabel *historyTitle = new QLabel(tr("History"), cacheTab);
    historyTitle->setStyleSheet("font-weight: bold;");
    layout->addWidget(historyTitle);
    QLabel *historyNote = new QLabel(
        tr("Earlier versions of your notebooks are kept on this device for a month, up to %1 MB. "
           "They are in the menu of a notebook, under \"History...\".")
            .arg(StorageCare::limits.most / (1024 * 1024)), cacheTab);
    historyNote->setWordWrap(true);
    historyNote->setStyleSheet("color: gray; font-size: 11px;");
    layout->addWidget(historyNote);
    QHBoxLayout *historyRow = new QHBoxLayout();
    QLabel *historySize = new QLabel(cacheTab);
    historySize->setWordWrap(true);
    QPushButton *clearHistory = new QPushButton(tr("Clear History..."), cacheTab);
    historyRow->addWidget(historySize, 1);
    historyRow->addWidget(clearHistory);
    layout->addLayout(historyRow);

    // There may be thousands of files
    auto *sizes = new QFutureWatcher<StorageCare::Sizes>(cacheTab);
    const auto measure = [historySize, clearHistory, sizes](bool clearFirst) {
        historySize->setText(tr("Calculating..."));
        clearHistory->setEnabled(false);
        sizes->setFuture(QtConcurrent::run([clearFirst] {
            if (clearFirst) {
                StorageCare::clearHistory();
            }
            return StorageCare::sizes();
        }));
    };
    connect(sizes, &QFutureWatcher<StorageCare::Sizes>::finished, historySize, [historySize, clearHistory, sizes] {
        const StorageCare::Sizes now = sizes->result();
        const auto text = [](qint64 bytes) { return QLocale().formattedDataSize(bytes, 1); };
        QString line = tr("Earlier versions: %1").arg(text(now.history));
        if (now.oldCopies > 0) {
            line += QLatin1Char('\n') + tr("Copies for SpeedyNote 1.x: %1").arg(text(now.oldCopies));
        }
        line += QLatin1Char('\n') + tr("Positions and indexes: %1").arg(text(now.other));
        historySize->setText(line);
        clearHistory->setEnabled(now.history > 0);
    });
    connect(clearHistory, &QPushButton::clicked, this, [this, measure] {
        QMessageBox box(QMessageBox::Question, tr("Clear History"),
                        tr("Delete the earlier versions of all notebooks?"), QMessageBox::Cancel, this);
        box.setInformativeText(tr("The notebooks themselves stay as they are. This can't be undone."));
        QPushButton *clear = box.addButton(tr("Delete"), QMessageBox::DestructiveRole);
        box.exec();
        if (box.clickedButton() == clear) {
            measure(true);
        }
    });
    measure(false);

    // R2: rendered PDF pages held in memory (app-wide tile cache, automatic
    // budget). Read-only; the cache trims itself.
    if (const PdfTileCache* pdfCache = PdfTileCache::existingInstance()) {
        const PdfTileCache::Stats pdf = pdfCache->stats();
        const auto mb = [](qint64 bytes) { return QString::number(bytes / 1024.0 / 1024.0, 'f', 0); };
        layout->addSpacing(20);
        QLabel *pdfCacheLabel = new QLabel(
            tr("Rendered PDF pages in memory: %1 MB of %2 MB")
                .arg(mb(pdf.detailBytes + pdf.baseBytes))
                .arg(mb(pdf.detailBudget + pdf.baseBudget)),
            cacheTab);
        pdfCacheLabel->setWordWrap(true);
        layout->addWidget(pdfCacheLabel);
    }

    layout->addStretch();
    tabWidget->addTab(cacheTab, tr("Storage"));
}

void ControlPanelDialog::createLanguageTab() {
    languageTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(languageTab);
    
    // Add some spacing at the top
    layout->addSpacing(10);
    
    // Title and description
    QLabel *titleLabel = new QLabel(tr("Language Settings"), languageTab);
    titleLabel->setStyleSheet("font-size: 16px; font-weight: bold;");
    layout->addWidget(titleLabel);
    
    layout->addSpacing(10);
    
    // Use system language checkbox
    useSystemLanguageCheckbox = new QCheckBox(tr("Use System Language (Auto-detect)"), languageTab);
    layout->addWidget(useSystemLanguageCheckbox);
    
    QLabel *systemNote = new QLabel(tr("When enabled, SpeedyNote will automatically detect and use your system's language setting."), languageTab);
    systemNote->setWordWrap(true);
    systemNote->setStyleSheet("color: gray; font-size: 11px; margin-bottom: 15px;");
    layout->addWidget(systemNote);
    
    // Manual language selection
    QLabel *manualLabel = new QLabel(tr("Manual Language Override:"), languageTab);
    manualLabel->setStyleSheet("font-weight: bold;");
    layout->addWidget(manualLabel);
    
    // Read saved language settings once — used both for combo population (so
    // a saved-but-uninstalled language still appears) and for initial state.
    const bool useSystemLang   = Settings::get(Option::useSystemLanguage);
    const QString overrideLang = Settings::get(Option::language);

    languageCombo = new QComboBox(languageTab);
    for (const auto& lang : discoverAvailableLanguages(overrideLang)) {
        languageCombo->addItem(lang.displayName, lang.code);
        if (!lang.installed) {
            // Grey out the "not installed" entry but still allow selection so the
            // user can see their saved choice and can change it.
            const int idx = languageCombo->count() - 1;
            languageCombo->setItemData(idx, QColor(Qt::gray), Qt::ForegroundRole);
        }
    }
    useSystemLanguageCheckbox->setChecked(useSystemLang);
    languageCombo->setEnabled(!useSystemLang);
    const int savedIdx = languageCombo->findData(overrideLang);
    if (savedIdx >= 0) languageCombo->setCurrentIndex(savedIdx);
    layout->addWidget(languageCombo);
    
    QLabel *manualNote = new QLabel(tr("Select a specific language to override the system setting. Changes take effect after restarting the application."), languageTab);
    manualNote->setWordWrap(true);
    manualNote->setStyleSheet("color: gray; font-size: 11px; margin-bottom: 15px;");
    layout->addWidget(manualNote);
    
    // Current language status
    QLabel *statusLabel = new QLabel(tr("Current Language Status:"), languageTab);
    statusLabel->setStyleSheet("font-weight: bold; margin-top: 20px;");
    layout->addWidget(statusLabel);
    
    // Show current language
    const QString currentLocale = QLocale::system().name();
    const QString currentLangCode = currentLocale.section('_', 0, 0);
    QString currentLangName = buildDisplayName(currentLangCode);
    if (currentLangName == currentLangCode) {
        currentLangName = tr("Unknown");
    }
    
    QLabel *currentLabel = new QLabel(tr("System Language: %1 (%2)").arg(currentLangName).arg(currentLocale), languageTab);
    currentLabel->setStyleSheet("margin-left: 10px;");
    layout->addWidget(currentLabel);
    
    // Connect checkbox to enable/disable combo
    connect(useSystemLanguageCheckbox, &QCheckBox::toggled, this, [this](bool checked) {
        languageCombo->setEnabled(!checked);
    });

    // === Handwriting Recognition Language ===
    layout->addSpacing(20);

    QLabel *ocrTitle = new QLabel(tr("Handwriting Recognition Language"), languageTab);
    ocrTitle->setStyleSheet("font-size: 14px; font-weight: bold;");
    layout->addWidget(ocrTitle);

    layout->addSpacing(5);

    QLabel *ocrDesc = new QLabel(
        tr("Default language for OCR handwriting recognition. Individual documents can override this in the overflow menu."),
        languageTab);
    ocrDesc->setWordWrap(true);
    ocrDesc->setStyleSheet("color: gray; font-size: 11px; margin-bottom: 10px;");
    layout->addWidget(ocrDesc);

    ocrLanguageCombo = new QComboBox(languageTab);
    ocrLanguageCombo->addItem(m_ocr->anyLanguageName(), QString());
    ocrLanguageCombo->setItemData(0, m_ocr->anyLanguageHint(), Qt::ToolTipRole);
    const QStringList languages = m_ocr->languages();
    for (const QString& lang : languages) {
        // Friendly name from the BCP-47 tag, e.g. "Russian (ru-RU)".
        const QString name = QLocale::languageToString(QLocale(lang).language());
        QString label = name.isEmpty() || name == QLatin1String("C") ? lang : tr("%1 (%2)").arg(name, lang);
        if (m_ocr->needsDownload(lang)) {
            label += tr(" - needs download");
        }
        ocrLanguageCombo->addItem(label, lang);
    }
    layout->addWidget(ocrLanguageCombo);

    // The engine may not have told its languages yet: then the choice is kept all the same.
    const QString savedOcrLang = Settings::get(Option::ocrLanguage);
    if (ocrLanguageCombo->findData(savedOcrLang) < 0) {
        ocrLanguageCombo->addItem(savedOcrLang, savedOcrLang);
    }
    ocrLanguageCombo->setCurrentIndex(ocrLanguageCombo->findData(savedOcrLang));

    // Add stretch to push everything to the top
    layout->addStretch();
    
    tabWidget->addTab(languageTab, tr("Language"));
}


// ===== Stylus Tab (Linux Only) =====

#ifdef Q_OS_LINUX
void ControlPanelDialog::createStylusTab() {
    stylusTab = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(stylusTab);
    
    // Palm rejection section
    QLabel *palmRejectionSectionLabel = new QLabel(tr("Palm Rejection"), stylusTab);
    palmRejectionSectionLabel->setStyleSheet("font-weight: bold; font-size: 14px;");
    layout->addWidget(palmRejectionSectionLabel);
    
    palmRejectionCheckbox = new QCheckBox(tr("Disable touch gestures when stylus is active"), stylusTab);
    palmRejectionCheckbox->setChecked(Settings::get(Option::palmRejection));
    layout->addWidget(palmRejectionCheckbox);
    
    // Delay spinbox row
    QHBoxLayout *palmDelayLayout = new QHBoxLayout();
    QLabel *palmDelayLabel = new QLabel(tr("Restore delay:"), stylusTab);
    palmRejectionDelaySpinBox = new QSpinBox(stylusTab);
    palmRejectionDelaySpinBox->setRange(0, 5000);
    palmRejectionDelaySpinBox->setSingleStep(100);
    palmRejectionDelaySpinBox->setSuffix(" ms");
    palmRejectionDelaySpinBox->setValue(Settings::get(Option::palmRejectionDelayMs));
    palmRejectionDelaySpinBox->setEnabled(palmRejectionCheckbox->isChecked());
    palmDelayLayout->addWidget(palmDelayLabel);
    palmDelayLayout->addWidget(palmRejectionDelaySpinBox);
    palmDelayLayout->addStretch();
    layout->addLayout(palmDelayLayout);
    
    QLabel *palmRejectionNote = new QLabel(
        tr("When enabled, touch gestures are temporarily disabled while the stylus is "
           "hovering or touching the screen. After the stylus leaves, touch gestures are "
           "restored after the specified delay.\n\n"
           "This helps prevent accidental palm touches while writing. "
           "Only affects Y-Axis Only and Full touch gesture modes."), stylusTab);
    palmRejectionNote->setWordWrap(true);
    palmRejectionNote->setStyleSheet("color: gray; font-size: 10px;");
    layout->addWidget(palmRejectionNote);
    
    // Connect checkbox to enable/disable delay spinbox
    connect(palmRejectionCheckbox, &QCheckBox::toggled, palmRejectionDelaySpinBox, &QSpinBox::setEnabled);
    
    // Apply settings immediately when changed
    connect(palmRejectionCheckbox, &QCheckBox::toggled, this,
            [](bool checked) { Settings::set(Option::palmRejection, checked); });
    
    connect(palmRejectionDelaySpinBox, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [](int value) { Settings::set(Option::palmRejectionDelayMs, value); });
    
    layout->addStretch();
    tabWidget->addTab(stylusTab, tr("Stylus"));
}
#endif

