#include "StepsOnDisk.h"

#include "UndoAction.h"

#include <QCborArray>
#include <QCborMap>
#include <QCborValue>
#include <QDir>
#include <QStandardPaths>

namespace {

QCborArray toCbor(const QVector<UndoAction::StrokeSegment>& segments)
{
    QCborArray list;
    for (const UndoAction::StrokeSegment& s : segments) {
        list.append(QCborArray{s.pageUuid, s.tileCoord.first, s.tileCoord.second, s.layerIndex, s.layerId, s.zIndex, QCborMap::fromJsonObject(s.stroke.toJson())});
    }
    return list;
}

QCborArray toCbor(const QVector<UndoAction::ChangedObject>& objects)
{
    QCborArray list;
    for (const UndoAction::ChangedObject& o : objects) {
        list.append(QCborArray{o.pageUuid, o.tileCoord.first, o.tileCoord.second, o.id, QCborMap::fromJsonObject(o.data)});
    }
    return list;
}

QVector<UndoAction::StrokeSegment> segmentsOf(const QCborArray& list)
{
    QVector<UndoAction::StrokeSegment> segments;
    segments.reserve(list.size());
    for (const QCborValue& value : list) {
        const QCborArray one = value.toArray();
        UndoAction::StrokeSegment s;
        s.pageUuid = one[0].toString();
        s.tileCoord = {int(one[1].toInteger()), int(one[2].toInteger())};
        s.layerIndex = int(one[3].toInteger());
        s.layerId = one[4].toString();
        s.zIndex = int(one[5].toInteger());
        s.stroke = VectorStroke::fromJson(one[6].toMap().toJsonObject());
        segments.append(s);
    }
    return segments;
}

QVector<UndoAction::ChangedObject> objectsOf(const QCborArray& list)
{
    QVector<UndoAction::ChangedObject> objects;
    for (const QCborValue& value : list) {
        const QCborArray one = value.toArray();
        UndoAction::ChangedObject o;
        o.pageUuid = one[0].toString();
        o.tileCoord = {int(one[1].toInteger()), int(one[2].toInteger())};
        o.id = one[3].toString();
        o.data = one[4].toMap().toJsonObject();
        objects.append(o);
    }
    return objects;
}

QString placeForFiles()
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return !folder.isEmpty() && QDir().mkpath(folder) ? folder + QStringLiteral("/undo-XXXXXX") : QDir::tempPath() + QStringLiteral("/undo-XXXXXX");
}

} // namespace

StepsOnDisk::StepsOnDisk() : m_file(placeForFiles()) {}

bool StepsOnDisk::append(const UndoAction& action)
{
    if (!m_file.isOpen() && !m_file.open()) {
        return false;
    }
    Part part;
    for (const auto* segments : {&action.removedSegments, &action.addedSegments}) {
        for (const UndoAction::StrokeSegment& s : *segments) {
            part.page = s.pageUuid;
            if (s.pageUuid.isEmpty() && !part.tiles.contains(s.tileCoord)) {
                part.tiles.append(s.tileCoord);
            }
        }
    }
    for (const auto* objects : {&action.removedObjects, &action.addedObjects}) {
        for (const UndoAction::ChangedObject& o : *objects) {
            part.page = o.pageUuid;
            if (o.pageUuid.isEmpty() && !part.tiles.contains(o.tileCoord)) {
                part.tiles.append(o.tileCoord);
            }
        }
    }
    const QCborArray all{action.layerIndex, toCbor(action.removedSegments), toCbor(action.addedSegments), toCbor(action.removedObjects), toCbor(action.addedObjects)};
    const QByteArray data = qCompress(QCborValue(all).toCbor(), 1);
    part.at = m_file.size();
    part.size = data.size();
    if (!m_file.seek(part.at) || m_file.write(data) != data.size() || !m_file.flush()) {
        m_file.resize(part.at);
        return false;
    }
    m_parts.push_back(part);
    return true;
}

UndoAction StepsOnDisk::read(int part)
{
    UndoAction action;
    action.type = UndoAction::RemakeInk;
    const Part& where = m_parts[size_t(part)];
    if (!m_file.seek(where.at)) {
        return action;
    }
    const QCborArray all = QCborValue::fromCbor(qUncompress(m_file.read(where.size))).toArray();
    action.layerIndex = int(all.at(0).toInteger());
    action.removedSegments = segmentsOf(all.at(1).toArray());
    action.addedSegments = segmentsOf(all.at(2).toArray());
    action.removedObjects = objectsOf(all.at(3).toArray());
    action.addedObjects = objectsOf(all.at(4).toArray());
    return action;
}
