// ============================================================================
// NotebookFile - Implementation
// ============================================================================

#include "NotebookFile.h"

#include "BundleSave.h"
#include "DeviceStore.h"
#include "Revision.h"
#include "UnknownFields.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>
#include <limits>

namespace {

/// The same on every device and each time, unlike a new id.
QString derivedId(const QString& text)
{
    static const QUuid space(QStringLiteral("{3f0c1a52-0d6e-4f0e-9c55-8a7f6b1d2e40}"));
    return QUuid::createUuidV5(space, text).toString(QUuid::WithoutBraces);
}

bool hasOnlyKnownFeatures(const QJsonValue& list)
{
    const QJsonArray names = list.toArray();
    return std::all_of(names.cbegin(), names.cend(),
                       [](const auto& name) { return NotebookFile::knowsFeature(name.toString()); });
}

void copyFields(const QJsonObject& from, QJsonObject& to, std::initializer_list<const char*> fields)
{
    for (const char* field : fields) {
        const auto it = from.constFind(QLatin1String(field));
        if (it != from.constEnd()) {
            to[QLatin1String(field)] = it.value();
        }
    }
}

/// The PDFs of format 3, with their paths in @p paths.
QJsonArray pdfsFromV3(const QJsonObject& v3, const QString& notebookId, QJsonObject& paths)
{
    QJsonArray pdfs;
    const auto add = [&](QJsonObject pdf, const QString& path) {
        if (!path.isEmpty()) {
            pdf[QStringLiteral("name")] = QFileInfo(path).fileName();
            paths[pdf.value(QStringLiteral("id")).toString()] = path;
        }
        pdfs.append(pdf);
    };
    const QString mainRelativePath = v3.value(QStringLiteral("pdf_relative_path")).toString();

    const QJsonArray sources = v3.value(QStringLiteral("pdf_sources")).toArray();
    // Without the field, the first one is the notebook's own
    const bool saysPrimary = v3.contains(QStringLiteral("pdf_primary_id"));
    const QString primaryId = v3.value(QStringLiteral("pdf_primary_id")).toString();
    for (int i = 0; i < sources.size(); ++i) {
        QJsonObject pdf = sources.at(i).toObject();
        const QString path = pdf.take(QStringLiteral("path")).toString();
        QString id = pdf.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            id = derivedId(notebookId + QStringLiteral("/pdf/%1").arg(i));
            pdf[QStringLiteral("id")] = id;
        }
        if (saysPrimary ? !primaryId.isEmpty() && id == primaryId : i == 0) {
            pdf[QStringLiteral("primary")] = true;
            if (pdf.value(QStringLiteral("relative_path")).toString().isEmpty()
                && !mainRelativePath.isEmpty()) {
                pdf[QStringLiteral("relative_path")] = mainRelativePath;
            }
        }
        add(pdf, path);
    }

    const QString path = v3.value(QStringLiteral("pdf_path")).toString();
    if (pdfs.isEmpty() && (!path.isEmpty() || !mainRelativePath.isEmpty())) {
        QJsonObject pdf{{QStringLiteral("id"), derivedId(notebookId + QStringLiteral("/pdf"))},
                        {QStringLiteral("primary"), true}};
        if (!mainRelativePath.isEmpty()) {
            pdf[QStringLiteral("relative_path")] = mainRelativePath;
        }
        if (const QString hash = v3.value(QStringLiteral("pdf_hash")).toString(); !hash.isEmpty()) {
            pdf[QStringLiteral("hash")] = hash;
        }
        if (const qint64 size = v3.value(QStringLiteral("pdf_size")).toInteger(); size > 0) {
            pdf[QStringLiteral("size")] = size;
        }
        add(pdf, path);
    }
    return pdfs;
}

} // namespace

