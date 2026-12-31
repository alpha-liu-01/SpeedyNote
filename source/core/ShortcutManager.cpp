#include "ShortcutManager.h"

#include <algorithm>

#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QRegularExpression>
#include <QSet>

// ============================================================================
// Shortcut Normalization Helper
// ============================================================================

/**
 * @brief Normalize a shortcut string to use number keys instead of shifted symbols.
 * 
 * When Shift is pressed with number keys, Qt may report the shifted symbol
 * (e.g., "Ctrl+Shift+!" instead of "Ctrl+Shift+1"). This function converts
 * these back to the base number format for consistent storage and matching.
 */
static QString normalizeShortcut(const QString& shortcut)
{
    if (shortcut.isEmpty()) {
        return shortcut;
    }
    
    // Only normalize if Shift is present and the shortcut ends with a shifted symbol
    if (!shortcut.contains("Shift+", Qt::CaseInsensitive)) {
        return shortcut;
    }
    
    // Map of shifted symbols to their base number keys
    static const QHash<QChar, QChar> shiftedToNumber = {
        {'!', '1'}, {'@', '2'}, {'#', '3'}, {'$', '4'}, {'%', '5'},
        {'^', '6'}, {'&', '7'}, {'*', '8'}, {'(', '9'}, {')', '0'}
    };
    
    // Check if the last character is a shifted symbol
    QChar lastChar = shortcut.at(shortcut.length() - 1);
    if (shiftedToNumber.contains(lastChar)) {
        QString normalized = shortcut;
        normalized.chop(1);
        normalized.append(shiftedToNumber.value(lastChar));
        return normalized;
    }
    
    return shortcut;
}

/// As stored, in the order of ShortcutManager::How
/// The category of what the file has a shortcut for, though there is no such action (any more)
constexpr char kNotThere[] = "Unknown";

static const QStringList& howNames()
{
    static const QStringList names = {QStringLiteral("press"), QStringLiteral("hold"), QStringLiteral("switch")};
    return names;
}

// ============================================================================
// Singleton Instance
// ============================================================================

ShortcutManager* ShortcutManager::s_instance = nullptr;

ShortcutManager* ShortcutManager::instance()
{
    if (!s_instance) {
        s_instance = new ShortcutManager();
        s_instance->registerDefaults();  // Register all default shortcuts first
        s_instance->loadUserShortcuts(); // Then load user overrides
    }
    return s_instance;
}

// ============================================================================
// Constructor
// ============================================================================

ShortcutManager::ShortcutManager(QObject* parent)
    : QObject(parent)
{
    // Determine config file path
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    
    // Ensure directory exists
    QDir dir(configDir);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    
    m_configPath = configDir + "/shortcuts.json";

    // MAC.1: keep registry QAction shortcuts in sync with user remaps.
    // shortcutChanged is emitted whenever the effective shortcut changes
    // (set/clear user override). If a QAction has been instantiated for the
    // affected ID, refresh its shortcut so menu items / addAction consumers
    // reflect the new binding immediately.
    connect(this, &ShortcutManager::shortcutChanged, this, &ShortcutManager::applyKey);

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ShortcutManager] Config path:" << m_configPath;
#endif
}

// ============================================================================
// Default Shortcuts Registration
// ============================================================================

