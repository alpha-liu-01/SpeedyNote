#pragma once

// ============================================================================
// PdfStreams - the contents of a PDF that is being made, kept out of memory
// ============================================================================
// MuPDF has all of a new PDF in memory until it is saved. For a large canvas
// that is a lot. Streams that go through here are compressed at once, and when
// there are enough of them they are moved to a file that is mapped into memory:
// the system can take those pages away whenever it needs the space.
//
// If the file can't be written, they stay in memory.
// ============================================================================

#include <QByteArray>
#include <QString>
#include <QTemporaryFile>

#include <memory>
#include <vector>

struct fz_context;
struct pdf_document;
struct pdf_obj;

class PdfStreams {
public:
    /**
     * @param document Has to be dropped before this object.
     * @param outputPath The file goes beside it: there has to be room for the PDF
     *        anyway, while a folder for temporary files may well be in memory.
     */
    PdfStreams(fz_context* ctx, pdf_document* document, const QString& outputPath);

    // Both throw as MuPDF does.
    /// Make @p content the stream of @p object, an indirect dictionary.
    void set(pdf_obj* object, const QByteArray& content);
    /// Look after a stream that MuPDF made, such as an image.
    void keep(pdf_obj* object);

    /// How much is kept before it goes to the file. For tests to change.
    static inline size_t inMemory = 16 << 20;
    static inline int moves = 0;  ///< How often that happened

private:
    Q_DISABLE_COPY_MOVE(PdfStreams)
    void moveToFile();
    const uchar* map(qint64 from, qint64 size);

    fz_context* const m_ctx;
    pdf_document* const m_document;
    QTemporaryFile m_file;
#ifdef Q_OS_WIN
    std::vector<std::unique_ptr<QFile>> m_views;  ///< See map()
#endif
    qint64 m_fileSize = 0;
    bool m_useFile = true;
    std::vector<int> m_inMemory;  ///< Object numbers
    size_t m_bytesInMemory = 0;
};