namespace NotebookFile {

bool Contents::isEdgeless() const
{
    return json.value(QLatin1String("mode")).toString().compare(QLatin1String("edgeless"),
                                                                Qt::CaseInsensitive) == 0;
}

bool knowsFeature(const QString& name)
{
    Q_UNUSED(name);
    return false;
}

QString currentName(const QString& bundlePath)
{
    const QString name = QLatin1String(kName);
    return QFile::exists(BundleSave::currentPath(bundlePath, name)) ? name : QLatin1String(kOldName);
}

QString currentPath(const QString& bundlePath)
{
    return BundleSave::currentPath(bundlePath, currentName(bundlePath));
}

bool exists(const QString& bundlePath)
{
    return !bundlePath.isEmpty() && QFile::exists(currentPath(bundlePath));
}

QDateTime lastChanged(const QString& bundlePath)
{
    QDateTime latest;
    for (const QString& part : {currentName(bundlePath), QStringLiteral("pages"), QStringLiteral("tiles")}) {
        const QDateTime time = QFileInfo(bundlePath + QLatin1Char('/') + part).lastModified();
        if (time.isValid() && (!latest.isValid() || time > latest)) {
            latest = time;
        }
    }
    return latest;
}

Contents read(const QString& bundlePath)
{
    Contents contents;
    const QString name = currentName(bundlePath);
    contents.old = name == QLatin1String(kOldName);
    QFile file(BundleSave::currentPath(bundlePath, name));
    if (bundlePath.isEmpty() || !file.exists()) {
        contents.error = QCoreApplication::translate("NotebookFile", "This folder is not a SpeedyNote notebook.");
        return contents;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        contents.status = Contents::Status::Broken;
        contents.error = QCoreApplication::translate("NotebookFile", "The file \"%1\" of the notebook can't be opened:\n%2").arg(name, file.errorString());
        return contents;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (!document.isObject()) {
        contents.status = Contents::Status::Broken;
        contents.error = QCoreApplication::translate("NotebookFile", "The file \"%1\" of the notebook is damaged:\n%2").arg(name, parseError.errorString());
        return contents;
    }

    const QJsonObject json = document.object();
    const int format = json.value(contents.old ? QLatin1String("bundle_format_version")
                                               : QLatin1String("format")).toInt(contents.old ? 1 : kFormat);
    // Without a draft number it is the final format 4, which may differ from this
    const int draft = json.value(QLatin1String("draft")).toInt(std::numeric_limits<int>::max());
    if (format > (contents.old ? 3 : kFormat) || (!contents.old && draft > kDraft)
        || !hasOnlyKnownFeatures(json.value(QLatin1String("needs_to_open")))) {
        contents.status = Contents::Status::TooNew;
        contents.error = QCoreApplication::translate("NotebookFile", "This notebook was made with a newer version of SpeedyNote. "
                            "Please update SpeedyNote to open it.");
        return contents;
    }
    contents.status = Contents::Status::Ok;
    contents.mayEdit = hasOnlyKnownFeatures(json.value(QLatin1String("needs_to_edit")));
    contents.json = contents.old ? fromV3(json, contents.view) : json;
    if (contents.id().isEmpty()) {
        contents.json[QLatin1String("id")] =
            derivedId(QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath()));
    }
    return contents;
}

QStringList pdfPaths(const QString& bundlePath, const Contents& contents)
{
    QStringList paths;
    const auto add = [&](const QString& path) {
        const QString clean = path.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path).absoluteFilePath());
        if (!clean.isEmpty() && !paths.contains(clean)) {
            paths.append(clean);
        }
    };
    const QJsonObject here = DeviceStore::view(contents.id(), bundlePath).value(QLatin1String("pdf_paths")).toObject();
    const QJsonObject there = contents.view.value(QLatin1String("pdf_paths")).toObject();
    const QJsonArray pdfs = contents.json.value(QLatin1String("pdfs")).toArray();
    for (const auto& value : pdfs) {
        const QJsonObject pdf = value.toObject();
        const QString id = pdf.value(QLatin1String("id")).toString();
        add(here.value(id).toString());
        add(there.value(id).toString());
        if (const QString path = pdf.value(QLatin1String("relative_path")).toString(); !path.isEmpty()) {
            add(QDir(bundlePath).absoluteFilePath(path));
        }
    }
    return paths;
}

QString mainPdfName(const QJsonObject& json)
{
    const QJsonArray pdfs = json.value(QLatin1String("pdfs")).toArray();
    for (const auto& value : pdfs) {
        const QJsonObject pdf = value.toObject();
        if (pdf.value(QLatin1String("primary")).toBool()) {
            const QString name = pdf.value(QLatin1String("name")).toString();
            return !name.isEmpty() ? name
                                   : QFileInfo(pdf.value(QLatin1String("relative_path")).toString()).fileName();
        }
    }
    return {};
}