void ShortcutManager::registerDefaults()
{
    // ===== File Operations =====
    registerAction("file.save", "Ctrl+S", tr("Save Document"), tr("File"));
    registerAction("file.save_as", "Ctrl+Shift+S", tr("Save As..."), tr("File"));  // MAC.3
    registerAction("file.new_paged", "Ctrl+N", tr("New Paged Notebook"), tr("File"));
    registerAction("file.new_edgeless", "Ctrl+Shift+N", tr("New Edgeless Canvas"), tr("File"));
    registerAction("file.open_pdf", "Ctrl+O", tr("Open PDF"), tr("File"));
    registerAction("file.open_notebook", "Ctrl+Shift+O", tr("Open Notebook"), tr("File"));
    registerAction("file.close_tab", "Ctrl+W", tr("Close Tab"), tr("File"));
    registerAction("file.history", "Ctrl+Alt+H", tr("History..."), tr("File"));
    registerAction("file.export", "Ctrl+Shift+E", tr("Export/Share"), tr("File"));
    registerAction("file.export_pdf", "Ctrl+P", tr("Export to PDF"), tr("File"));
    
    // ===== Document/Page Operations =====
    registerAction("document.add_page", "Ctrl+Shift+A", tr("Add Page (Append)"), tr("Document"));
    registerAction("document.insert_page", "Ctrl+Shift+I", tr("Insert Page"), tr("Document"));
    registerAction("document.delete_page", "Ctrl+Shift+D", tr("Delete Page"), tr("Document"));
    
    // ===== Navigation =====
    registerAction("navigation.launcher", "Ctrl+L", tr("Toggle Launcher"), tr("Navigation"));
    // Page navigation - only for paged documents (not edgeless)
    registerAction("navigation.prev_page", "Page Up", tr("Previous Page"), tr("Navigation"), Scope::PagedOnly);
    registerAction("navigation.next_page", "Page Down", tr("Next Page"), tr("Navigation"), Scope::PagedOnly);
    registerAction("navigation.first_page", "Home", tr("First Page"), tr("Navigation"), Scope::PagedOnly);
    registerAction("navigation.last_page", "End", tr("Last Page"), tr("Navigation"), Scope::PagedOnly);
    registerAction("navigation.go_to_page", "Ctrl+G", tr("Go to Page..."), tr("Navigation"), Scope::PagedOnly);
    // Tab navigation - global
    registerAction("navigation.next_tab", "Ctrl+Tab", tr("Next Tab"), tr("Navigation"));
    registerAction("navigation.prev_tab", "Ctrl+Shift+Tab", tr("Previous Tab"), tr("Navigation"));
    registerAction("navigation.escape", "Escape", tr("Escape/Cancel"), tr("Navigation"));
    
    // ===== Tools (Photoshop-style) =====
    registerAction("tool.pen", "B", tr("Pen Tool"), tr("Tools"));
    registerAction("tool.eraser", "E", tr("Eraser Tool"), tr("Tools"));
    registerAction("tool.lasso", "L", tr("Lasso Tool"), tr("Tools"));
    registerAction("tool.highlighter", "T", tr("Text Highlighter Tool"), tr("Tools"));
    registerAction("tool.marker", "M", tr("Marker Tool"), tr("Tools"));
    registerAction("tool.object_select", "V", tr("Object Select Tool"), tr("Tools"));
    registerAction("tool.pan", "H", tr("Pan Tool (Hold)"), tr("Tools"));
    registerAction("tool.laser", "P", tr("Laser Pointer"), tr("Tools"));
    // Cycle the active tool's color / thickness presets (single-key, remappable).
    // Color applies to Pen/Marker/Highlighter; thickness to Pen/Marker/Eraser.
    registerAction("tool.cycle_color", "C", tr("Cycle Tool Color"), tr("Tools"));
    registerAction("tool.cycle_thickness", "X", tr("Cycle Tool Thickness"), tr("Tools"));
    
    // ===== Editing =====
    registerAction("edit.undo", "Ctrl+Z", tr("Undo"), tr("Edit"));
    registerAction("edit.redo", "Ctrl+Shift+Z", tr("Redo"), tr("Edit"));
    registerAction("edit.redo_alt", "Ctrl+Y", tr("Redo (Alternative)"), tr("Edit"));
    registerAction("edit.copy", "Ctrl+C", tr("Copy"), tr("Edit"));
    registerAction("edit.cut", "Ctrl+X", tr("Cut"), tr("Edit"));
    registerAction("edit.paste", "Ctrl+V", tr("Paste"), tr("Edit"));
    registerAction("edit.delete", "Delete", tr("Delete"), tr("Edit"));
    registerAction("edit.select_all", "Ctrl+A", tr("Select All"), tr("Edit"));
    registerAction("edit.deselect", "Ctrl+D", tr("Deselect"), tr("Edit"));
    
    // ===== Zoom =====
    registerAction("zoom.in", "Ctrl++", tr("Zoom In"), tr("Zoom"));
    registerAction("zoom.in_alt", "Ctrl+=", tr("Zoom In (Alternative)"), tr("Zoom"));
    registerAction("zoom.out", "Ctrl+-", tr("Zoom Out"), tr("Zoom"));
    registerAction("zoom.fit", "Ctrl+0", tr("Zoom to Fit"), tr("Zoom"));
    registerAction("zoom.100", "Ctrl+1", tr("Zoom to 100%"), tr("Zoom"));
    registerAction("zoom.fit_width", "Ctrl+2", tr("Zoom to Fit Width"), tr("Zoom"));
    
    // ===== Object Z-Order (Photoshop-style) =====
    registerAction("object.bring_front", "Ctrl+Shift+]", tr("Bring to Front"), tr("Objects"));
    registerAction("object.bring_forward", "Ctrl+]", tr("Bring Forward"), tr("Objects"));
    registerAction("object.send_backward", "Ctrl+[", tr("Send Backward"), tr("Objects"));
    registerAction("object.send_back", "Ctrl+Shift+[", tr("Send to Back"), tr("Objects"));
    
    // ===== Object Affinity (SpeedyNote-specific) =====
    registerAction("object.affinity_up", "Alt+]", tr("Increase Affinity"), tr("Objects"));
    registerAction("object.affinity_down", "Alt+[", tr("Decrease Affinity"), tr("Objects"));
    registerAction("object.affinity_background", "Alt+\\", tr("Send to Background"), tr("Objects"));
    
    // ===== Object tool subtypes =====
    registerAction("object.mode_image", "I", tr("Image Object Tool"), tr("Tools"));
    registerAction("object.mode_link", "Ctrl+.", tr("Link Object Tool"), tr("Tools"));
    registerAction("object.mode_text", "Ctrl+T", tr("Text Object Tool"), tr("Tools"));

    // ===== Shared object action mode =====
    registerAction("object.mode_create", "Ctrl+6", tr("Object Add Mode"), tr("Objects"));
    registerAction("object.mode_select", "Ctrl+7", tr("Object Select Mode"), tr("Objects"));
    
    // ===== Link Slots =====
    registerAction("link.slot_1", "Ctrl+8", tr("Activate Link Slot 1"), tr("Links"));
    registerAction("link.slot_2", "Ctrl+9", tr("Activate Link Slot 2"), tr("Links"));
    registerAction("link.slot_3", "Alt+0", tr("Activate Link Slot 3"), tr("Links"));
    
    // ===== Layer Operations =====
    registerAction("layer.new", "Ctrl+Alt+Shift+N", tr("New Layer"), tr("Layers"));
    registerAction("layer.toggle_visibility", "Ctrl+,", tr("Toggle Layer Visibility"), tr("Layers"));
    registerAction("layer.select_all", "Ctrl+Alt+A", tr("Select All Layers"), tr("Layers"));
    registerAction("layer.select_top", "Alt+.", tr("Select Top Layer"), tr("Layers"));
    registerAction("layer.select_bottom", "Alt+,", tr("Select Bottom Layer"), tr("Layers"));
    registerAction("layer.merge", "Ctrl+E", tr("Merge Layers"), tr("Layers"));
    
    // ===== View =====
    registerAction("view.fullscreen", "F11", tr("Toggle Fullscreen"), tr("View"));
    registerAction("view.debug_overlay", "F12", tr("Toggle Debug Overlay"), tr("View"));
    registerAction("view.perf_hud", "F10", tr("Toggle Performance HUD"), tr("View"));
    registerAction("view.auto_layout", "Ctrl+Shift+2", tr("Toggle Auto Layout"), tr("View"));
    registerAction("view.two_pages", QString(), tr("Two Pages Side by Side"), tr("View"), Scope::PagedOnly);
    registerAction("view.cover_alone", QString(), tr("First Page on Its Own"), tr("View"), Scope::PagedOnly);
    registerAction("view.layout_sideways", QString(), tr("Scroll Sideways"), tr("View"), Scope::PagedOnly);
    registerAction("view.layout_single", QString(), tr("One Page at a Time"), tr("View"), Scope::PagedOnly);
    registerAction("view.right_to_left", QString(), tr("Read from Right to Left"), tr("View"), Scope::PagedOnly);
    registerAction("view.left_sidebar", "Ctrl+Shift+L", tr("Toggle Left Sidebar"), tr("View"));
    registerAction("view.split_right", "Ctrl+\\", tr("Split Tab Right"), tr("View"));
    registerAction("view.merge_panes", "Ctrl+Shift+\\", tr("Merge All to Left"), tr("View"));
    registerAction("view.focus_left_pane", "Ctrl+3", tr("Focus Left Pane"), tr("View"));
    registerAction("view.focus_right_pane", "Ctrl+4", tr("Focus Right Pane"), tr("View"));
    
    // ===== OCR =====
    registerAction("ocr.scan_page",  "F5",       tr("Scan Page"),               tr("OCR"));
    registerAction("ocr.scan_all",   "Shift+F5", tr("Scan All Pages"),          tr("OCR"));
    registerAction("ocr.auto_ocr",   "Ctrl+F5",  tr("Toggle Auto OCR"),         tr("OCR"));
    registerAction("ocr.show_text",  "F6",       tr("Toggle Recognized Text"),  tr("OCR"));
    registerAction("ocr.snap_grid",  "F7",       tr("Toggle OCR Snap to Grid"), tr("OCR"));

    // ===== Highlighter =====
    // Explicit style-selection shortcuts replace the old pdf.auto_highlight
    // toggle: each auto-highlight dropdown option is now a first-class
    // shortcut. Ctrl+H migrates to highlighter.style_cover for muscle memory.
    // Legacy id: this used to select HighlightStyle::None, which was how the
    // tool's select-text-only mode was expressed. It now drives the dedicated
    // toggle. The id is kept so users' persisted overrides in shortcuts.json
    // are not orphaned by the rename.
    registerAction("highlighter.style_none",      "Ctrl+Shift+H", tr("Highlighter: Select Text Only"),    tr("Highlighter"));
    registerAction("highlighter.style_cover",     "Ctrl+H",       tr("Auto-Highlight: Cover Text"),       tr("Highlighter"));
    registerAction("highlighter.style_underline", "Ctrl+U",       tr("Auto-Highlight: Underline"),        tr("Highlighter"));
    registerAction("highlighter.style_dotted",    "Ctrl+Shift+U", tr("Auto-Highlight: Dotted Underline"), tr("Highlighter"));
    registerAction("highlighter.toggle_source",   "Ctrl+Shift+T", tr("Toggle Highlighter Source (PDF/OCR)"), tr("Highlighter"));

    // ===== Application =====
    registerAction("app.settings", "Ctrl+K", tr("Settings"), tr("Application"));
    registerAction("app.keyboard_shortcuts", "Ctrl+Alt+Shift+K", tr("Keyboard Shortcuts"), tr("Application"));
    registerAction("app.find", "Ctrl+F", tr("Find in Document"), tr("Application"));
    registerAction("app.find_next", "F3", tr("Find Next"), tr("Application"));
    registerAction("app.find_prev", "Shift+F3", tr("Find Previous"), tr("Application"));
    
    // ===== Edgeless Navigation (only for edgeless documents) =====
    registerAction("edgeless.home", "Home", tr("Return to Origin"), tr("Edgeless"), Scope::EdgelessOnly);
    registerAction("edgeless.go_back", "Backspace", tr("Go Back"), tr("Edgeless"), Scope::EdgelessOnly);

    // ===== More than a key press =====
    m_shortcuts["tool.pan"].defaultHow = How::Hold;
    m_shortcuts["navigation.prev_page"].defaultMouse = QStringLiteral("Back");
    m_shortcuts["navigation.next_page"].defaultMouse = QStringLiteral("Forward");

    // ===== Platform-specific defaults (MAC.1) =====
    // Per QA Q3.2 / Q4.3.d / Q4.5: macOS users get Apple-conventional bindings
    // for these three actions. Other platforms keep the cross-platform default.
    // The macOS user-visible impact is documented in MACOS_MENUBAR_PLAN.md MAC.1.
    setMacosDefault("app.settings",            "Ctrl+,");      // Cmd+, (Apple Settings convention)
    setMacosDefault("view.fullscreen",         "Ctrl+Meta+F"); // Ctrl+Cmd+F (Qt swaps Ctrl<->Meta on macOS)
    setMacosDefault("layer.toggle_visibility", "Ctrl+;");      // Cmd+; (avoids collision with Cmd+, Settings)
    // Cmd+Tab, Cmd+H and Cmd+Alt+H never get here: other app, hide, hide the others
    setMacosDefault("navigation.next_tab",     "Meta+Tab");
    setMacosDefault("navigation.prev_tab",     "Meta+Shift+Tab");
    setMacosDefault("highlighter.style_cover", "Ctrl+Alt+C");
    setMacosDefault("file.history",            "Ctrl+Alt+Y");

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ShortcutManager] Registered" << m_shortcuts.size() << "default shortcuts";
#endif
}

