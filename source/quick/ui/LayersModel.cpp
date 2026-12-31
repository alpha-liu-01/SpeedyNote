// ============================================================================
// LayersModel - Implementation
// ============================================================================

#include "LayersModel.h"

#include "Talk.h"
#include "../../app/AppState.h"
#include "../../core/Document.h"
#include "../../core/DocumentSession.h"

#include <QCoreApplication>
#include <QPointer>

#include <algorithm>
#include <utility>

LayersModel::LayersModel(AppState* app, Talk* talk, QObject* parent)
    : SteadyList(parent)
    , m_app(app)
    , m_talk(talk)
{
    connect(m_app, &AppState::viewChanged, this, [this] {
        disconnect(m_views);
        if (m_app->view() && m_app->view()->session()) {
            m_views = connect(m_app->view()->session(), &DocumentSession::viewsChanged, this, &LayersModel::read, Qt::QueuedConnection);
        }
        settle();
    });
    m_app->follow(&DocumentViewport::layersShownChanged, this, [this] { settle(); });
    m_app->follow(&DocumentViewport::currentPageChanged, this, [this] { settle(); });
    m_app->follow(&DocumentViewport::layerInUseChanged, this, [this] { read(); });
    // Undo may have brought another page to this place, and a sync another layer
    m_app->follow(&DocumentViewport::undoAvailableChanged, this, [this] { read(); });
    m_app->follow(&DocumentViewport::pageStructureChangedByUndo, this, [this] { read(); });
}

Document* LayersModel::notebook() const { return m_app->notebook(); }

Page* LayersModel::page() const
{
    return m_app->isPaged() && m_app->pageCount() > 0 ? notebook()->page(m_app->page()) : nullptr;
}

QHash<int, QByteArray> LayersModel::roleNames() const
{
    return {{NameRole, "name"}, {ShownRole, "shown"}, {ActiveRole, "active"}, {PickedRole, "picked"}};
}

QVariant LayersModel::data(const QModelIndex& index, int role) const
{
    const Layer layer = m_layers.value(index.row());
    switch (role) {
    case NameRole:
        return layer.name;
    case ShownRole:
        return layer.shown;
    case ActiveRole:
        return index.row() == m_now;
    case PickedRole:
        return m_picked.contains(layer.id);
    default:
        return {};
    }
}

QStringList LayersModel::names() const
{
    QStringList names;
    for (const Layer& layer : m_layers) {
        names += layer.name;
    }
    return names;
}

bool LayersModel::canChange() const { return m_app->hasNotebook() && !m_app->isReadOnly(); }

void LayersModel::settle()
{
    if (DocumentViewport* const view = m_app->view()) {
        page();  // it may not be loaded yet
        view->leaveHiddenLayers();
    }
    read();
}

void LayersModel::read()
{
    QList<Layer> layers;
    int active = -1;
    const void* of = nullptr;
    if (Document* doc = notebook(); doc && doc->isEdgeless()) {
        for (const LayerDefinition& layer : doc->edgelessLayers()) {
            layers.prepend({layer.id, layer.name, m_app->view()->showsLayer(layer)});
        }
        active = doc->edgelessActiveLayerIndex();
        of = doc;
    } else if (Page* on = page()) {
        for (int i = 0; i < on->layerCount(); ++i) {
            const VectorLayer& layer = *on->layer(i);
            layers.prepend({layer.id, layer.name, m_app->view()->showsLayer(layer)});
        }
        active = qBound(0, on->activeLayerIndex, on->layerCount() - 1);
        of = on;
    }
    const int now = layers.isEmpty() ? -1 : int(layers.size()) - 1 - active;
    if (of != m_of) {
        stopPicking();
    }
    const bool ownShown = m_app->view() && m_app->view()->session() && m_app->view()->session()->hasSeveralViews();
    if (of == m_of && layers == m_layers && now == m_now && ownShown == m_ownShown) {
        return;
    }
    m_ownShown = ownShown;
    m_of = of;
    m_now = now;
    become(m_layers, layers, [](const Layer& a, const Layer& b) { return a.id == b.id; });
    emit listChanged();
}

