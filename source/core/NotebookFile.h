#pragma once

// ============================================================================
// NotebookFile - the main file of a notebook, in whichever version it is
// ============================================================================
// Since format 4 it is "notebook.json". SpeedyNote 1.x and 2.0.0-alpha1 have
// "document.json" (format 3). They don't refuse newer formats but write back only
// what they understand, so format 4 has another name: they can't open it.
//
// Everything that wants to know something about a notebook asks here, and gets it
// in the form of format 4. docs/FORMAT_V4.md describes it.
// ============================================================================

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace NotebookFile {

inline constexpr const char* kName = "notebook.json";
inline constexpr const char* kOldName = "document.json";

inline constexpr int kFormat = 4;
/// Until 2.0.0-beta2 the format may still change. Drafts before this one can be
/// read, later ones and the final one (without a number) can't.
inline constexpr int kDraft = 1;

struct Contents {
    enum class Status {
        Ok,
        None,     ///< Not a notebook
        Broken,   ///< Damaged, or can't be opened
        TooNew,   ///< Of a version that has to be newer than this one
    };
    Status status = Status::None;
    QString error;         ///< For the user, unless Ok

    QJsonObject json;      ///< Always as in format 4
    QJsonObject view;      ///< What format 3 has that belongs to the device (see DeviceStore)
    bool old = false;      ///< It is a document.json
    bool mayEdit = true;   ///< False if a newer version says that this one would do harm

    bool ok() const { return status == Status::Ok; }
    QString id() const { return json.value(QLatin1String("id")).toString(); }
    QString name() const { return json.value(QLatin1String("name")).toString(); }
    bool isEdgeless() const;
};

/// Never changes anything, also when a save was interrupted.
Contents read(const QString& bundlePath);

/// Whether the folder is a notebook.
bool exists(const QString& bundlePath);
/// The name of the main file. notebook.json counts if both are there.
QString currentName(const QString& bundlePath);
/// Where it is right now (see BundleSave::currentPath).
QString currentPath(const QString& bundlePath);

/// When the notebook was changed last. A stroke doesn't change the main file, but
/// each save touches the folder of the pages or tiles.
QDateTime lastChanged(const QString& bundlePath);

/// The PDFs outside of the notebook that it uses, as absolute paths. What this
/// device knows about them counts as well.
QStringList pdfPaths(const QString& bundlePath, const Contents& contents);
/// The name of the PDF the notebook was made for. Empty if there is none.
QString mainPdfName(const QJsonObject& json);

/// Says where the PDF is that the notebook was made for, in the file as it is
/// (@p old: a document.json, which has the absolute path as well).
void setMainPdf(QJsonObject& raw, bool old, const QString& relativePath, const QString& absolutePath);

/// The colours a user gave the notebook, 1 to 7, in this order. The third is the star of 1.x.
inline constexpr int kMarks = 7;
inline constexpr int kStar = 3;
QList<int> marksOf(const QJsonObject& json);
void setMarks(QJsonObject& json, const QList<int>& marks);

/// What is different in the main file, of what was there before and still is: the names
/// of its fields, "<layer id>/name" and so on, the ids of PDFs that are other files, and "layers" and
/// "pages" for their order. Nothing if @p before is empty.
QStringList changes(const QJsonObject& before, const QJsonObject& now);

/// The bytes of the file.
QByteArray toData(const QJsonObject& json);

/// @p v3 is a document.json. @p view takes what belongs to the device.
QJsonObject fromV3(const QJsonObject& v3, QJsonObject& view);

/// Names a version has to know to open or to edit a notebook. None so far.
bool knowsFeature(const QString& name);

} // namespace NotebookFile
