// ============================================================================
// ContainerFile - Implementation
// ============================================================================

#include "ContainerFile.h"

#include "BundleSave.h"

#include "../objects/ImageObject.h"
#include "../objects/UnknownObject.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include <charconv>
#include <cstring>

namespace {

/// A JSON number at @p at, which is moved past it.
bool readNumber(const char*& at, const char* end, double& out)
{
    const auto digit = [end](const char* c) { return c < end && *c >= '0' && *c <= '9'; };
    if (!digit(at) && !(*at == '-' && digit(at + 1))) {
        return false;
    }
#ifdef __cpp_lib_to_chars
    const auto [next, error] = std::from_chars(at, end, out);
    at = next;
    return error == std::errc();
#else
    const char* begin = at;
    while (digit(at) || (at < end && std::strchr("+-.eE", *at))) {
        ++at;
    }
    bool ok = false;
    out = QByteArrayView(begin, at).toDouble(&ok);
    return ok;
#endif
}

/// The points of a stroke as StrokePoint::toJson() writes them, from after the
/// "[" at @p at to after the "]". False if anything else is there.
///
/// Points are nearly all of a file, and QJsonDocument makes an object of each:
/// ten times the work of reading the numbers.
bool readPoints(const char*& at, const char* end, QVector<StrokePoint>& out)
{
    const auto next = [&](char c) { return at < end && *at == c && (++at, true); };
    out.clear();
    if (next(']')) {
        return true;
    }
    do {
        StrokePoint point = StrokePoint::fromJson({});
        if (!next('{')) {
            return false;
        }
        do {
            double value = 0.0;
            if (end - at < 5 || at[0] != '"' || at[2] != '"' || at[3] != ':') {
                return false;
            }
            const char key = at[1];
            at += 4;
            if (!readNumber(at, end, value)) {
                return false;
            }
            switch (key) {
            case 'x': point.pos.setX(value); break;
            case 'y': point.pos.setY(value); break;
            case 'p': point.pressure = value; break;
            case 't': point.timestamp = static_cast<qint64>(value); break;
            default: return false;
            }
        } while (next(','));
        if (!next('}')) {
            return false;
        }
        out.append(point);
    } while (next(','));
    return next(']');
}

/**
 * @brief Finds the strokes' points in the JSON of a page or tile.
 *
 * Goes by where they are, layers > strokes > points, not by the name alone:
 * things only a newer version knows may have points or layers of their own.
 */
class PointLists {
public:
    PointLists(const QByteArray& json, QVector<QVector<StrokePoint>>& lists)
        : m_json(json), m_lists(lists), m_at(json.constData()), m_end(m_at + json.size())
    {
    }

    /// The JSON with each list of points replaced by its index in the lists.
    QByteArray take()
    {
        const auto points = [&](QByteArrayView name) { return name == "points" ? list() : skip(); };
        const auto strokes = [&](QByteArrayView name) {
            return name == "strokes" ? elements([&] { return members(points); }) : skip();
        };
        members([&](QByteArrayView name) {
            if (name != "layers") {
                return skip();
            }
            elements([&] { return members(strokes); });
            return false;  // nothing of interest after them
        });
        m_out.append(m_json.constData() + m_copied, m_json.size() - m_copied);
        return m_out;
    }

    /// The JSON with an empty list of layers.
    QByteArray withoutLayers()
    {
        members([&](QByteArrayView name) {
            if (name != "layers") {
                return skip();
            }
            const qsizetype from = m_at - m_json.constData();
            if (skip()) {
                m_out = m_json.first(from) + "[]";
                m_copied = m_at - m_json.constData();
            }
            return false;  // there is only one
        });
        m_out.append(m_json.constData() + m_copied, m_json.size() - m_copied);
        return m_out;
    }

private:
    bool next(char c)
    {
        while (m_at < m_end && (*m_at == ' ' || *m_at == '\n' || *m_at == '\r' || *m_at == '\t')) {
            ++m_at;
        }
        return m_at < m_end && *m_at == c && (++m_at, true);
    }

    /// From after its first quote to after its last. @p text is what is between.
    bool string(QByteArrayView* text = nullptr)
    {
        const char* const begin = m_at;
        while (const auto* quote = static_cast<const char*>(
                   m_at < m_end ? std::memchr(m_at, '"', m_end - m_at) : nullptr)) {
            m_at = quote + 1;
            const char* before = quote;
            while (before > begin && before[-1] == '\\') {
                --before;
            }
            if ((quote - before) % 2 == 0) {
                if (text) {
                    *text = QByteArrayView(begin, quote);
                }
                return true;
            }
        }
        return false;
    }

    /// Past any value.
    bool skip()
    {
        int depth = 0;
        for (; m_at < m_end; ++m_at) {
            switch (*m_at) {
            case '"':
                ++m_at;
                if (!string()) {
                    return false;
                }
                --m_at;
                break;
            case '{':
            case '[':
                ++depth;
                break;
            case '}':
            case ']':
                if (depth == 0) {
                    return true;  // that of what the value is in
                }
                --depth;
                break;
            case ',':
                if (depth == 0) {
                    return true;
                }
                break;
            default:
                break;
            }
        }
        return false;
    }