// ============================================================================
// Action Registration
// ============================================================================

void ShortcutManager::registerAction(const QString& actionId,
                                     const QString& defaultShortcut,
                                     const QString& displayName,
                                     const QString& category,
                                     Scope scope)
{
    if (actionId.isEmpty()) {
        qWarning() << "[ShortcutManager] Cannot register action with empty ID";
        return;
    }
    
    if (m_shortcuts.contains(actionId)) {
        // Update existing entry but preserve user override
        ShortcutEntry& entry = m_shortcuts[actionId];
        const bool wasMissing = entry.category == QLatin1String(kNotThere);
        entry.defaultShortcut = defaultShortcut;
        entry.displayName = displayName;
        entry.category = category;
        entry.scope = scope;
        if (wasMissing) {
            letDefaultsGiveWay();
        }
    } else {
        // New entry
        ShortcutEntry entry;
        entry.defaultShortcut = defaultShortcut;
        entry.userShortcut = QString();  // No override initially
        entry.displayName = displayName;
        entry.category = category;
        entry.scope = scope;
        m_shortcuts.insert(actionId, entry);
    }
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ShortcutManager] Registered:" << actionId 
             << "default:" << defaultShortcut
             << "category:" << category;
#endif
}

bool ShortcutManager::scopesCanConflict(Scope a, Scope b)
{
    if (a == Scope::Typing || b == Scope::Typing) {
        return a == b;
    }
    // Global conflicts with everything
    if (a == Scope::Global || b == Scope::Global) {
        return true;
    }
    // PagedOnly and EdgelessOnly don't conflict with each other
    // (they're mutually exclusive contexts)
    return a == b;
}

