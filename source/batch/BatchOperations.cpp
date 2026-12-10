#include "BatchOperations.h"
#include "BundleDiscovery.h"

#include "../core/Document.h"
#include "../core/NotebookLibrary.h"
#include "../core/SandboxPdfOwnership.h"
#include "../sharing/NotebookExporter.h"
#include "../sharing/NotebookImporter.h"
#include "../pdf/MuPdfExporter.h"
#ifdef SPEEDYNOTE_MUPDF_EXPORT
#include "../pdf/MuPdfProvider.h"
#endif

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QImageWriter>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QDebug>
#include <QStandardPaths>

/**
 * @file BatchOperations.cpp
 * @brief Implementation of batch export/import operations.
 * 
 * @see BatchOperations.h for API documentation
 */

namespace BatchOps {

// =============================================================================
// Utility Functions
// =============================================================================

namespace {
const QRegularExpression invalidExportCharacters(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])"));
const QRegularExpression reservedExportName(QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|$))"),
                                          QRegularExpression::CaseInsensitiveOption);
}

bool isValidExportName(const QString& name)
{
    return !name.trimmed().isEmpty() && !name.endsWith('.') && name.size() <= 160
        && !invalidExportCharacters.match(name).hasMatch() && !reservedExportName.match(name).hasMatch();
}

QString defaultExportName(const QString& name)
{
    QString result = name.trimmed().left(150);
    result.replace(invalidExportCharacters, QStringLiteral("_"));
    while (result.endsWith('.')) result.chop(1);
    result = result.trimmed();
    if (reservedExportName.match(result).hasMatch()) result.prepend('_');
    return isValidExportName(result) ? result : QStringLiteral("Notebook");
}

QString namedExportPath(const QString& outputDir, const QString& name,
                        const QString& extension, bool autoRename)
{
    if (!isValidExportName(name) || outputDir.isEmpty()) return {};
    const QDir folder(outputDir);
    for (int i = 0; i <= 1000; ++i) {
        const QString suffix = i ? QStringLiteral(" (%1)").arg(i) : QString();
        const QString path = folder.absoluteFilePath(name + suffix + extension);
        const QFileInfo existing(path);
        if (!autoRename || (!existing.exists() && !existing.isSymLink())) return path;
    }
    return {};
}

QString generateOutputPath(const QString& inputPath, const QString& outputDir,
                           const QString& extension, bool autoRename)
{
    QString name = QFileInfo(inputPath).fileName();
    if (name.endsWith(QStringLiteral(".snb"), Qt::CaseInsensitive)) name.chop(4);
    return namedExportPath(outputDir, defaultExportName(name), extension, autoRename);
}

