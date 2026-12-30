#pragma once

// ============================================================================
// LayersModel - `Layers` in QML: the layers of the page in use, or of the canvas (beta1 3.5)
// ============================================================================
// The topmost one comes first, as people see them. Each page has layers of its own; a
// canvas has one list for all of it. Rows are what QML counts, `layer` is what the
// notebook counts, from the lowest.
// ============================================================================

#include "SteadyList.h"

#include <QSet>
#include <QStringList>

class AppState;
class Document;
class Page;
class Talk;

class LayersModel final : public SteadyList
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY listChanged)
    /// The row that is written on. -1: there are none
    Q_PROPERTY(int now READ now NOTIFY listChanged)
    Q_PROPERTY(QStringList names READ names NOTIFY listChanged)
    Q_PROPERTY(bool canChange READ canChange NOTIFY listChanged)
    /// The notebook is on both sides: what is hidden here, is only hidden here
    Q_PROPERTY(bool ownShown READ isOwnShown NOTIFY listChanged)
    Q_PROPERTY(bool picking READ isPicking NOTIFY pickedChanged)
    Q_PROPERTY(int picked READ pickedCount NOTIFY pickedChanged)

public:
    enum Role { NameRole = Qt::UserRole + 1, ShownRole, ActiveRole, PickedRole };

    LayersModel(AppState* app, Talk* talk, QObject* parent);

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(m_layers.size()); }
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_layers.size()); }
    int now() const { return m_now; }
    QStringList names() const;
    bool canChange() const;
    bool isOwnShown() const { return m_ownShown; }
    bool isPicking() const { return m_picking; }
    int pickedCount() const { return int(m_picked.size()); }

    /// To be written on
    Q_INVOKABLE void choose(int row);
    Q_INVOKABLE void toggleShown(int row);
    Q_INVOKABLE void add();
    /// Asks first if something is on it: this can't be undone.
    Q_INVOKABLE void remove(int row);
    Q_INVOKABLE void duplicate(int row);
    Q_INVOKABLE void rename(int row);
    Q_INVOKABLE void move(int row, int to);
    /// The chosen ones, into the lowest of them
    Q_INVOKABLE void startPicking();
    Q_INVOKABLE void stopPicking();
    Q_INVOKABLE void pick(int row);
    Q_INVOKABLE void pickAll();
    Q_INVOKABLE void merge();
    /// What is selected on the page goes there.
    Q_INVOKABLE void takeSelection(int row);

    /// Somebody else may have changed them.
    void read();

signals:
    void listChanged();
    void pickedChanged();
    /// On a page. What is shown on one side only, goes by the name
    void renamed(const QString& before, const QString& name);

private:
    struct Layer {
        QString id;
        QString name;
        bool shown = true;
        bool operator==(const Layer& other) const { return id == other.id && name == other.name && shown == other.shown; }
    };
    Document* notebook() const;
    Page* page() const;  ///< Null for a canvas
    int layerOf(int row) const { return count() - 1 - row; }
    void setActive(int layer);
    /// Not on a layer that is hidden here, and read()
    void settle();
    /// The notebook was changed here.
    void changed(bool mayMoveActive = true);
    /// On a canvas only in what is loaded: what isn't may have something, too
    bool isEmpty(int layer) const;

    AppState* m_app;
    QMetaObject::Connection m_views;
    Talk* m_talk;
    QList<Layer> m_layers;  ///< The topmost first
    int m_now = -1;
    bool m_ownShown = false;
    bool m_picking = false;
    QSet<QString> m_picked;
    const void* m_of = nullptr;  ///< Whose they are
};
