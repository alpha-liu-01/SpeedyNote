#pragma once

// ============================================================================
// SteadyList - a list for QML that changes only where it is different
// ============================================================================
// If one notebook of two thousand goes, the others stay where they are: a new list would
// send the view back to its beginning, and make everything that can be seen anew.
// ============================================================================

#include <QAbstractListModel>
#include <QList>
#include <QVariantMap>

#include <algorithm>

class SteadyList : public QAbstractListModel
{
public:
    using QAbstractListModel::QAbstractListModel;

protected:
    /// More than this at once are another list.
    static constexpr qsizetype kMuch = 60;

    /// @p isSame: whether two entries are about the same thing, though it may have changed.
    /// @p another: something else is shown than before, so nothing has to stay where it is.
    template <typename T, typename Same>
    void become(QList<T>& list, const QList<T>& next, Same isSame, bool another = false)
    {
        const qsizetype most = qMin(list.size(), next.size());
        qsizetype head = 0, tail = 0;
        while (head < most && isSame(list[head], next[head])) {
            ++head;
        }
        while (tail < most - head && isSame(list[list.size() - 1 - tail], next[next.size() - 1 - tail])) {
            ++tail;
        }
        const qsizetype out = list.size() - head - tail, in = next.size() - head - tail;
        const int first = int(head);
        if (another && !list.isEmpty() && !next.isEmpty()) {
            // The rows stay, and say something else: that takes a quarter of the time of making them anew
            const qsizetype before = list.size(), now = next.size();
            if (now < before) {
                beginRemoveRows({}, int(now), int(before) - 1);
                list = next;
                endRemoveRows();
            } else if (now > before) {
                beginInsertRows({}, int(before), int(now) - 1);
                list = next;
                endInsertRows();
            }
            list = next;
            emit dataChanged(index(0), index(int(now) - 1));
            return;
        }
        if (another || (out > 0 && in > 0 && qMax(out, in) > kMuch && !isTurn(list, next, head, out, in, isSame))) {
            beginResetModel();
            list = next;
            endResetModel();
            return;
        }
        if (out > 1 && isTurn(list, next, head, out, in, isSame)) {
            // The last of them is the first now, such as a notebook that was opened
            beginMoveRows({}, first + int(out) - 1, first + int(out) - 1, {}, first);
            list = next;
            endMoveRows();
        } else {
            if (out > 0) {
                beginRemoveRows({}, first, first + int(out) - 1);
                list.remove(head, out);
                endRemoveRows();
            }
            if (in > 0) {
                beginInsertRows({}, first, first + int(in) - 1);
                list = next;
                endInsertRows();
            }
            list = next;
        }
        if (!list.isEmpty()) {
            emit dataChanged(index(0), index(int(list.size()) - 1));
        }
    }

private:
    template <typename T, typename Same>
    static bool isTurn(const QList<T>& list, const QList<T>& next, qsizetype head, qsizetype out, qsizetype in, Same isSame)
    {
        return out == in && out > 1 && isSame(list[head + out - 1], next[head])
            && std::equal(list.cbegin() + head, list.cbegin() + head + out - 1, next.cbegin() + head + 1, isSame);
    }
};

/// Of maps, each with an `id`. A delegate gets them as modelData.
class SteadyMaps final : public SteadyList
{
public:
    using SteadyList::SteadyList;

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(m_maps.size()); }
    QVariant data(const QModelIndex& index, int) const override { return m_maps.value(index.row()); }
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole + 1, "modelData"}}; }

    const QList<QVariantMap>& maps() const { return m_maps; }
    /// @return whether it is different
    bool set(const QList<QVariantMap>& maps)
    {
        if (maps == m_maps) {
            return false;
        }
        become(m_maps, maps, [](const QVariantMap& a, const QVariantMap& b) {
            return a.value(QStringLiteral("id")) == b.value(QStringLiteral("id"));
        });
        return true;
    }

private:
    QList<QVariantMap> m_maps;
};