    /// Calls @p member with each name; it has to move past the value, or return
    /// false to stop. So does this.
    template <typename Member>
    bool members(Member member)
    {
        if (!next('{')) {
            return skip();
        }
        if (next('}')) {
            return true;
        }
        do {
            QByteArrayView name;
            if (!next('"') || !string(&name) || !next(':') || !member(name)) {
                return false;
            }
        } while (next(','));
        return next('}');
    }

    template <typename Element>
    bool elements(Element element)
    {
        if (!next('[')) {
            return skip();
        }
        if (next(']')) {
            return true;
        }
        do {
            if (!element()) {
                return false;
            }
        } while (next(','));
        return next(']');
    }

    /// Points not written as expected stay where they are, for QJsonDocument.
    bool list()
    {
        const char* const begin = m_at;
        if (next('[')) {
            const char* const from = m_at;
            if (readPoints(m_at, m_end, m_points)) {
                m_out.append(m_json.constData() + m_copied, from - 1 - m_json.constData() - m_copied);
                m_out.append(QByteArray::number(m_lists.size()));
                m_lists.append(QVector<StrokePoint>(m_points.cbegin(), m_points.cend()));  // no spare room
                m_copied = m_at - m_json.constData();
                return true;
            }
        }
        m_at = begin;
        return skip();
    }

    const QByteArray& m_json;
    QVector<QVector<StrokePoint>>& m_lists;
    const char* m_at;
    const char* const m_end;
    QVector<StrokePoint> m_points;
    QByteArray m_out;
    qsizetype m_copied = 0;
};

} // namespace

QString ContainerRequest::pathStem() const
{
    return isPage() ? bundlePath + QStringLiteral("/pages/") + uuid
                    : bundlePath + QStringLiteral("/tiles/%1,%2").arg(tile.first).arg(tile.second);
}

QJsonObject ContainerFile::withoutStrokes(const QByteArray& data, bool& ok)
{
    QVector<QVector<StrokePoint>> none;
    QJsonParseError error;
    const QJsonDocument json = QJsonDocument::fromJson(PointLists(data, none).withoutLayers(), &error);
    ok = error.error == QJsonParseError::NoError && json.isObject();
    return json.object();
}

ContainerFile ContainerFile::read(const ContainerRequest& request, bool withImages)
{
    ContainerFile out;
    const QString stem = request.pathStem().mid(request.bundlePath.size() + 1);
    QFile file(BundleSave::currentPath(request.bundlePath, stem + QStringLiteral(".json")));
    out.stamp = NotebookIndex::Stamp::of(file.fileName());
    if (!file.open(QIODevice::ReadOnly)) {
        if (file.exists()) {
            out.status = Status::Broken;
            out.error = file.errorString();
        }
        return out;
    }
    QJsonParseError parseError;
    QVector<QVector<StrokePoint>> points;
    const QByteArray data = file.readAll();
    out.json = QJsonDocument::fromJson(PointLists(data, points).take(), &parseError).object();
    file.close();
    if (parseError.error != QJsonParseError::NoError) {
        out.status = Status::Broken;
        out.error = parseError.errorString();
        return out;
    }
    out.status = Status::Ok;

    const QJsonArray layers = out.json.value(QStringLiteral("layers")).toArray();
    for (const auto& layer : layers) {
        out.layers.push_back(
            std::make_unique<VectorLayer>(VectorLayer::fromJson(layer.toObject(), &points)));
    }
    out.json.remove(QStringLiteral("layers"));

    const QJsonArray objects = withImages ? out.json.value(QStringLiteral("objects")).toArray() : QJsonArray();
    for (const auto& value : objects) {
        const QJsonObject object = value.toObject();
        QString path;
        if (object.value(QStringLiteral("type")).toString() == QLatin1String("image")) {
            if (!object.contains(QStringLiteral("embeddedImageData"))) {
                path = ImageObject::resolvePath(
                    object.value(QStringLiteral("imagePath")).toString(), request.bundlePath);
            }
        } else if (const QString preview = UnknownObject::previewFile(object); !preview.isEmpty()) {
            path = request.bundlePath + QLatin1Char('/') + preview;
        }
        if (path.isEmpty() || out.images.contains(path)) {
            continue;
        }
        const QImage image(path);
        if (!image.isNull()) {
            // The format pixmaps have, so that making one does not convert
            out.images.insert(path, image.convertToFormat(
                image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied
                                        : QImage::Format_RGB32));
        }
    }

    QFile ocr(BundleSave::currentPath(request.bundlePath, stem + QStringLiteral(".ocr.json")));
    if (ocr.exists() && ocr.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(ocr.readAll(), &parseError);
        if (parseError.error == QJsonParseError::NoError) {
            out.ocr = doc.object();
        }
    }
    return out;
}