void setMainPdf(QJsonObject& raw, bool old, const QString& relativePath, const QString& absolutePath)
{
    const QString list = old ? QStringLiteral("pdf_sources") : QStringLiteral("pdfs");
    const QString primaryId = raw.value(QStringLiteral("pdf_primary_id")).toString();
    if (old) {
        raw[QStringLiteral("pdf_relative_path")] = relativePath;
        if (!absolutePath.isEmpty()) {
            raw[QStringLiteral("pdf_path")] = absolutePath;
        }
    }
    QJsonArray pdfs = raw.value(list).toArray();
    for (qsizetype i = 0; i < pdfs.size(); ++i) {
        QJsonObject pdf = pdfs.at(i).toObject();
        const bool primary = !old ? pdf.value(QStringLiteral("primary")).toBool()
            : raw.contains(QStringLiteral("pdf_primary_id"))
                ? !primaryId.isEmpty() && pdf.value(QStringLiteral("id")).toString() == primaryId
                : i == 0;
        if (primary) {
            pdf[QStringLiteral("relative_path")] = relativePath;
            if (old && !absolutePath.isEmpty()) {
                pdf[QStringLiteral("path")] = absolutePath;
            }
            pdfs[i] = pdf;
            raw[list] = pdfs;
        }
    }
}

QByteArray toData(const QJsonObject& json)
{
    return QJsonDocument(json).toJson(QJsonDocument::Indented);
}

QJsonObject fromV3(const QJsonObject& v3, QJsonObject& view)
{
    static constexpr const char* kV3Fields[] = {
        "bundle_format_version", "notebook_id", "name", "author", "created", "last_modified", "mode",
        "pdf_path", "pdf_hash", "pdf_size", "pdf_relative_path", "pdf_sources", "pdf_primary_id",
        "last_accessed_page", "default_background", "ocr_language", "ocr_snap_to_background",
        "ocr_auto_recognize", "ocr_show_text", "ocr_cjk_grid_mode", "pdf_invert_dark",
        "pdf_invert_include_images", "page_count", "tile_index", "tile_size", "layers",
        "active_layer_index", "last_position", "position_history", "page_order", "page_metadata", "pages",
        // Of even older versions
        "id", "format_version", "background_style", "background_color", "background_density"};
    QJsonObject json = UnknownFields::of(v3, kV3Fields);
    json[QStringLiteral("format")] = kFormat;
    json[QStringLiteral("draft")] = kDraft;

    QString id = v3.value(QStringLiteral("notebook_id")).toString();
    if (id.isEmpty()) {
        id = v3.value(QStringLiteral("id")).toString();
    }
    json[QStringLiteral("id")] = id;
    copyFields(v3, json, {"name", "author", "created", "mode", "default_background", "ocr_language",
                          "ocr_snap_to_background", "ocr_auto_recognize", "ocr_show_text",
                          "ocr_cjk_grid_mode", "pdf_invert_dark", "pdf_invert_include_images"});
    if (!v3.contains(QStringLiteral("default_background")) && v3.contains(QStringLiteral("background_style"))) {
        const int spacing = v3.value(QStringLiteral("background_density")).toInt(32);
        json[QStringLiteral("default_background")] = QJsonObject{
            {QStringLiteral("type"), v3.value(QStringLiteral("background_style"))},
            {QStringLiteral("color"), v3.value(QStringLiteral("background_color")).toString(QStringLiteral("#ffffff"))},
            {QStringLiteral("grid_spacing"), spacing},
            {QStringLiteral("line_spacing"), spacing}};
    }

    QJsonObject paths;
    const QJsonArray pdfs = pdfsFromV3(v3, id, paths);
    if (!pdfs.isEmpty()) {
        json[QStringLiteral("pdfs")] = pdfs;
    }

    if (v3.contains(QStringLiteral("page_order"))) {
        const QJsonObject metadata = v3.value(QStringLiteral("page_metadata")).toObject();
        const QJsonArray order = v3.value(QStringLiteral("page_order")).toArray();
        QJsonArray pages;
        for (const auto& uuid : order) {
            QJsonObject page = metadata.value(uuid.toString()).toObject();
            page[QStringLiteral("id")] = uuid;
            if (page.contains(QStringLiteral("pdf_source"))) {
                page[QStringLiteral("pdf")] = page.take(QStringLiteral("pdf_source"));
            }
            pages.append(page);
        }
        json[QStringLiteral("pages")] = pages;
    }
    if (v3.contains(QStringLiteral("tile_index"))) {
        const QJsonArray index = v3.value(QStringLiteral("tile_index")).toArray();
        QJsonArray tiles;
        for (const auto& at : index) {
            tiles.append(QJsonObject{{QStringLiteral("id"), at}});
        }
        json[QStringLiteral("tiles")] = tiles;
    }
    copyFields(v3, json, {"tile_size", "layers"});
    if (v3.value(QStringLiteral("mode")).toString() == QLatin1String("edgeless")
        && v3.contains(QStringLiteral("layers"))) {
        // Objects in tiles name their layer by its place in the list
        const QJsonArray layers = v3.value(QStringLiteral("layers")).toArray();
        QJsonArray order;
        for (const auto& layer : layers) {
            order.append(layer.toObject().value(QStringLiteral("id")));
        }
        json[QStringLiteral("old_layer_order")] = order;
    }

    view = {};
    if (!paths.isEmpty()) {
        view[QStringLiteral("pdf_paths")] = paths;
    }
    const auto toView = [&](const char* field, const char* name) {
        if (const auto it = v3.constFind(QLatin1String(field)); it != v3.constEnd()) {
            view[QLatin1String(name)] = it.value();
        }
    };
    toView("last_accessed_page", "last_page");
    toView("active_layer_index", "active_layer");
    toView("last_position", "position");
    toView("position_history", "position_history");
    return json;
}

