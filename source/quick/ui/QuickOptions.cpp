// ============================================================================
// QuickOptions - Implementation
// ============================================================================

#include "QuickOptions.h"

#include "NotebookOptions.h"
#include "ScrollModel.h"

#include "../../app/Actions.h"
#include "../../app/AppState.h"
#include "../../app/Languages.h"
#include "../../app/Settings.h"
#include "../../core/DocumentViewport.h"
#include "../../core/Page.h"
#include "../../core/StorageCare.h"
#include "../../theme/ThemeManager.h"
#include "../../viewport/CanvasChoice.h"

#include <QColor>
#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QKeySequence>
#include <QLocale>
#include <QUrl>
#include <QtConcurrent>

#include <algorithm>

namespace {

const QString kPaperSize = QStringLiteral("paper/size");
const QString kPaperSpacing = QStringLiteral("paper/spacing");
const QString kPaperColor = QStringLiteral("paper/color");
const QString kPaperLines = QStringLiteral("paper/lines");
const QString kLanguage = QStringLiteral("app/language");
const QString kScrollBars = QStringLiteral("app/scrollBars");
const QString kHandwriting = QStringLiteral("app/handwriting");  // never empty

/// Which of the names above an entry of Settings belongs to
QString partOf(const QString& key)
{
    static const QHash<QString, QString> parts = {
        {Option::pageWidth.key, kPaperSize},           {Option::pageHeight.key, kPaperSize},
        {Option::paperGridSpacing.key, kPaperSpacing}, {Option::paperLineSpacing.key, kPaperSpacing},
        {Option::paperColor.key, kPaperColor},         {Option::paperGridColor.key, kPaperLines},
        {Option::useSystemLanguage.key, kLanguage},    {Option::language.key, kLanguage},
        {Option::ocrLanguage.key, kHandwriting},
        {Option::scrollBarPinned.key, kScrollBars},
    };
    return parts.value(key);
}

/// Of the notebook in use? Then @p inside is its own name for it.
bool isOfNotebook(const QString& key, QString& inside)
{
    const bool is = key.startsWith(QLatin1String(NotebookOptions::kPrefix));
    if (is) {
        inside = key.mid(qstrlen(NotebookOptions::kPrefix));
    }
    return is;
}

/// Without a colour the paper is light or dark like the app.
void setColor(const Declared<QString>& option, const QVariant& value)
{
    if (const QColor color = value.value<QColor>(); color.isValid()) {
        Settings::set(option, color.name());
    } else {
        Settings::remove(option);
    }
}

} // namespace