void LayersModel::setActive(int layer)
{
    if (notebook()->isEdgeless()) {
        notebook()->setEdgelessActiveLayerIndex(layer);
        m_app->view()->setEdgelessActiveLayerIndex(layer);
    } else if (Page* on = page()) {
        on->activeLayerIndex = layer;
    }
}

void LayersModel::changed(bool mayMoveActive)
{
    DocumentViewport* view = m_app->view();
    if (const Page* on = page()) {
        notebook()->markPageDirty(notebook()->pageIndexByUuid(on->uuid));
    } else if (mayMoveActive) {
        view->setEdgelessActiveLayerIndex(notebook()->edgelessActiveLayerIndex());
    }
    emit view->documentModified();
    view->update();
    read();
}

void LayersModel::choose(int row)
{
    if (row >= 0 && row < count() && row != m_now) {
        // What is selected belongs to the layer before
        m_app->view()->putDownSelection();
        setActive(layerOf(row));
        read();
    }
}

void LayersModel::toggleShown(int row)
{
    if (!canChange() || row < 0 || row >= count()) {
        return;
    }
    DocumentViewport* const view = m_app->view();
    view->putDownSelection();
    const bool shown = !m_layers[row].shown;
    if (view->session()->hasSeveralViews()) {
        // On this side only, and not in the notebook. On all pages: they needn't be read for it,
        // and it counts for those that come later. The notebook may say one thing on this page
        // and another on the next, so for pages it is kept in any case.
        QHash<QString, bool> all = view->layersShown();
        if (page()) {
            all.insert(m_layers[row].name, shown);
        } else if (notebook()->edgelessLayers()[size_t(layerOf(row))].visible == shown) {
            all.remove(m_layers[row].id);
        } else {
            all.insert(m_layers[row].id, shown);
        }
        view->setLayersShown(all);  // settle() does the rest
        return;
    }
    if (Page* on = page()) {
        on->layer(layerOf(row))->visible = shown;
    } else {
        notebook()->setEdgelessLayerVisible(layerOf(row), shown);
    }
    changed();
}

void LayersModel::add()
{
    if (!canChange()) {
        return;
    }
    // The first number that no other has. One that is hidden here would be gone at once
    QStringList taken = names();
    const QHash<QString, bool>& shown = m_app->view()->layersShown();
    for (auto it = shown.cbegin(); it != shown.cend(); ++it) {
        if (!*it) {
            taken += it.key();
        }
    }
    QString name;
    for (int i = count() + 1; name.isEmpty() || taken.contains(name); ++i) {
        name = tr("Layer %1").arg(i);
    }
    m_app->view()->putDownSelection();
    if (Page* on = page()) {
        on->addLayer(name);
    } else {
        setActive(notebook()->addEdgelessLayer(name));
    }
    changed();
}

bool LayersModel::isEmpty(int layer) const
{
    if (const Page* on = page()) {
        return on->layer(layer)->isEmpty() && std::none_of(on->objects.cbegin(), on->objects.cend(), [layer](const auto& object) {
            return object->getLayerAffinity() == layer - 1;
        });
    }
    return false;
}

void LayersModel::remove(int row)
{
    if (!canChange() || row < 0 || row >= count() || count() < 2) {
        return;
    }
    const auto go = [this, id = m_layers[row].id] {
        const auto at = std::find_if(m_layers.cbegin(), m_layers.cend(), [&id](const Layer& layer) { return layer.id == id; });
        if (at == m_layers.cend() || !canChange()) {
            return;
        }
        const int layer = layerOf(int(at - m_layers.cbegin()));
        m_app->view()->putDownSelection();
        if (Page* on = page()) {
            on->removeLayer(layer);
        } else {
            notebook()->removeEdgelessLayer(layer);
        }
        changed();
    };
    if (isEmpty(layerOf(row))) {
        go();
        return;
    }
    m_talk->ask(tr("Delete \"%1\"?").arg(m_layers[row].name),
                tr("Everything written on it is deleted, too. Pictures, texts and links on it go to the layer below. This can't be undone."),
                {tr("Delete"), QCoreApplication::translate("QPlatformTheme", "Cancel")},
                [go](int button) {
                    if (button == 0) {
                        go();
                    }
                }, 0);
}