QList<int> marksOf(const QJsonObject& json)
{
    QList<int> marks;
    const QJsonArray list = json.value(QLatin1String("marks")).toArray();
    for (const auto& value : list) {
        if (const int mark = value.toInt(); mark >= 1 && mark <= kMarks && !marks.contains(mark)) {
            marks.append(mark);
        }
    }
    std::sort(marks.begin(), marks.end());
    return marks;
}

void setMarks(QJsonObject& json, const QList<int>& marks)
{
    QJsonArray list;
    for (const int mark : marks) {
        list.append(mark);
    }
    if (list.isEmpty()) {
        json.remove(QLatin1String("marks"));
    } else {
        json[QLatin1String("marks")] = list;
    }
}

QStringList changes(const QJsonObject& before, const QJsonObject& now)
{
    QStringList changed;
    if (before.isEmpty()) {
        return changed;
    }
    // The rest isn't changed, follows from something else, or has notes of its own
    static constexpr const char* kOthers[] = {
        "format", "draft", "id", "mode", "tile_size", "old_layer_order", "reach_margin", "layers", "pdfs",
        "pages", "tiles", "deleted", "changed", Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown};
    for (const QJsonObject* names : {&now, &before}) {
        for (auto it = names->constBegin(); it != names->constEnd(); ++it) {
            const QString name = it.key();
            if (!UnknownFields::contains(kOthers, name) && !changed.contains(name)
                && now.value(name) != before.value(name)) {
                changed.append(name);
            }
        }
    }

    for (const char* list : {"layers", "pdfs", "pages"}) {
        const QString name = QLatin1String(list);
        const QJsonArray is = now.value(name).toArray();
        const QJsonArray was = before.value(name).toArray();
        if (is == was) {
            continue;
        }
        const auto idOf = [](const QJsonValue& value) { return value.toObject().value(QLatin1String("id")).toString(); };
        QHash<QString, qsizetype> places;
        for (qsizetype i = 0; i < was.size(); ++i) {
            places.insert(idOf(was.at(i)), i);
        }
        qsizetype last = -1;
        bool moved = false;
        for (const auto& value : is) {
            const QString id = idOf(value);
            const auto place = places.constFind(id);
            if (place == places.cend()) {
                continue;
            }
            moved = moved || *place < last;
            last = *place;
            const QJsonObject thing = value.toObject();
            const QJsonObject earlier = was.at(*place).toObject();
            // The rest of it follows from the file, and from where that is
            if (name == QLatin1String("pdfs")
                && thing.value(QLatin1String("hash")) != earlier.value(QLatin1String("hash"))) {
                changed.append(id);
            } else if (name == QLatin1String("layers")) {
                for (auto it = thing.constBegin(); it != thing.constEnd(); ++it) {
                    if (it.value() != earlier.value(it.key())) {
                        changed.append(id + QLatin1Char('/') + it.key());
                    }
                }
            }
        }
        if (moved && name != QLatin1String("pdfs")) {
            changed.append(name);
        }
    }
    return changed;
}

} // namespace NotebookFile