FileResult exportNotebookImages(Document* doc, const PdfExportOptions& options,
                                const QString& outputDir, const QString& name,
                                const QByteArray& format, std::atomic<bool>* cancelled)
{
    FileResult result;
    result.status = FileStatus::Error;
#ifdef SPEEDYNOTE_MUPDF_EXPORT
    if (!doc || doc->isEdgeless() || !isValidExportName(name)
        || (format != "png" && format != "jpg") || outputDir.isEmpty()) {
        result.message = QObject::tr("Image export requires a paged notebook, a valid name, and a PNG or JPG format.");
        return result;
    }
    const auto pages = MuPdfExporter::parsePageRange(options.pageRange, doc->pageCount());
    if (pages.isEmpty()) {
        result.message = QObject::tr("Invalid page range.");
        return result;
    }
    if (!QDir().mkpath(outputDir)) {
        result.message = QObject::tr("Cannot create output directory: %1").arg(outputDir);
        return result;
    }
    // Render the normal PDF export into a temporary PDF so page backgrounds,
    // imported PDFs, handwritten strokes, text, and objects use the same renderer.
    // Publish the image folder only when every image has been saved successfully.
    QTemporaryDir pdfTemp;
    QDir destination(outputDir);
    QTemporaryDir imageTemp(destination.absoluteFilePath(QStringLiteral(".speedynote-export-XXXXXX")));
    if (!pdfTemp.isValid() || !imageTemp.isValid()) {
        result.message = QObject::tr("Could not create temporary files for image export.");
        return result;
    }
    PdfExportOptions pdfOptions = options;
    pdfOptions.outputPath = QDir(pdfTemp.path()).filePath(QStringLiteral("pages.pdf"));
    pdfOptions.preserveMetadata = false;
    pdfOptions.preserveOutline = false;
    MuPdfExporter exporter;
    exporter.setDocument(doc);
    QObject::connect(&exporter, &MuPdfExporter::progressUpdated, &exporter, [&](int, int) {
        if (cancelled && cancelled->load()) exporter.cancel();
    });
    const auto pdf = exporter.exportPdf(pdfOptions);
    if (cancelled && cancelled->load()) {
        result.status = FileStatus::Skipped;
        result.message = QObject::tr("Cancelled");
        return result;
    }
    if (!pdf.success) {
        result.message = pdf.errorMessage;
        return result;
    }
    MuPdfProvider rendered(pdfOptions.outputPath);
    if (!rendered.isValid() || rendered.pageCount() != pages.size()) {
        result.message = QObject::tr("Could not read the rendered pages for image export.");
        return result;
    }
    // Only one raster is kept in memory at any time. The renderer also rejects
    // excessively large pages before allocating their image buffer.
    qint64 bytes = 0;
    for (int i = 0; i < pages.size(); ++i) {
        if (cancelled && cancelled->load()) {
            result.status = FileStatus::Skipped;
            result.message = QObject::tr("Cancelled");
            return result;
        }
        const int pageNumber = pages.at(i) + 1;
        const auto image = rendered.renderPageToImage(i, options.dpi);
        if (image.isNull()) {
            result.message = QObject::tr("Could not render page %1 as an image.").arg(pageNumber);
            return result;
        }
        const QString filename = QStringLiteral("%1-%2.%3").arg(name)
            .arg(pageNumber, 3, 10, QLatin1Char('0')).arg(QString::fromLatin1(format));
        const QString path = QDir(imageTemp.path()).filePath(filename);
        QImageWriter writer(path, format == "jpg" ? QByteArray("jpeg") : format);
        if (format == "jpg") writer.setQuality(92);
        if (!writer.write(image)) {
            result.message = QObject::tr("Could not write %1: %2").arg(filename, writer.errorString());
            return result;
        }
        bytes += QFileInfo(path).size();
    }
    const QString output = namedExportPath(outputDir, name, QString());
    if (output.isEmpty() || !destination.rename(imageTemp.path(), output)) {
        result.message = QObject::tr("Could not create the image output folder in %1.").arg(outputDir);
        return result;
    }
    imageTemp.setAutoRemove(false);
    result.status = FileStatus::Success;
    result.outputPath = output;
    result.outputSize = bytes;
    result.pagesProcessed = pages.size();
#else
    Q_UNUSED(doc); Q_UNUSED(options); Q_UNUSED(outputDir); Q_UNUSED(name); Q_UNUSED(format); Q_UNUSED(cancelled);
    result.message = QObject::tr("Image export is not available in this build.");
#endif
    return result;
}

bool isSingleFileOutput(const QString& outputPath, const QString& extension)
{
    if (outputPath.isEmpty()) {
        return false;
    }
    
    // Check if ends with the expected extension
    if (outputPath.endsWith(extension, Qt::CaseInsensitive)) {
        return true;
    }
    
    // Check if ends with directory separator
    if (outputPath.endsWith('/') || outputPath.endsWith('\\')) {
        return false;
    }
    
    // Check if it's an existing directory
    QFileInfo info(outputPath);
    if (info.exists() && info.isDir()) {
        return false;
    }
    
    // Default: assume directory (safer for batch operations)
    return false;
}

// =============================================================================
// SNBX Batch Export
// =============================================================================