bool ShortcutManager::isEnabledForActiveScope(Scope entryScope, Scope activeScope)
{
    if (entryScope == Scope::Typing) {
        return false;
    }
    return entryScope == Scope::Global
        || activeScope == Scope::Global
        || entryScope == activeScope;
}

bool ShortcutManager::hasAction(const QString& actionId) const
{
    return m_shortcuts.contains(actionId);
}

// ============================================================================
// Shortcut Retrieval
// ============================================================================

QString ShortcutManager::shortcutForAction(const QString& actionId) const
{
    auto it = m_shortcuts.constFind(actionId);
    if (it == m_shortcuts.constEnd()) {
        return QString();
    }

    const ShortcutEntry& entry = it.value();

    // Precedence: user override > macOS default (on macOS only) > cross-platform default
    if (!entry.userShortcut.isEmpty()) {
        return entry.userShortcut;
    }
    if (entry.givesWay || entry.userNone) {
        return QString();
    }
#ifdef Q_OS_MACOS
    if (!entry.macosDefault.isEmpty()) {
        return entry.macosDefault;
    }
#endif
    return entry.defaultShortcut;
}

QKeySequence ShortcutManager::keySequenceForAction(const QString& actionId) const
{
    QString shortcut = shortcutForAction(actionId);
    if (shortcut.isEmpty()) {
        return QKeySequence();
    }
    return QKeySequence(shortcut);
}