void LayersModel::duplicate(int row)
{
    if (!canChange() || row < 0 || row >= count()) {
        return;
    }
    m_app->view()->putDownSelection();
    Page* on = page();
    const int made = on ? on->duplicateLayer(layerOf(row)) : notebook()->duplicateEdgelessLayer(layerOf(row));
    if (made >= 0) {
        setActive(made);
        changed();
    }
}

void LayersModel::rename(int row)
{
    if (!canChange() || row < 0 || row >= count()) {
        return;
    }
    m_talk->askForText(tr("Name of the layer"), QString(), m_layers[row].name, [this, id = m_layers[row].id](int button, const QString& text) {
        const QString name = text.trimmed();
        for (int i = 0; button == 0 && !name.isEmpty() && canChange() && i < count(); ++i) {
            if (m_layers[i].id != id) {
                continue;
            }
            if (Page* on = page()) {
                const QString before = std::exchange(on->layer(layerOf(i))->name, name);
                emit renamed(before, name);
            } else {
                notebook()->setEdgelessLayerName(layerOf(i), name);
            }
            changed();
            return;
        }
    });
}

void LayersModel::move(int row, int to)
{
    if (!canChange() || row < 0 || row >= count() || to < 0 || to >= count() || row == to) {
        return;
    }
    m_app->view()->putDownSelection();
    if (Page* on = page()) {
        on->moveLayer(layerOf(row), layerOf(to));
    } else {
        notebook()->moveEdgelessLayer(layerOf(row), layerOf(to));
    }
    changed();
}

// ===== Several =====

void LayersModel::startPicking()
{
    if (canChange() && count() > 1 && !m_picking) {
        m_picking = true;
        emit pickedChanged();
    }
}

void LayersModel::stopPicking()
{
    if (m_picking || !m_picked.isEmpty()) {
        m_picking = false;
        m_picked.clear();
        emit pickedChanged();
        if (count() > 0) {
            emit dataChanged(index(0), index(count() - 1), {PickedRole});
        }
    }
}

void LayersModel::pick(int row)
{
    if (!canChange() || row < 0 || row >= count()) {
        return;
    }
    if (!m_picked.remove(m_layers[row].id)) {
        m_picked.insert(m_layers[row].id);
    }
    m_picking = true;
    emit pickedChanged();
    emit dataChanged(index(row), index(row), {PickedRole});
}

void LayersModel::pickAll()
{
    if (!canChange() || count() < 2) {
        return;
    }
    if (m_picked.size() == m_layers.size()) {  // the same shortcut twice
        stopPicking();
        return;
    }
    for (const Layer& layer : m_layers) {
        m_picked.insert(layer.id);
    }
    m_picking = true;
    emit pickedChanged();
    emit dataChanged(index(0), index(count() - 1), {PickedRole});
}

void LayersModel::merge()
{
    QVector<int> layers;  // from the lowest
    for (int row = count() - 1; row >= 0; --row) {
        if (m_picked.contains(m_layers[row].id)) {
            layers += layerOf(row);
        }
    }
    if (!canChange() || layers.size() < 2) {
        return;
    }
    const int into = layers.takeFirst();
    const QString name = m_layers[count() - 1 - into].name;
    m_app->view()->putDownSelection();
    const bool done = page() ? page()->mergeLayers(into, layers) : notebook()->mergeEdgelessLayers(into, layers);
    stopPicking();
    if (done) {
        setActive(into);
        changed();
        m_talk->say(tr("%n layer(s) merged into \"%1\"", nullptr, int(layers.size()) + 1).arg(name));
    }
}

void LayersModel::takeSelection(int row)
{
    if (canChange() && row >= 0 && row < count() && row != m_now) {
        DocumentViewport* const in = m_app->view();
        in->moveSelectionToLayer(layerOf(row));
        // Only as long as it is the last thing that was done there
        m_talk->say(tr("Now on \"%1\"").arg(m_layers[row].name),
                    [view = QPointer<DocumentViewport>(in), session = QPointer<DocumentSession>(in->session()), state = in->session()->historyState()] {
                        if (view && session && view->session() == session && session->historyState() == state) {
                            view->undo();
                        }
                    });
    }
}