BatchResult exportSnbxBatch(const QStringList& bundlePaths,
                            const ExportSnbxOptions& options,
                            ProgressCallback progress,
                            std::atomic<bool>* cancelled,
                            ResultCallback resultCb)
{
    BatchResult result;
    QElapsedTimer timer;
    timer.start();
    
    const int total = static_cast<int>(bundlePaths.size());
    
    // Validate inputs
    if (bundlePaths.isEmpty()) {
        result.elapsedMs = timer.elapsed();
        return result;
    }
    
    if (options.outputPath.isEmpty()) {
        // No output path - add error for all files
        for (const QString& bundlePath : bundlePaths) {
            FileResult fr;
            fr.inputPath = bundlePath;
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("No output path specified");
            result.results.append(fr);
            result.errorCount++;
        }
        result.elapsedMs = timer.elapsed();
        return result;
    }
    
    // Determine single-file vs batch mode
    bool singleFileMode = (bundlePaths.size() == 1) && 
                          options.outputNames.isEmpty() && isSingleFileOutput(options.outputPath, ".snbx");
    
    // For batch mode, ensure output directory exists
    QString outputDir;
    if (!singleFileMode) {
        outputDir = options.outputPath;
        QDir dir(outputDir);
        if (!dir.exists()) {
            if (!options.dryRun) {
                if (!dir.mkpath(".")) {
                    // Can't create output directory
                    for (const QString& bundlePath : bundlePaths) {
                        FileResult fr;
                        fr.inputPath = bundlePath;
                        fr.status = FileStatus::Error;
                        fr.message = QObject::tr("Failed to create output directory: %1").arg(outputDir);
                        result.results.append(fr);
                        result.errorCount++;
                    }
                    result.elapsedMs = timer.elapsed();
                    return result;
                }
            }
        }
    }
    
    // Helper: append result and notify caller via callback.
    // Returns false if caller requested early stop (e.g., fail-fast).
    bool stopped = false;
    auto emitResult = [&](int index, const FileResult& fr) {
        result.results.append(fr);
        if (resultCb && !resultCb(index + 1, total, fr)) {
            stopped = true;
        }
    };
    
    // Process each bundle
    for (int i = 0; i < total && !stopped; ++i) {
        const QString& bundlePath = bundlePaths.at(i);
        FileResult fr;
        fr.inputPath = bundlePath;
        
        // Check cancellation
        if (cancelled && cancelled->load()) {
            fr.status = FileStatus::Skipped;
            fr.message = QObject::tr("Cancelled");
            result.skippedCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Report progress
        if (progress) {
            progress(i + 1, total, bundlePath, QObject::tr("Exporting..."));
        }
        
        // Determine output path
        // When overwrite is false, auto-rename to avoid conflicts (e.g., "file (1).snbx")
        // When overwrite is true, use original filename and overwrite existing
        QString outputPath;
        if (singleFileMode) {
            outputPath = options.outputPath;
        } else {
            outputPath = options.outputNames.contains(bundlePath)
                ? namedExportPath(outputDir, options.outputNames.value(bundlePath), QStringLiteral(".snbx"), !options.overwrite)
                : generateOutputPath(bundlePath, outputDir, ".snbx", !options.overwrite);
        }
        fr.outputPath = outputPath;
        if (outputPath.isEmpty()) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("Could not find a unique export filename.");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Dry run - just report what would happen
        if (options.dryRun) {
            fr.status = FileStatus::Success;
            fr.message = QObject::tr("Would export to: %1").arg(outputPath);
            result.successCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Validate bundle
        if (!isValidBundle(bundlePath)) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("Not a valid SpeedyNote bundle");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Load document from bundle
        std::unique_ptr<Document> doc = Document::loadBundle(bundlePath);
        if (!doc) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("Failed to load document");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Plan B2: materialize imported PDF sources into bundled mini-PDFs before the
        // recursive zip so the exported .snbx is self-contained.
        if (doc->needsMaterialization()
            && !doc->saveBundle(bundlePath, /*finalize=*/true)) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("PDF sources could not be finalized");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Prepare export options
        NotebookExporter::ExportOptions exportOpts;
        exportOpts.destPath = outputPath;
        exportOpts.includePdf = options.includePdf;
        
        // Call NotebookExporter
        NotebookExporter::ExportResult exportResult = 
            NotebookExporter::exportPackage(doc.get(), exportOpts);
        
        if (exportResult.success) {
            fr.status = FileStatus::Success;
            fr.outputPath = exportResult.exportedPath;
            fr.outputSize = exportResult.fileSize;
            result.successCount++;
            result.totalOutputSize += exportResult.fileSize;
        } else {
            fr.status = FileStatus::Error;
            fr.message = exportResult.errorMessage;
            result.errorCount++;
        }
        
        emitResult(i, fr);
        
        // Document is automatically destroyed here (unique_ptr goes out of scope)
    }
    
    result.elapsedMs = timer.elapsed();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[BatchOps] exportSnbxBatch complete:"
             << result.successCount << "success,"
             << result.skippedCount << "skipped,"
             << result.errorCount << "errors,"
             << result.elapsedMs << "ms";
#endif
    
    return result;
}

// =============================================================================
// PDF Batch Export
// =============================================================================

BatchResult exportPdfBatch(const QStringList& bundlePaths,
                           const ExportPdfOptions& options,
                           ProgressCallback progress,
                           std::atomic<bool>* cancelled,
                           ResultCallback resultCb)
{
    BatchResult result;
    QElapsedTimer timer;
    timer.start();
    
    const int total = static_cast<int>(bundlePaths.size());
    
    // Validate inputs
    if (bundlePaths.isEmpty()) {
        result.elapsedMs = timer.elapsed();
        return result;
    }
    
    if (options.outputPath.isEmpty()) {
        // No output path - add error for all files
        for (const QString& bundlePath : bundlePaths) {
            FileResult fr;
            fr.inputPath = bundlePath;
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("No output path specified");
            result.results.append(fr);
            result.errorCount++;
        }
        result.elapsedMs = timer.elapsed();
        return result;
    }
    
    // Determine single-file vs batch mode
    bool singleFileMode = options.imageFormat.isEmpty() && (bundlePaths.size() == 1) &&
                          isSingleFileOutput(options.outputPath, ".pdf");
    
    // For batch mode, ensure output directory exists
    QString outputDir;
    if (!singleFileMode) {
        outputDir = options.outputPath;
        QDir dir(outputDir);
        if (!dir.exists()) {
            if (!options.dryRun) {
                if (!dir.mkpath(".")) {
                    // Can't create output directory
                    for (const QString& bundlePath : bundlePaths) {
                        FileResult fr;
                        fr.inputPath = bundlePath;
                        fr.status = FileStatus::Error;
                        fr.message = QObject::tr("Failed to create output directory: %1").arg(outputDir);
                        result.results.append(fr);
                        result.errorCount++;
                    }
                    result.elapsedMs = timer.elapsed();
                    return result;
                }
            }
        }
    }
    
    // Helper: append result and notify caller via callback.
    // Returns false if caller requested early stop (e.g., fail-fast).
    bool stopped = false;
    auto emitResult = [&](int index, const FileResult& fr) {
        result.results.append(fr);
        if (resultCb && !resultCb(index + 1, total, fr)) {
            stopped = true;
        }
    };
    
    // Process each bundle
    for (int i = 0; i < total && !stopped; ++i) {
        const QString& bundlePath = bundlePaths.at(i);
        FileResult fr;
        fr.inputPath = bundlePath;
        
        // Check cancellation
        if (cancelled && cancelled->load()) {
            fr.status = FileStatus::Skipped;
            fr.message = QObject::tr("Cancelled");
            result.skippedCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Report progress
        if (progress) {
            progress(i + 1, total, bundlePath, options.imageFormat.isEmpty()
                ? QObject::tr("Exporting to PDF...") : QObject::tr("Exporting images..."));
        }
        
        // Determine output path
        // When overwrite is false, auto-rename to avoid conflicts (e.g., "file (1).pdf")
        // When overwrite is true, use original filename and overwrite existing
        QString outputPath;
        if (singleFileMode) {
            outputPath = options.outputPath;
        } else {
            outputPath = options.outputNames.contains(bundlePath)
                ? namedExportPath(outputDir, options.outputNames.value(bundlePath),
                                  options.imageFormat.isEmpty() ? QStringLiteral(".pdf") : QString(), !options.overwrite)
                : generateOutputPath(bundlePath, outputDir, options.imageFormat.isEmpty() ? QStringLiteral(".pdf") : QString(), !options.overwrite);
        }
        fr.outputPath = outputPath;
        if (outputPath.isEmpty()) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("Could not find a unique export filename.");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Validate bundle before loading
        if (!isValidBundle(bundlePath)) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("Not a valid SpeedyNote bundle");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Load document from bundle
        std::unique_ptr<Document> doc = Document::loadBundle(bundlePath);
        if (!doc) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("Failed to load document");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Check if edgeless - PDF export not supported for edgeless notebooks
        if (doc->isEdgeless()) {
            fr.status = FileStatus::Skipped;
            fr.message = QObject::tr("Edgeless notebooks cannot be exported to PDF");
            result.skippedCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Dry run - just report what would happen
        if (options.dryRun) {
            fr.status = FileStatus::Success;
            fr.message = QObject::tr("Would export to: %1").arg(outputPath);
            fr.pagesProcessed = doc->pageCount();
            result.successCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Release the PdfProvider before exporting. loadBundle() eagerly creates
        // a MuPdfProvider (with its own fz_context) for PDF-attached documents.
        // MuPdfExporter opens the PDF independently, so having two MuPDF contexts
        // simultaneously is unnecessary and causes failures in the Flatpak shared
        // library build. The exporter only needs the document metadata and pdfPath().
        doc->unloadPdf();
        
        // Create MuPdfExporter and configure options
        MuPdfExporter exporter;
        exporter.setDocument(doc.get());
        
        PdfExportOptions pdfOpts;
        pdfOpts.outputPath = outputPath;
        pdfOpts.dpi = options.dpi;
        pdfOpts.pageRange = options.pageRange;
        pdfOpts.preserveMetadata = options.preserveMetadata;
        pdfOpts.preserveOutline = options.preserveOutline;
        pdfOpts.annotationsOnly = options.annotationsOnly;
        pdfOpts.darkModeBackground = options.darkModeBackground;
        pdfOpts.darkenStrokes = options.darkenStrokes;
        pdfOpts.skipImageMasking = options.skipImageMasking;
        
        if (!options.imageFormat.isEmpty()) {
            fr = exportNotebookImages(doc.get(), pdfOpts, outputDir,
                options.outputNames.value(bundlePath, defaultExportName(doc->name)), options.imageFormat, cancelled);
            fr.inputPath = bundlePath;
            if (fr.status == FileStatus::Success) {
                result.successCount++;
                result.totalOutputSize += fr.outputSize;
            } else if (fr.status == FileStatus::Skipped) {
                result.skippedCount++;
            } else {
                result.errorCount++;
            }
            emitResult(i, fr);
            continue;
        }

        // Perform export
        PdfExportResult exportResult = exporter.exportPdf(pdfOpts);
        
        if (exportResult.success) {
            fr.status = FileStatus::Success;
            fr.outputSize = exportResult.fileSizeBytes;
            fr.pagesProcessed = exportResult.pagesExported;
            result.successCount++;
            result.totalOutputSize += exportResult.fileSizeBytes;
        } else {
            fr.status = FileStatus::Error;
            fr.message = exportResult.errorMessage;
            result.errorCount++;
        }
        
        emitResult(i, fr);
        
        // Document is automatically destroyed here (unique_ptr goes out of scope)
    }
    
    result.elapsedMs = timer.elapsed();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[BatchOps] exportPdfBatch complete:"
             << result.successCount << "success,"
             << result.skippedCount << "skipped,"
             << result.errorCount << "errors,"
             << result.elapsedMs << "ms";
#endif
    
    return result;
}

// =============================================================================
// SNBX Batch Import
// =============================================================================

/**
 * @brief Derive expected bundle name from .snbx filename.
 * 
 * Converts "MyNote.snbx" → "MyNote.snb"
 * If input doesn't end with .snbx, appends .snb
 */
static QString deriveExpectedBundleName(const QString& snbxPath)
{
    QFileInfo info(snbxPath);
    QString baseName = info.completeBaseName();  // "MyNote" from "MyNote.snbx"
    
    // Ensure .snb extension
    if (!baseName.endsWith(".snb", Qt::CaseInsensitive)) {
        baseName += ".snb";
    }
    
    return baseName;
}

/**
 * @brief Ensure a bundle path has .snb extension, renaming if necessary.
 * @param bundlePath Path to the bundle directory
 * @return New path if renamed, original path if already correct, empty if rename failed
 */
static QString ensureSnbExtension(const QString& bundlePath)
{
    if (bundlePath.endsWith(".snb", Qt::CaseInsensitive)) {
        return bundlePath;  // Already has correct extension
    }
    
    // Need to rename
    QString newPath = bundlePath + ".snb";
    
    // Check if target already exists
    if (QDir(newPath).exists()) {
        // Find a unique name
        int counter = 1;
        while (QDir(newPath).exists()) {
            newPath = bundlePath + QString(" (%1).snb").arg(counter++);
        }
    }
    
    QDir dir;
    if (dir.rename(bundlePath, newPath)) {
        return newPath;
    }
    
    return QString();  // Rename failed
}

BatchResult importSnbxBatch(const QStringList& snbxPaths,
                            const ImportOptions& options,
                            ProgressCallback progress,
                            std::atomic<bool>* cancelled,
                            ResultCallback resultCb)
{
    BatchResult result;
    QElapsedTimer timer;
    timer.start();
    
    const int total = static_cast<int>(snbxPaths.size());
    
    // Validate inputs
    if (snbxPaths.isEmpty()) {
        result.elapsedMs = timer.elapsed();
        return result;
    }
    
    if (options.destDir.isEmpty()) {
        // No destination directory - add error for all files
        for (const QString& snbxPath : snbxPaths) {
            FileResult fr;
            fr.inputPath = snbxPath;
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("No destination directory specified");
            result.results.append(fr);
            result.errorCount++;
        }
        result.elapsedMs = timer.elapsed();
        return result;
    }
    
    // Ensure destination directory exists
    QDir destDir(options.destDir);
    if (!destDir.exists()) {
        if (!options.dryRun) {
            if (!destDir.mkpath(".")) {
                // Can't create destination directory
                for (const QString& snbxPath : snbxPaths) {
                    FileResult fr;
                    fr.inputPath = snbxPath;
                    fr.status = FileStatus::Error;
                    fr.message = QObject::tr("Failed to create destination directory: %1").arg(options.destDir);
                    result.results.append(fr);
                    result.errorCount++;
                }
                result.elapsedMs = timer.elapsed();
                return result;
            }
        }
    }
    
    // Helper: append result and notify caller via callback.
    // Returns false if caller requested early stop (e.g., fail-fast).
    bool stopped = false;
    auto emitResult = [&](int index, const FileResult& fr) {
        result.results.append(fr);
        if (resultCb && !resultCb(index + 1, total, fr)) {
            stopped = true;
        }
    };
    
    // Process each .snbx file
    for (int i = 0; i < total && !stopped; ++i) {
        const QString& snbxPath = snbxPaths.at(i);
        FileResult fr;
        fr.inputPath = snbxPath;
        
        // Check cancellation
        if (cancelled && cancelled->load()) {
            fr.status = FileStatus::Skipped;
            fr.message = QObject::tr("Cancelled");
            result.skippedCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Report progress
        if (progress) {
            progress(i + 1, total, snbxPath, QObject::tr("Importing..."));
        }
        
        // Check if input file exists
        if (!QFile::exists(snbxPath)) {
            fr.status = FileStatus::Error;
            fr.message = QObject::tr("File not found");
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Derive expected output path for dry-run and overwrite check
        // Note: NotebookImporter handles auto-rename internally, so we just estimate here
        QString expectedBundleName = deriveExpectedBundleName(snbxPath);
        QString expectedOutputPath = options.destDir;
        if (!expectedOutputPath.endsWith('/') && !expectedOutputPath.endsWith('\\')) {
            expectedOutputPath += '/';
        }
        expectedOutputPath += expectedBundleName;
        fr.outputPath = expectedOutputPath;
        
        // Dry run - just report what would happen
        if (options.dryRun) {
            fr.status = FileStatus::Success;
            fr.message = QObject::tr("Would import to: %1").arg(expectedOutputPath);
            result.successCount++;
            emitResult(i, fr);
            continue;
        }
        
        // If overwrite is enabled and target exists, remove it first
        // When overwrite is false, NotebookImporter handles auto-rename internally
        //
        // The PDFs the overwritten notebook was using do not live inside the bundle,
        // so removing the directory does not account for them: a picked PDF was copied
        // into app storage, and a packaged one was extracted into the embedded/ folder
        // this destination shares with its neighbours. Note them here, while the
        // manifest naming them still exists, and settle up once the replacement has
        // landed -- re-importing the same package usually reuses the same embedded
        // file, and deciding earlier would delete the file the new notebook wants.
        QStringList pdfsOfOverwritten;
        if (QDir(expectedOutputPath).exists() && options.overwrite) {
            pdfsOfOverwritten = SandboxPdfOwnership::ownedPdfPathsForBundle(
                expectedOutputPath,
                QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));

            // The replacement gets a new document id, which is what the thumbnail
            // cache is keyed by, so the old thumbnail would never be looked at again.
            NotebookLibrary::instance()->invalidateThumbnail(expectedOutputPath);

            QDir existingDir(expectedOutputPath);
            if (!existingDir.removeRecursively()) {
                fr.status = FileStatus::Error;
                fr.message = QObject::tr("Failed to remove existing notebook for overwrite");
                result.errorCount++;
                emitResult(i, fr);
                continue;
            }
        }

        // Called on every route out of this iteration once the bundle is gone. A
        // failed import is not a reason to keep the files: the notebook that referred
        // to them has already been removed either way.
        const auto reclaimPdfsOfOverwritten = [&]() {
            if (pdfsOfOverwritten.isEmpty()) {
                return;
            }
            const QString appData =
                QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            // Everyone who might still want them: the library, whatever else sits in
            // this destination, and the app's own notebooks folder on the platforms
            // where imports land there.
            QStringList holders;
            const QList<NotebookInfo> tracked = NotebookLibrary::instance()->recentNotebooks();
            for (const NotebookInfo& notebook : tracked) {
                holders << notebook.bundlePath;
            }
            holders << SandboxPdfOwnership::bundlesInDirectories(
                {options.destDir, appData + QStringLiteral("/notebooks")});

            const QStringList orphans =
                SandboxPdfOwnership::unreferencedPdfPaths(pdfsOfOverwritten, holders, appData);
            for (const QString& orphan : orphans) {
                if (QFile::exists(orphan) && QFile::remove(orphan)) {
                    qInfo() << "[BatchOps] reclaimed PDF of overwritten notebook" << orphan;
                }
            }
        };
        
        // Call NotebookImporter
        NotebookImporter::ImportResult importResult = 
            NotebookImporter::importPackage(snbxPath, options.destDir);
        
        if (!importResult.success) {
            reclaimPdfsOfOverwritten();
            fr.status = FileStatus::Error;
            fr.message = importResult.errorMessage;
            result.errorCount++;
            emitResult(i, fr);
            continue;
        }
        
        // Ensure .snb extension on imported bundle
        QString finalPath = importResult.extractedSnbPath;
        if (!finalPath.endsWith(".snb", Qt::CaseInsensitive)) {
            QString renamedPath = ensureSnbExtension(finalPath);
            if (renamedPath.isEmpty()) {
                // Rename failed, but import succeeded - add a note
                fr.message = QObject::tr("Imported but could not add .snb extension");
            } else {
                finalPath = renamedPath;
            }
        }
        
        // Calculate output size (bundle directory size)
        qint64 bundleSize = 0;
        QDirIterator it(finalPath, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            bundleSize += it.fileInfo().size();
        }
        
        // Register in NotebookLibrary if requested
        if (options.addToLibrary) {
            NotebookLibrary::instance()->addToRecent(finalPath);
        }

        // Now that the replacement is on disk and can speak for the files it kept.
        reclaimPdfsOfOverwritten();
        
        fr.status = FileStatus::Success;
        fr.outputPath = finalPath;
        fr.outputSize = bundleSize;
        result.successCount++;
        result.totalOutputSize += bundleSize;
        
        emitResult(i, fr);
    }
    
    result.elapsedMs = timer.elapsed();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[BatchOps] importSnbxBatch complete:"
             << result.successCount << "success,"
             << result.skippedCount << "skipped,"
             << result.errorCount << "errors,"
             << result.elapsedMs << "ms";
#endif
    
    return result;
}

} // namespace BatchOps
