#pragma once

// ============================================================================
// LibraryModel - `Library` in QML: the notebooks of one place in the launcher
// ============================================================================

#include "../../core/NotebookLibrary.h"

#include <QAbstractListModel>
#include <QHash>
#include <QStringList>

class LibraryModel final : public QAbstractListModel
{
    Q_OBJECT
    /// "recent", "all", "star", or "folder:" and its name
    Q_PROPERTY(QString place READ place WRITE setPlace NOTIFY placeChanged)
    /// What is searched for. Looks everywhere, whatever the place.
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY placeChanged)
    Q_PROPERTY(QStringList folders READ folders NOTIFY foldersChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    /// Nothing is looked up while nobody sees it.
    Q_PROPERTY(bool shown READ isShown WRITE setShown NOTIFY shownChanged)

public:
    enum Roles { PathRole = Qt::UserRole + 1, NameRole, DateRole, KindRole, StarRole, CoverRole };

    explicit LibraryModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : count(); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_books.size()); }
    QString place() const { return m_place; }
    void setPlace(const QString& place);
    QString text() const { return m_text; }
    void setText(const QString& text);
    QStringList folders() const;
    bool isShown() const { return m_shown; }
    void setShown(bool shown);

    Q_INVOKABLE void setStar(const QString& path, bool on);

signals:
    void placeChanged();
    void foldersChanged();
    void countChanged();
    void shownChanged();

private:
    void read();

    QList<NotebookInfo> m_books;
    QString m_place = QStringLiteral("recent");
    QString m_text;
    bool m_shown = false;
    bool m_old = true;               ///< Something has changed since read()
    QHash<QString, int> m_covers;    ///< How often the picture of a notebook has changed
};
