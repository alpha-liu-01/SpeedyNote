// ============================================================================
// PdfStreams - Implementation
// ============================================================================

#include "PdfStreams.h"

#ifdef SPEEDYNOTE_MUPDF_EXPORT

#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#include <QDebug>

PdfStreams::PdfStreams(fz_context* ctx, pdf_document* document, const QString& outputPath)
    : m_ctx(ctx)
    , m_document(document)
    , m_file(outputPath + QStringLiteral(".XXXXXX.tmp"))
{
}

void PdfStreams::set(pdf_obj* object, const QByteArray& content)
{
    unsigned char* data = nullptr;
    fz_buffer* buffer = nullptr;
    fz_var(data);
    fz_var(buffer);
    fz_try(m_ctx) {
        // Three times as fast as the default level, for 5 % more. It is most of the
        // time an export takes.
        constexpr auto level = fz_deflate_level(3);
        size_t size = 0;
        data = fz_new_deflated_data(m_ctx, &size,
                                    reinterpret_cast<const unsigned char*>(content.constData()),
                                    size_t(content.size()), level);
        // Takes the data also if it fails
        unsigned char* const given = data;
        data = nullptr;
        buffer = fz_new_buffer_from_data(m_ctx, given, size);
        pdf_dict_put(m_ctx, object, PDF_NAME(Filter), PDF_NAME(FlateDecode));
        pdf_update_stream(m_ctx, m_document, object, buffer, 1);
    }
    fz_always(m_ctx) {
        fz_drop_buffer(m_ctx, buffer);
        fz_free(m_ctx, data);
    }
    fz_catch(m_ctx) {
        fz_rethrow(m_ctx);
    }
    keep(object);
}

void PdfStreams::keep(pdf_obj* object)
{
    if (!m_useFile || !pdf_is_stream(m_ctx, object)) {
        return;
    }
    m_inMemory.push_back(pdf_to_num(m_ctx, object));
    m_bytesInMemory += size_t(qMax(0, pdf_dict_get_int(m_ctx, object, PDF_NAME(Length))));
    if (pdf_obj* mask = pdf_dict_get(m_ctx, object, PDF_NAME(SMask)); mask) {
        keep(mask);
    }
    if (m_bytesInMemory >= inMemory) {
        moveToFile();
    }
}

const uchar* PdfStreams::map(qint64 from, qint64 size)
{
#ifdef Q_OS_WIN
    // On Windows, a QFile maps the file as large as it was the first time
    m_views.push_back(std::make_unique<QFile>(m_file.fileName()));
    return m_views.back()->open(QIODevice::ReadOnly) ? m_views.back()->map(from, size) : nullptr;
#else
    return m_file.map(from, size);
#endif
}

void PdfStreams::moveToFile()
{
    QByteArray all;
    std::vector<std::pair<int, size_t>> parts;  // object, size
    fz_buffer* buffer = nullptr;
    fz_var(buffer);
    fz_try(m_ctx) {
        all.reserve(qsizetype(m_bytesInMemory));
        for (const int number : m_inMemory) {
            buffer = pdf_load_raw_stream_number(m_ctx, m_document, number);
            unsigned char* data = nullptr;
            const size_t size = fz_buffer_storage(m_ctx, buffer, &data);
            all.append(reinterpret_cast<const char*>(data), qsizetype(size));
            parts.push_back({number, size});
            fz_drop_buffer(m_ctx, buffer);
            buffer = nullptr;
        }
        m_inMemory.clear();
        m_bytesInMemory = 0;

        const bool written = (m_file.isOpen() || m_file.open()) && m_file.seek(m_fileSize)
            && m_file.write(all) == all.size() && m_file.flush();
        const uchar* place = written ? map(m_fileSize, all.size()) : nullptr;
        if (!place) {
            qWarning() << "[PdfStreams] The PDF stays in memory:" << m_file.errorString();
            m_useFile = false;
        } else {
            m_fileSize += all.size();
            ++moves;
            for (const auto& [number, size] : parts) {
                pdf_obj* object = pdf_new_indirect(m_ctx, m_document, number, 0);
                buffer = fz_new_buffer_from_shared_data(m_ctx, place, size);
                pdf_update_stream(m_ctx, m_document, object, buffer, 1);
                pdf_drop_obj(m_ctx, object);
                fz_drop_buffer(m_ctx, buffer);
                buffer = nullptr;
                place += size;
            }
        }
    }
    fz_always(m_ctx) {
        fz_drop_buffer(m_ctx, buffer);
    }
    fz_catch(m_ctx) {
        fz_rethrow(m_ctx);
    }
}

#endif // SPEEDYNOTE_MUPDF_EXPORT
