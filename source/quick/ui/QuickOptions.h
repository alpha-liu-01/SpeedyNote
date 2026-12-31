#pragma once

// ============================================================================
// QuickOptions - `Options` in QML: what the settings page shows and changes (beta1 1.4)
// ============================================================================
// Which settings there are and what they are called is in SettingsPages.qml. Here they
// get their values: most are entries of Settings, by their name. Some are several entries
// at once, such as the size of the paper, and have a name of their own here:
//
//   paper/size     "794x1123"
//   paper/spacing  between lines and in the grid
//   paper/color, paper/lines
//   app/language   "system" or a code
//
// And what is no setting at all: shortcuts, how much room things take, the version.
// ============================================================================

#include "../../core/ShortcutManager.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class AppState;
class NotebookOptions;

class QuickOptions final : public QObject
{
    Q_OBJECT
    /// In bytes: history, copies, other, and `known` once they are counted
    Q_PROPERTY(QVariantMap storage READ storage NOTIFY storageChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    /// What draws the canvas now, and what else is worth to be written into a report
    Q_PROPERTY(QString drawing READ drawing NOTIFY drawingChanged)
    /// The app may show its folders in a file manager.
    Q_PROPERTY(bool showsFolders READ showsFolders CONSTANT)
    /// The canvas crashed on the GPU, and doesn't use it any more.
    Q_PROPERTY(bool gpuGivenUp READ gpuGivenUp NOTIFY drawingChanged)

public:
    explicit QuickOptions(AppState* app, QObject* parent = nullptr);

    /// Has the keys that begin with "book/".
    void setNotebook(NotebookOptions* notebook);

    Q_INVOKABLE QVariant value(const QString& key) const;
    Q_INVOKABLE void set(const QString& key, const QVariant& value);

    /// [code, name] each, the system's first
    Q_INVOKABLE QVariantList languages() const;
    /// The same for handwriting. @p ofNotebook: also "as in the app"
    Q_INVOKABLE QVariantList handwritingLanguages(bool ofNotebook) const;
    /// What there is to say about them, or nothing
    Q_INVOKABLE QString handwritingHint() const;
    /// [size, name] each, of the pages of the notebook in use
    Q_INVOKABLE QVariantList paperSizes() const;

    // ===== Shortcuts =====

    /// Groups, those that are used most first: { name, rows: [ids] }
    Q_INVOKABLE QVariantList shortcutGroups() const;
    /// name, keys (as the user reads them), key, mouse, mouseText, how, changed, canHold, canSwitch
    Q_INVOKABLE QVariantMap shortcut(const QString& id) const;
    /// What a key press is called. Empty for Shift and the like on their own.
    Q_INVOKABLE QString keyName(int key, int modifiers) const;
    Q_INVOKABLE QString mouseName(int button, int modifiers) const;
    Q_INVOKABLE QString readable(const QString& key) const;
    Q_INVOKABLE static QString readableMouse(const QString& mouse);
    /// The names of other actions with this key or mouse button
    Q_INVOKABLE QStringList usedBy(const QString& id, const QString& key, const QString& mouse) const;
    /// Takes key and mouse button away from whoever has them.
    Q_INVOKABLE void setShortcut(const QString& id, const QString& key, const QString& mouse, int how);
    Q_INVOKABLE void resetShortcut(const QString& id);
    Q_INVOKABLE void resetShortcuts();

    // ===== Storage, about =====

    QVariantMap storage() const { return m_storage; }
    /// Counts in the background.
    Q_INVOKABLE void measure();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE static QString size(double bytes);

    static QString version();
    QString drawing() const;
    static bool showsFolders();
    Q_INVOKABLE static void showSettingsFolder();
    static bool gpuGivenUp();
    Q_INVOKABLE void tryGpuAgain();
    Q_INVOKABLE static void showWeb();

signals:
    /// @p key: as in value()
    void changed(const QString& key);
    void shortcutsChanged();
    void storageChanged();
    void drawingChanged();

private:
    void measure(bool clearFirst);

    AppState* m_app;
    NotebookOptions* m_notebook = nullptr;
    QVariantMap m_storage;
    bool m_measuring = false;
};
