#include "NotebookExporter.h"
#include "../core/BundleSave.h"
#include "../core/Document.h"
#include "../core/NotebookFile.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>

// miniz - cross-platform ZIP library (MIT license)
#include "miniz.h"

// ============================================================================
// NotebookExporter Implementation
// ============================================================================

/// The file of the main PDF, also if it was found only next to the notebook.
/// Nothing if there is none, or if what is left of it is in the notebook itself.
static QString mainPdf(Document* doc)
{
    if (doc->pdfPath().isEmpty() || QFileInfo::exists(doc->pdfPath())) {
        return doc->pdfPath();
    }
    const QString found = doc->pdfPathForSource(QString());
    return QDir::cleanPath(found).startsWith(QDir::cleanPath(QFileInfo(doc->bundlePath()).absoluteFilePath()) + QLatin1Char('/'))
        ? QString() : found;
}

NotebookExporter::ExportResult NotebookExporter::exportPackage(
    Document* doc, 
    const ExportOptions& options)
{
    ExportResult result;
    
    // Validate inputs
    if (!doc) {
        result.errorMessage = QObject::tr("No document to export");
        return result;
    }
    
    if (options.destPath.isEmpty()) {
        result.errorMessage = QObject::tr("No destination path specified");
        return result;
    }
    
    QString bundlePath = doc->bundlePath();
    if (bundlePath.isEmpty()) {
        result.errorMessage = QObject::tr("Document must be saved before exporting");
        return result;
    }
    
    QDir bundleDir(bundlePath);
    if (!bundleDir.exists()) {
        result.errorMessage = QObject::tr("Document bundle not found: %1").arg(bundlePath);
        return result;
    }
    
    // Get the notebook name from the bundle folder name
    QString notebookName = bundleDir.dirName();
    if (!notebookName.endsWith(".snb")) {
        notebookName += ".snb";
    }
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "NotebookExporter: Exporting" << notebookName 
             << "to" << options.destPath
             << "(includePdf:" << options.includePdf << ")";
    #endif
    // Half of a save would be in the package
    if (!BundleSave::finish(bundlePath)) {
        result.errorMessage = QObject::tr("The last save of this notebook could not be completed. "
                                          "Another program may be using its files.");
        return result;
    }
    
    // Pages of other PDFs belong in the package. Where they can't be put into the
    // notebook itself (it is only read, not upgraded or changed), a copy takes them.
    // (The copy for 1.x stays one that 1.x can open.)
    if (doc->needsMaterialization() && doc->readOnly() != Document::ReadOnly::NewerVersion
        && doc->readOnly() != Document::ReadOnly::OldCopy) {
        QTemporaryDir folder;
        const QString copyPath = folder.filePath(QFileInfo(bundlePath).fileName());
        std::unique_ptr<Document> copy = Document::loadBundle(bundlePath);
        if (copy) {
            copy->setTemporary(true);
        }
        if (!folder.isValid() || !copy || !copy->saveBundle(copyPath, /*finalize=*/true)) {
            result.errorMessage = QObject::tr("PDF sources could not be finalized");
            return result;
        }
        return exportPackage(copy.get(), options);
    }
    
    // Create parent directory for destination if needed
    QFileInfo destInfo(options.destPath);
    QDir destDir = destInfo.absoluteDir();
    if (!destDir.exists() && !destDir.mkpath(".")) {
        result.errorMessage = QObject::tr("Failed to create destination directory: %1")
                                .arg(destDir.absolutePath());
        return result;
    }
    
    // Remove existing file if present
    if (QFile::exists(options.destPath)) {
        if (!QFile::remove(options.destPath)) {
            result.errorMessage = QObject::tr("Failed to remove existing file: %1")
                                    .arg(options.destPath);
            return result;
        }
    }
    
    // Initialize miniz ZIP writer
    mz_zip_archive zipArchive;
    memset(&zipArchive, 0, sizeof(zipArchive));
    
    QByteArray destPathUtf8 = options.destPath.toUtf8();
    if (!mz_zip_writer_init_file(&zipArchive, destPathUtf8.constData(), 0)) {
        result.errorMessage = QObject::tr("Failed to create ZIP file: %1")
                                .arg(options.destPath);
        return result;
    }
    
    // Helper lambda to clean up on error
    auto cleanupOnError = [&]() {
        mz_zip_writer_end(&zipArchive);
        QFile::remove(options.destPath);
    };
    
    // ===== Step 1: Add all files from the .snb bundle =====
    
    // Iterate through all files in the bundle
    QDirIterator it(bundlePath, QDir::Files | QDir::NoDotAndDotDot, 
                    QDirIterator::Subdirectories);
    
    const QString mainFileName = NotebookFile::currentName(bundlePath);
    const QString pdfPath = options.includePdf ? mainPdf(doc) : QString();
    
    qint64 all = pdfPath.isEmpty() ? 0 : QFileInfo(pdfPath).size(), done = 0;
    if (options.progress) {
        for (QDirIterator file(bundlePath, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories); file.hasNext();) {
            file.next();
            all += file.fileInfo().size();
        }
    }
    const auto goesOn = [&] {
        if (!options.progress || options.progress(qreal(done) / qreal(qMax(all, qint64(1))))) {
            return true;
        }
        result.errorMessage = QObject::tr("Cancelled");
        cleanupOnError();
        return false;
    };

    while (it.hasNext()) {
        QString filePath = it.next();
        if (!goesOn()) {
            return result;
        }
        done += it.fileInfo().size();
        QString relativePath = bundleDir.relativeFilePath(filePath);
        if (relativePath.startsWith(QLatin1String(BundleSave::kFolder) + QLatin1Char('/'))
            || relativePath.startsWith(QLatin1String(Document::kUnsavedFolder) + QLatin1Char('/'))) {
            continue;  // not part of the notebook
        }
        QString zipEntryPath = notebookName + "/" + relativePath;
        QByteArray zipEntryPathUtf8 = zipEntryPath.toUtf8();
        
        // The main file has to lead to the embedded PDF
        if (relativePath == mainFileName && !pdfPath.isEmpty()) {
            QFile jsonFile(filePath);
            const QJsonDocument jsonDoc = jsonFile.open(QIODevice::ReadOnly)
                ? QJsonDocument::fromJson(jsonFile.readAll()) : QJsonDocument();
            if (!jsonDoc.isObject()) {
                result.errorMessage = QObject::tr("The notebook's main file cannot be read: %1").arg(filePath);
                cleanupOnError();
                return result;
            }
            
            QJsonObject root = jsonDoc.object();
            NotebookFile::setMainPdf(root, mainFileName == QLatin1String(NotebookFile::kOldName),
                                     "../embedded/" + QFileInfo(pdfPath).fileName(), QString());
            const QByteArray modifiedJson = NotebookFile::toData(root);
            
            if (!mz_zip_writer_add_mem(&zipArchive, zipEntryPathUtf8.constData(),
                                        modifiedJson.constData(), modifiedJson.size(),
                                        MZ_BEST_COMPRESSION)) {
                result.errorMessage = QObject::tr("Failed to add the notebook's main file to the archive");
                cleanupOnError();
                return result;
            }
        } else {
            // Regular file - add directly
            QFile file(filePath);
            if (!file.open(QIODevice::ReadOnly)) {
                qWarning() << "NotebookExporter: Failed to read file:" << filePath;
                continue; // Skip this file but continue
            }
            
            QByteArray fileContent = file.readAll();
            file.close();
            
            if (!mz_zip_writer_add_mem(&zipArchive, zipEntryPathUtf8.constData(),
                                        fileContent.constData(), fileContent.size(),
                                        MZ_BEST_COMPRESSION)) {
                qWarning() << "NotebookExporter: Failed to add file to archive:" << filePath;
                // Continue - not fatal for non-essential files
            }
        }
    }
    
    // ===== Step 2: Add embedded PDF if requested =====
    
    if (!goesOn()) {
        return result;
    }
    if (!pdfPath.isEmpty()) {
        if (QFile::exists(pdfPath)) {
            QFile pdfFile(pdfPath);
            if (pdfFile.open(QIODevice::ReadOnly)) {
                QString pdfZipPath = "embedded/" + QFileInfo(pdfPath).fileName();
                QByteArray pdfZipPathUtf8 = pdfZipPath.toUtf8();
                QByteArray pdfContent = pdfFile.readAll();
                pdfFile.close();
                
                // PDFs are already compressed, so use no compression for them
                if (!mz_zip_writer_add_mem(&zipArchive, pdfZipPathUtf8.constData(),
                                            pdfContent.constData(), pdfContent.size(),
                                            MZ_NO_COMPRESSION)) {
                    qWarning() << "NotebookExporter: Failed to add PDF to archive:" << pdfPath;
                    // Continue without PDF - not a fatal error
                }
                #ifdef SPEEDYNOTE_DEBUG
                else {
                    qDebug() << "NotebookExporter: Added embedded PDF:" << pdfZipPath
                             << "(" << pdfContent.size() << "bytes)";
                }
                #endif
            } else {
                qWarning() << "NotebookExporter: Failed to read PDF for embedding:" << pdfPath;
                // Continue without PDF - not a fatal error
            }
        } else {
            qWarning() << "NotebookExporter: PDF file not found for embedding:" << pdfPath;
            // Continue without PDF - not a fatal error
        }
    }
    
    // Finalize and close the ZIP archive
    if (!mz_zip_writer_finalize_archive(&zipArchive)) {
        result.errorMessage = QObject::tr("Failed to finalize ZIP archive");
        cleanupOnError();
        return result;
    }
    
    mz_zip_writer_end(&zipArchive);
    
    // Verify the export
    QFileInfo exportedFile(options.destPath);
    if (!exportedFile.exists()) {
        result.errorMessage = QObject::tr("Export failed - file was not created");
        return result;
    }
    
    // Success!
    result.success = true;
    result.exportedPath = options.destPath;
    result.fileSize = exportedFile.size();
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "NotebookExporter: Export successful!" 
             << "Size:" << result.fileSize << "bytes"
             << "Path:" << result.exportedPath;
    #endif
    return result;
}

qint64 NotebookExporter::estimatePdfSize(Document* doc)
{
    if (!doc) {
        return 0;
    }
    
    QString pdfPath = mainPdf(doc);
    if (pdfPath.isEmpty()) {
        return 0;
    }
    
    QFileInfo pdfInfo(pdfPath);
    if (!pdfInfo.exists()) {
        return 0;
    }
    
    return pdfInfo.size();
}