QString ShortcutManager::defaultShortcutForAction(const QString& actionId) const
{
    auto it = m_shortcuts.constFind(actionId);
    if (it == m_shortcuts.constEnd()) {
        return QString();
    }
    // MAC.1: On macOS, the "default" the user would revert to is the
    // platform-specific default if set. This keeps the settings
    // "Default" column and the "Reset to Default" preview in sync with what
    // shortcutForAction() actually resolves to after clearing the override.
#ifdef Q_OS_MACOS
    if (!it.value().macosDefault.isEmpty()) {
        return it.value().macosDefault;
    }
#endif
    return it.value().defaultShortcut;
}

bool ShortcutManager::isUserOverridden(const QString& actionId) const
{
    auto it = m_shortcuts.constFind(actionId);
    if (it == m_shortcuts.constEnd()) {
        return false;
    }
    return isChanged(it.value());
}

// ============================================================================
// Holding, taking turns, mouse buttons
// ============================================================================

QString ShortcutManager::normalized(const QString& shortcut)
{
    return normalizeShortcut(shortcut);
}

ShortcutManager::How ShortcutManager::how(const QString& actionId) const
{
    const auto it = m_shortcuts.constFind(actionId);
    return it == m_shortcuts.constEnd() ? How::Press : it->userHow.value_or(it->defaultHow);
}

void ShortcutManager::setHow(const QString& actionId, How how)
{
    const auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end() || this->how(actionId) == how) {
        return;
    }
    it->userHow = how == it->defaultHow ? std::nullopt : std::optional(how);
    emit shortcutChanged(actionId, shortcutForAction(actionId));
}

QStringList ShortcutManager::heldActions() const
{
    QStringList held;
    for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
        if (it->userHow.value_or(it->defaultHow) == How::Hold) {
            held.append(it.key());
        }
    }
    return held;
}

QString ShortcutManager::mouseForAction(const QString& actionId) const
{
    const auto it = m_shortcuts.constFind(actionId);
    return it == m_shortcuts.constEnd() ? QString() : it->userMouse.value_or(it->defaultMouse);
}

void ShortcutManager::setMouse(const QString& actionId, const QString& mouse)
{
    const auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end() || mouseForAction(actionId) == mouse) {
        return;
    }
    it->userMouse = mouse == it->defaultMouse ? std::nullopt : std::optional(mouse);
    emit shortcutChanged(actionId, shortcutForAction(actionId));
}

QStringList ShortcutManager::actionsForMouse(const QString& mouse) const
{
    QStringList actions;
    if (!mouse.isEmpty()) {
        for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
            if (it->userMouse.value_or(it->defaultMouse) == mouse) {
                actions.append(it.key());
            }
        }
        actions.sort();
    }
    return actions;
}

QStringList ShortcutManager::findMouseConflicts(const QString& mouse, const QString& excludeActionId) const
{
    QStringList conflicts = actionsForMouse(mouse);
    const Scope scope = m_shortcuts.value(excludeActionId).scope;
    conflicts.erase(std::remove_if(conflicts.begin(), conflicts.end(), [&](const QString& id) {
        return id == excludeActionId || !scopesCanConflict(scope, m_shortcuts.value(id).scope);
    }), conflicts.end());
    return conflicts;
}

QString ShortcutManager::mouseName(Qt::KeyboardModifiers modifiers, Qt::MouseButton button)
{
    QString name;
    switch (button) {
    case Qt::NoButton:
    case Qt::LeftButton:
    case Qt::RightButton:
        return {};
    case Qt::MiddleButton:
        name = QStringLiteral("Middle");
        break;
    case Qt::BackButton:
        name = QStringLiteral("Back");
        break;
    case Qt::ForwardButton:
        name = QStringLiteral("Forward");
        break;
    default:  // as mice count them, from 6
        name = QStringLiteral("Button%1").arg(qCountTrailingZeroBits(quint32(button)) + 1);
        break;
    }
    const std::pair<Qt::KeyboardModifier, const char*> keys[] = {
        {Qt::ShiftModifier, "Shift+"}, {Qt::AltModifier, "Alt+"}, {Qt::ControlModifier, "Ctrl+"}, {Qt::MetaModifier, "Meta+"}};
    for (const auto& [key, text] : keys) {
        if (modifiers & key) {
            name.prepend(QLatin1String(text));
        }
    }
    return name;
}

bool ShortcutManager::isChanged(const ShortcutEntry& entry)
{
    return !entry.userShortcut.isEmpty() || entry.userNone || entry.userHow || entry.userMouse;
}

bool ShortcutManager::clear(ShortcutEntry& entry)
{
    const bool changed = isChanged(entry);
    entry.userShortcut.clear();
    entry.userNone = false;
    entry.userHow.reset();
    entry.userMouse.reset();
    return changed;
}