QuickOptions::QuickOptions(AppState* app, QObject* parent)
    : QObject(parent)
    , m_app(app)
{
    connect(&Settings::instance(), &Settings::changed, this, [this](const QString& key) {
        emit changed(key);
        if (const QString part = partOf(key); !part.isEmpty()) {
            emit changed(part);
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] {
        emit changed(kPaperColor);
        emit changed(kPaperLines);
    });
    connect(ShortcutManager::instance(), &ShortcutManager::shortcutChanged, this, &QuickOptions::shortcutsChanged);
    connect(app, &AppState::viewChanged, this, &QuickOptions::drawingChanged);
}

// ============================================================================
// Settings
// ============================================================================

void QuickOptions::setNotebook(NotebookOptions* notebook)
{
    m_notebook = notebook;
    connect(notebook, &NotebookOptions::changed, this, &QuickOptions::changed);
}

QVariant QuickOptions::value(const QString& key) const
{
    if (QString inside; isOfNotebook(key, inside)) {
        return m_notebook->value(inside);
    }
    const Settings::Paper paper = Settings::paper(ThemeManager::instance().isDark());
    if (key == kPaperSize) {
        return QStringLiteral("%1x%2").arg(qRound(paper.size.width())).arg(qRound(paper.size.height()));
    }
    if (key == kPaperSpacing) {
        return paper.type == int(Page::BackgroundType::Lines) ? paper.lineSpacing : paper.gridSpacing;
    }
    if (key == kPaperColor) {
        return paper.color;
    }
    if (key == kPaperLines) {
        return paper.gridColor;
    }
    if (key == kLanguage) {
        return Settings::get(Option::useSystemLanguage) ? QStringLiteral("system") : Settings::get(Option::language);
    }
    if (key == kScrollBars) {
        return ScrollModel::stays();
    }
    if (key == kHandwriting) {
        const QString language = Settings::get(Option::ocrLanguage);
        return language.isEmpty() ? QStringLiteral("auto") : language;
    }
    return Settings::value(key);
}

void QuickOptions::set(const QString& key, const QVariant& value)
{
    if (QString inside; isOfNotebook(key, inside)) {
        m_notebook->set(inside, value);
        return;
    }
    const Settings::Together together;
    if (key == kPaperSize) {
        const QStringList sides = value.toString().split(QLatin1Char('x'));
        const double width = sides.value(0).toDouble(), height = sides.value(1).toDouble();
        if (width > 0 && height > 0) {
            Settings::set(Option::pageWidth, width);
            Settings::set(Option::pageHeight, height);
        }
    } else if (key == kPaperSpacing) {
        Settings::set(Option::paperGridSpacing, value.toInt());
        Settings::set(Option::paperLineSpacing, value.toInt());
    } else if (key == kPaperColor) {
        setColor(Option::paperColor, value);
    } else if (key == kPaperLines) {
        setColor(Option::paperGridColor, value);
    } else if (key == kLanguage) {
        const bool system = value.toString() == QLatin1String("system");
        Settings::set(Option::useSystemLanguage, system);
        if (!system) {
            Settings::set(Option::language, value.toString());
        }
    } else if (key == kScrollBars) {
        Settings::set(Option::scrollBarPinned, value.toBool());
    } else if (key == kHandwriting) {
        Settings::set(Option::ocrLanguage, value.toString());
    } else if (!Settings::setValue(key, value)) {
        qWarning() << "No setting" << key;
    }
}

QVariantList QuickOptions::languages() const
{
    QVariantList list{QVariantList{QStringLiteral("system"), tr("Same as the system")}};
    const QString chosen = Settings::has(Option::language) ? Settings::get(Option::language) : QString();
    for (const Languages::LanguageEntry& entry : Languages::discoverAvailableLanguages(chosen)) {
        list += QVariant(QVariantList{entry.code, entry.displayName});
    }
    return list;
}

QVariantList QuickOptions::handwritingLanguages(bool ofNotebook) const { return m_notebook->languages(ofNotebook); }
QString QuickOptions::handwritingHint() const { return m_notebook->languageHint(); }
QVariantList QuickOptions::paperSizes() const { return m_notebook->sizes(); }

// ============================================================================
// Shortcuts
// ============================================================================

QVariantList QuickOptions::shortcutGroups() const
{
    const ShortcutManager* shortcuts = ShortcutManager::instance();
    // The names of the groups are translated, the beginnings of the ids aren't
    static const QStringList kOrder{QStringLiteral("tool"), QStringLiteral("navigation"), QStringLiteral("edit"),
                                    QStringLiteral("document"), QStringLiteral("zoom"), QStringLiteral("view"),
                                    QStringLiteral("highlighter"), QStringLiteral("file"), QStringLiteral("app")};
    const auto rank = [shortcuts](const QString& category) {
        qsizetype first = kOrder.size();
        for (const QString& id : shortcuts->actionsInCategory(category)) {
            if (const qsizetype at = kOrder.indexOf(id.section(QLatin1Char('.'), 0, 0)); at >= 0) {
                first = qMin(first, at);
            }
        }
        return first;
    };
    QStringList categories = shortcuts->allCategories();
    std::stable_sort(categories.begin(), categories.end(),
                     [&rank](const QString& a, const QString& b) { return rank(a) < rank(b); });
    QVariantList groups;
    for (const QString& category : std::as_const(categories)) {
        QStringList ids;
        for (const QString& id : shortcuts->actionsInCategory(category)) {
            if (Actions::instance().exists(id)) {
                ids += id;
            }
        }
        if (!ids.isEmpty()) {
            groups += QVariantMap{{QStringLiteral("name"), category}, {QStringLiteral("rows"), ids}};
        }
    }
    return groups;
}

QVariantMap QuickOptions::shortcut(const QString& id) const
{
    using How = ShortcutManager::How;
    const ShortcutManager* shortcuts = ShortcutManager::instance();
    const QString key = shortcuts->shortcutForAction(id), mouse = shortcuts->mouseForAction(id);
    QStringList keys{readable(key), readableMouse(mouse)};
    keys.removeAll(QString());
    return {{QStringLiteral("name"), shortcuts->displayNameForAction(id)},
            {QStringLiteral("key"), key},
            {QStringLiteral("mouse"), mouse},
            {QStringLiteral("keys"), keys},
            {QStringLiteral("how"), int(shortcuts->how(id))},
            {QStringLiteral("changed"), shortcuts->isUserOverridden(id)},
            {QStringLiteral("canHold"), Actions::instance().allows(id, How::Hold)},
            {QStringLiteral("canSwitch"), Actions::instance().allows(id, How::Switch)}};
}

QString QuickOptions::keyName(int key, int modifiers) const
{
    if (key == 0 || key == Qt::Key_unknown || key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt
        || key == Qt::Key_AltGr || key == Qt::Key_Meta || key == Qt::Key_CapsLock || key == Qt::Key_NumLock) {
        return {};
    }
    if (key == Qt::Key_Backtab) {
        key = Qt::Key_Tab;  // what Qt makes of Shift+Tab
    }
    const auto mods = Qt::KeyboardModifiers(modifiers) & ~Qt::KeypadModifier & ~Qt::GroupSwitchModifier;
    return ShortcutManager::normalized(QKeySequence(QKeyCombination(mods, Qt::Key(key))).toString(QKeySequence::PortableText));
}

QString QuickOptions::mouseName(int button, int modifiers) const
{
    return ShortcutManager::mouseName(Qt::KeyboardModifiers(modifiers), Qt::MouseButton(button));
}

QString QuickOptions::readable(const QString& key) const
{
    return QKeySequence(key, QKeySequence::PortableText).toString(QKeySequence::NativeText);
}

QString QuickOptions::readableMouse(const QString& mouse)
{
    const int split = int(mouse.lastIndexOf(QLatin1Char('+'))) + 1;
    const QString button = mouse.mid(split);
    if (button.isEmpty()) {
        return {};
    }
    const QString text = button == QLatin1String("Middle")    ? tr("Middle mouse button")
                         : button == QLatin1String("Back")    ? tr("Back mouse button")
                         : button == QLatin1String("Forward") ? tr("Forward mouse button")
                                                              : tr("Mouse button %1").arg(button.mid(int(qstrlen("Button"))));
    return mouse.left(split) + text;
}

QStringList QuickOptions::usedBy(const QString& id, const QString& key, const QString& mouse) const
{
    const ShortcutManager* shortcuts = ShortcutManager::instance();
    QStringList names;
    for (const QString& other : shortcuts->findConflicts(key, id) + shortcuts->findMouseConflicts(mouse, id)) {
        if (Actions::instance().exists(other)) {
            names += shortcuts->displayNameForAction(other);
        }
    }
    names.removeDuplicates();
    return names;
}

void QuickOptions::setShortcut(const QString& id, const QString& key, const QString& mouse, int how)
{
    ShortcutManager* shortcuts = ShortcutManager::instance();
    // A key that another action came with is given up by that by itself. One that the
    // user gave it has to be taken back.
    for (const QString& other : shortcuts->findConflicts(key, id)) {
        if (shortcuts->shortcutForAction(other) != shortcuts->defaultShortcutForAction(other)) {
            const QString itsMouse = shortcuts->mouseForAction(other);
            const ShortcutManager::How itsHow = shortcuts->how(other);
            shortcuts->clearUserShortcut(other);
            shortcuts->setMouse(other, itsMouse);
            shortcuts->setHow(other, itsHow);
        }
    }
    for (const QString& other : shortcuts->findMouseConflicts(mouse, id)) {
        shortcuts->setMouse(other, QString());
    }
    if (key.isEmpty()) {
        shortcuts->setNoShortcut(id);
    } else if (key != shortcuts->shortcutForAction(id)) {
        shortcuts->setUserShortcut(id, key);
    }
    shortcuts->setMouse(id, mouse);
    shortcuts->setHow(id, ShortcutManager::How(qBound(0, how, int(ShortcutManager::How::Switch))));
    shortcuts->saveUserShortcuts();
    emit shortcutsChanged();
}

void QuickOptions::resetShortcut(const QString& id)
{
    ShortcutManager::instance()->clearUserShortcut(id);
    ShortcutManager::instance()->saveUserShortcuts();
    emit shortcutsChanged();
}

void QuickOptions::resetShortcuts()
{
    ShortcutManager::instance()->resetAllToDefaults();
    ShortcutManager::instance()->saveUserShortcuts();
    emit shortcutsChanged();
}

// ============================================================================
// Storage
// ============================================================================

void QuickOptions::measure() { measure(false); }
void QuickOptions::clearHistory() { measure(true); }

void QuickOptions::measure(bool clearFirst)
{
    if (m_measuring && !clearFirst) {
        return;
    }
    m_measuring = true;
    auto* sizes = new QFutureWatcher<StorageCare::Sizes>(this);
    connect(sizes, &QFutureWatcherBase::finished, this, [this, sizes] {
        const StorageCare::Sizes now = sizes->result();
        sizes->deleteLater();
        m_measuring = false;
        m_storage = {{QStringLiteral("known"), true},
                     {QStringLiteral("history"), double(now.history)},
                     {QStringLiteral("copies"), double(now.oldCopies)},
                     {QStringLiteral("other"), double(now.other)}};
        emit storageChanged();
    });
    // There may be thousands of files
    sizes->setFuture(QtConcurrent::run([clearFirst] {
        if (clearFirst) {
            StorageCare::clearHistory();
        }
        return StorageCare::sizes();
    }));
}

QString QuickOptions::size(double bytes) { return QLocale().formattedDataSize(qint64(bytes), 1); }

// ============================================================================
// About
// ============================================================================

QString QuickOptions::version() { return QStringLiteral(APP_VERSION); }

QString QuickOptions::drawing() const { return m_app->view() ? m_app->view()->canvasRendererName() : QString(); }

bool QuickOptions::showsFolders()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#else
    return true;
#endif
}

void QuickOptions::showSettingsFolder()
{
    const QString folder = QFileInfo(ShortcutManager::instance()->configFilePath()).absolutePath();
    QDir().mkpath(folder);
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

bool QuickOptions::gpuGivenUp() { return CanvasChoice::gpuCrashed(); }

void QuickOptions::tryGpuAgain()
{
    CanvasChoice::tryGpuAgain();
    emit drawingChanged();
}

void QuickOptions::showWeb()
{
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/alpha-liu-01/SpeedyNote/issues")));
}
