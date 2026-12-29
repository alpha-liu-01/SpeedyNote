#pragma once

// ============================================================================
// PdfsModel - `Pdfs` in QML: the PDFs that the notebook was written on (beta1 3.7)
// ============================================================================
// Where each of them is and whether it is the right one, and what to do if not: show the
// file, look through a folder, try again. There are few, so the list is made anew.
// ============================================================================

#include <QObject>
#include <QString>
#include <QVariantList>

class AppState;
class AppWindow;
class Document;
class Talk;

class PdfsModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool any READ hasAny NOTIFY changed)
    /// How many of them have pages that can't be shown
    Q_PROPERTY(int missing READ missing NOTIFY changed)
    /// `id`, `name`, `state` (words), `ok`, `pages` (words), `place`, `there` (the file can be shown)
    Q_PROPERTY(QVariantList list READ list NOTIFY changed)

public:
    PdfsModel(AppWindow* window, AppState* app, Talk* talk, QObject* parent);

    bool hasAny() const { return !m_list.isEmpty(); }
    int missing() const { return m_missing; }
    QVariantList list() const { return m_list; }
    /// For the user, if there is a missing one
    QString notice() const { return m_notice; }

    /// Another notebook, or its PDFs have changed
    void look();

    Q_INVOKABLE void locate(const QString& id);
    Q_INVOKABLE void retry(const QString& id);
    Q_INVOKABLE void showFile(const QString& id);
    /// For all that are missing: only files that are exactly the same
    Q_INVOKABLE void locateInFolder();

signals:
    void changed();

private:
    friend class NotebookPageTests;
    void use(const QString& session, const QString& id, const QString& path);
    void link(Document* notebook, const QString& id, const QString& path, bool another);
    /// Null if it isn't the one in use any more
    Document* notebook(const QString& session) const;

    AppWindow* m_window;
    AppState* m_app;
    Talk* m_talk;
    QVariantList m_list;
    int m_missing = 0;
    QString m_notice;
};