void ShortcutManager::applyKey(const QString& actionId)
{
    const auto it = m_shortcuts.constFind(actionId);
    if (it != m_shortcuts.constEnd() && it->action) {
        it->action->setShortcut(how(actionId) == How::Hold ? QKeySequence() : keySequenceForAction(actionId));
    }
}

// ============================================================================
// User Customization
// ============================================================================

void ShortcutManager::setUserShortcut(const QString& actionId, const QString& shortcut)
{
    auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end()) {
        qWarning() << "[ShortcutManager] Cannot set shortcut for unregistered action:" 
                   << actionId;
        return;
    }
    
    // Normalize the shortcut to handle shifted symbols (e.g., "Ctrl+Shift+@" → "Ctrl+Shift+2")
    QString normalizedShortcut = normalizeShortcut(shortcut);

    ShortcutEntry& entry = it.value();
    QString oldShortcut = shortcutForAction(actionId);
    entry.userNone = false;

    // If the new shortcut matches the platform-effective default, clear the
    // override instead. This avoids storing redundant overrides and keeps
    // the settings "overridden" badge accurate on macOS where the
    // effective default may be macosDefault rather than defaultShortcut.
    if (normalizedShortcut == defaultShortcutForAction(actionId)) {
        entry.userShortcut.clear();
    } else {
        entry.userShortcut = normalizedShortcut;
    }
    
    const QStringList others = letDefaultsGiveWay();
    QString newShortcut = shortcutForAction(actionId);
    if (oldShortcut != newShortcut) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[ShortcutManager] Shortcut changed:" << actionId
                 << oldShortcut << "->" << newShortcut;
#endif
        emit shortcutChanged(actionId, newShortcut);
    }
    for (const QString& other : others) {
        if (other != actionId) {
            emit shortcutChanged(other, shortcutForAction(other));
        }
    }
}

void ShortcutManager::clearUserShortcut(const QString& actionId)
{
    auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end()) {
        return;
    }

    ShortcutEntry& entry = it.value();

    // Use shortcutForAction so the signal carries the actual new effective
    // binding (which on macOS may be macosDefault, not defaultShortcut).
    if (clear(entry)) {
        const QStringList others = letDefaultsGiveWay();
        emit shortcutChanged(actionId, shortcutForAction(actionId));
        for (const QString& other : others) {
            if (other != actionId) {
                emit shortcutChanged(other, shortcutForAction(other));
            }
        }
    }
}

void ShortcutManager::setNoShortcut(const QString& actionId)
{
    const auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end() || shortcutForAction(actionId).isEmpty()) {
        return;
    }
    it->userShortcut.clear();
    it->userNone = !defaultShortcutForAction(actionId).isEmpty();
    const QStringList others = letDefaultsGiveWay();
    emit shortcutChanged(actionId, shortcutForAction(actionId));
    for (const QString& other : others) {
        if (other != actionId) {
            emit shortcutChanged(other, shortcutForAction(other));
        }
    }
}

QStringList ShortcutManager::letDefaultsGiveWay()
{
    QMultiHash<QString, QString> chosen;
    for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
        if (!it->userShortcut.isEmpty() && it->category != QLatin1String(kNotThere)) {
            chosen.insert(it->userShortcut, it.key());
        }
    }
    QStringList changed;
    for (auto it = m_shortcuts.begin(); it != m_shortcuts.end(); ++it) {
        const QString own = normalizeShortcut(defaultShortcutForAction(it.key()));
        const QStringList others = own.isEmpty() ? QStringList() : QStringList(chosen.values(own));
        const bool givesWay = std::any_of(others.cbegin(), others.cend(), [&](const QString& other) {
            return other != it.key() && scopesCanConflict(m_shortcuts.value(other).scope, it->scope);
        });
        if (givesWay != it->givesWay) {
            it->givesWay = givesWay;
            changed.append(it.key());
        }
    }
    return changed;
}

void ShortcutManager::resetAllToDefaults()
{
    QStringList changedActions;

    // Collect all actions that have overrides
    for (auto it = m_shortcuts.begin(); it != m_shortcuts.end(); ++it) {
        if (isChanged(it.value())) {
            changedActions.append(it.key());
        }
    }

    // Clear overrides first, then emit. We must clear all overrides before
    // emitting so that any listener that re-queries shortcutForAction (e.g.
    // for conflict detection) sees the post-reset state for every action.
    for (const QString& actionId : changedActions) {
        clear(m_shortcuts[actionId]);
    }
    const QStringList others = letDefaultsGiveWay();
    for (const QString& actionId : others) {
        if (!changedActions.contains(actionId)) {
            changedActions.append(actionId);
        }
    }
    for (const QString& actionId : changedActions) {
        // Emit the resolved shortcut so listeners get the correct platform
        // default (macosDefault on macOS, defaultShortcut elsewhere).
        emit shortcutChanged(actionId, shortcutForAction(actionId));
    }

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ShortcutManager] Reset" << changedActions.size() << "shortcuts to defaults";
#endif
}

// ============================================================================
// Persistence
// ============================================================================

void ShortcutManager::loadUserShortcuts()
{
    QFile file(m_configPath);
    
    if (!file.exists()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "[ShortcutManager] No shortcuts.json found, using defaults";
#endif
        return;
    }
    
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "[ShortcutManager] Failed to open shortcuts.json:" 
                   << file.errorString();
        return;
    }
    
    QByteArray data = file.readAll();
    file.close();
    
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    
    if (parseError.error != QJsonParseError::NoError) {
        qWarning() << "[ShortcutManager] JSON parse error:" << parseError.errorString();
        return;
    }
    
    if (!doc.isObject()) {
        qWarning() << "[ShortcutManager] Invalid shortcuts.json format (not an object)";
        return;
    }
    
    QJsonObject root = doc.object();
    
    // Check version (for future compatibility)
    int version = root.value("version").toInt(1);
    if (version > 1) {
        qWarning() << "[ShortcutManager] Unsupported shortcuts.json version:" << version;
        // Continue anyway, try to load what we can
    }
    
    // Load overrides
    QJsonObject overrides = root.value("overrides").toObject();

    // Action IDs that have been removed in newer versions.  We silently drop
    // overrides pointing at them so they don't appear as "Unknown" category
    // ghosts in the Control Panel shortcut tab.  Next saveUserShortcuts()
    // prunes them from shortcuts.json on disk.
    static const QSet<QString> kRemovedActionIds = {
        QStringLiteral("pdf.auto_highlight"),  // replaced by highlighter.style_* actions
    };

    int loadedCount = 0;
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        QString actionId = it.key();

        if (kRemovedActionIds.contains(actionId)) {
            continue;
        }

        // Normalize the shortcut to handle old format (e.g., "Ctrl+Shift+@" → "Ctrl+Shift+2")
        QString shortcut = normalizeShortcut(it.value().toString());

        // Only apply if action exists (it may have been registered by now,
        // or will be registered later - we store the override anyway)
        if (m_shortcuts.contains(actionId)) {
            m_shortcuts[actionId].userShortcut = shortcut;
            loadedCount++;
        } else {
            // Store for later - action might be registered after load
            // Create a placeholder entry
            ShortcutEntry entry;
            entry.defaultShortcut = QString();
            entry.userShortcut = shortcut;
            entry.displayName = actionId;  // Placeholder
            entry.category = QLatin1String(kNotThere);
            m_shortcuts.insert(actionId, entry);
        }
    }
    
    // Written by 2.0 and later. 1.x reads the keys above and does as it always did.
    const QJsonObject hows = root.value("how").toObject();
    for (auto it = hows.begin(); it != hows.end(); ++it) {
        const auto entry = m_shortcuts.find(it.key());
        const int how = howNames().indexOf(it.value().toString());
        if (entry != m_shortcuts.end() && how >= 0) {
            entry->userHow = How(how);
        }
    }
    const QJsonObject mouse = root.value("mouse").toObject();
    for (auto it = mouse.begin(); it != mouse.end(); ++it) {
        const auto entry = m_shortcuts.find(it.key());
        if (entry != m_shortcuts.end()) {
            entry->userMouse = it.value().toString();
        }
    }
    for (const QJsonValue& id : root.value("none").toArray()) {
        if (const auto entry = m_shortcuts.find(id.toString()); entry != m_shortcuts.end()) {
            entry->userNone = entry->userShortcut.isEmpty();
        }
    }
    letDefaultsGiveWay();

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ShortcutManager] Loaded" << loadedCount << "shortcut overrides";
#endif
}

void ShortcutManager::saveUserShortcuts()
{
    QJsonObject overrides;
    QJsonObject hows;
    QJsonObject mouse;
    QJsonArray none;
    
    // Collect all overrides
    for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
        const ShortcutEntry& entry = it.value();
        if (!entry.userShortcut.isEmpty()) {
            overrides.insert(it.key(), entry.userShortcut);
        }
        if (entry.userHow) {
            hows.insert(it.key(), howNames().at(int(*entry.userHow)));
        }
        if (entry.userMouse) {
            mouse.insert(it.key(), *entry.userMouse);
        }
        if (entry.userNone) {
            none.append(it.key());
        }
    }
    
    // Build JSON document
    QJsonObject root;
    root.insert("version", 1);
    root.insert("overrides", overrides);
    if (!hows.isEmpty()) {
        root.insert("how", hows);
    }
    if (!mouse.isEmpty()) {
        root.insert("mouse", mouse);
    }
    if (!none.isEmpty()) {
        root.insert("none", none);
    }
    
    QJsonDocument doc(root);
    
    // Write to file
    QFile file(m_configPath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "[ShortcutManager] Failed to save shortcuts.json:" 
                   << file.errorString();
        return;
    }
    
    file.write(doc.toJson(QJsonDocument::Indented));
    file.close();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[ShortcutManager] Saved" << overrides.size() << "shortcut overrides";
#endif
}

QString ShortcutManager::configFilePath() const
{
    return m_configPath;
}

// ============================================================================
// Conflict Detection
// ============================================================================

QStringList ShortcutManager::findConflicts(const QString& shortcut,
                                           const QString& excludeActionId) const
{
    QStringList conflicts;
    
    if (shortcut.isEmpty()) {
        return conflicts;
    }
    
    // Normalize the shortcut for comparison
    QKeySequence targetSeq(shortcut);
    if (targetSeq.isEmpty()) {
        return conflicts;
    }
    
    // Get the scope of the action we're checking (if provided)
    Scope excludeScope = Scope::Global;
    if (!excludeActionId.isEmpty()) {
        auto excludeIt = m_shortcuts.constFind(excludeActionId);
        if (excludeIt != m_shortcuts.constEnd()) {
            excludeScope = excludeIt.value().scope;
        }
    }
    
    for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
        if (it.key() == excludeActionId) {
            continue;
        }
        
        QString currentShortcut = shortcutForAction(it.key());
        if (currentShortcut.isEmpty()) {
            continue;
        }
        
        QKeySequence currentSeq(currentShortcut);
        if (currentSeq == targetSeq) {
            // Check if scopes can conflict
            // PagedOnly and EdgelessOnly don't conflict with each other
            if (scopesCanConflict(excludeScope, it.value().scope)) {
                conflicts.append(it.key());
            }
        }
    }
    
    return conflicts;
}

// ============================================================================
// UI Helpers
// ============================================================================

QStringList ShortcutManager::allActionIds() const
{
    return m_shortcuts.keys();
}

QStringList ShortcutManager::allCategories() const
{
    QSet<QString> categories;
    
    for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
        if (!it.value().category.isEmpty()) {
            categories.insert(it.value().category);
        }
    }
    
    QStringList result = categories.values();
    result.sort();
    return result;
}

QStringList ShortcutManager::actionsInCategory(const QString& category) const
{
    QStringList actions;
    
    for (auto it = m_shortcuts.constBegin(); it != m_shortcuts.constEnd(); ++it) {
        if (it.value().category == category) {
            actions.append(it.key());
        }
    }
    
    actions.sort();
    return actions;
}

QString ShortcutManager::displayNameForAction(const QString& actionId) const
{
    auto it = m_shortcuts.constFind(actionId);
    if (it == m_shortcuts.constEnd()) {
        return QString();
    }
    return it.value().displayName;
}

QString ShortcutManager::categoryForAction(const QString& actionId) const
{
    auto it = m_shortcuts.constFind(actionId);
    if (it == m_shortcuts.constEnd()) {
        return QString();
    }
    return it.value().category;
}

// ============================================================================
// QAction Registry (MAC.1)
// ============================================================================

QAction* ShortcutManager::action(const QString& actionId)
{
    auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end()) {
        qWarning() << "[ShortcutManager] action(): unknown action id:" << actionId;
        return nullptr;
    }

    ShortcutEntry& entry = it.value();
    if (!entry.action) {
        entry.action = new QAction(entry.displayName, this);
        applyKey(actionId);
        entry.action->setShortcutContext(entry.context);
        entry.action->setObjectName(actionId);  // for debugging / accessibility
        // Apply current scope state in case the scope was set before this
        // action was first queried.
        entry.action->setEnabled(isEnabledForActiveScope(entry.scope, m_activeScope));
    }
    return entry.action;
}

void ShortcutManager::setMacosDefault(const QString& actionId, const QString& shortcut)
{
    auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end()) {
        qWarning() << "[ShortcutManager] setMacosDefault: unknown action:" << actionId;
        return;
    }
    it.value().macosDefault = shortcut;
    // If a QAction already exists, refresh its shortcut: on macOS the new
    // macosDefault may now be the effective binding.
    applyKey(actionId);
}

void ShortcutManager::setActionContext(const QString& actionId, Qt::ShortcutContext ctx)
{
    auto it = m_shortcuts.find(actionId);
    if (it == m_shortcuts.end()) {
        qWarning() << "[ShortcutManager] setActionContext: unknown action:" << actionId;
        return;
    }
    it.value().context = ctx;
    if (it.value().action) {
        it.value().action->setShortcutContext(ctx);
    }
}

void ShortcutManager::setActiveDocumentScope(Scope scope)
{
    if (m_activeScope == scope) {
        return;
    }
    m_activeScope = scope;

    // Re-evaluate enabled state for every instantiated QAction. Un-instantiated
    // actions will pick up the current scope when first created via action().
    for (auto it = m_shortcuts.begin(); it != m_shortcuts.end(); ++it) {
        if (!it.value().action) {
            continue;
        }
        it.value().action->setEnabled(isEnabledForActiveScope(it.value().scope, scope));
    }

#ifdef SPEEDYNOTE_DEBUG
    const char* scopeName = (scope == Scope::Global) ? "Global"
                          : (scope == Scope::PagedOnly) ? "PagedOnly"
                          : "EdgelessOnly";
    qDebug() << "[ShortcutManager] Active document scope:" << scopeName;
#endif
}

