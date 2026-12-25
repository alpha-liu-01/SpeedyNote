#include "NotebookImporter.h"

#include "../core/Document.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookLibrary.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

// miniz - cross-platform ZIP library (MIT license)
#include "miniz.h"

// ============================================================================
// NotebookImporter Implementation
// ============================================================================

static bool staysInside(const QString& entryName)
{
    const QStringList parts = QString(entryName).replace(QLatin1Char('\\'), QLatin1Char('/')).split(QLatin1Char('/'));
    return !parts.contains(QStringLiteral(".."));
}

NotebookImporter::ImportResult NotebookImporter::importPackage(
    const QString& snbxPath, 
    const QString& destDir)
{
    ImportResult result;
    
    // Validate inputs
    if (snbxPath.isEmpty()) {
        result.errorMessage = QObject::tr("No package file specified");
        return result;
    }
    
    if (!QFile::exists(snbxPath)) {
        result.errorMessage = QObject::tr("Package file not found: %1").arg(snbxPath);
        return result;
    }
    
    if (destDir.isEmpty()) {
        result.errorMessage = QObject::tr("No destination directory specified");
        return result;
    }
    
    // Create destination directory if it doesn't exist
    QDir destDirObj(destDir);
    if (!destDirObj.exists() && !destDirObj.mkpath(".")) {
        result.errorMessage = QObject::tr("Failed to create destination directory: %1").arg(destDir);
        return result;
    }
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "NotebookImporter: Importing" << snbxPath << "to" << destDir;
    #endif
    
    // Open the ZIP archive
    mz_zip_archive zipArchive;
    memset(&zipArchive, 0, sizeof(zipArchive));
    
    QByteArray snbxPathUtf8 = snbxPath.toUtf8();
    if (!mz_zip_reader_init_file(&zipArchive, snbxPathUtf8.constData(), 0)) {
        result.errorMessage = QObject::tr("Failed to open package file: %1").arg(snbxPath);
        return result;
    }
    
    // Helper lambda to clean up on error
    auto cleanup = [&]() {
        mz_zip_reader_end(&zipArchive);
    };
    
    // Find the .snb folder name inside the ZIP
    // Expected structure: NotebookName.snb/notebook.json, NotebookName.snb/pages/, etc.
    QString snbFolderName;
    int numFiles = static_cast<int>(mz_zip_reader_get_num_files(&zipArchive));
    
    for (int i = 0; i < numFiles; i++) {
        mz_zip_archive_file_stat fileStat;
        if (!mz_zip_reader_file_stat(&zipArchive, i, &fileStat)) {
            continue;
        }
        
        QString entryName = QString::fromUtf8(fileStat.m_filename);
        
        // Look for a .snb folder (ends with .snb/)
        if (entryName.contains(".snb/") && staysInside(entryName)) {
            qsizetype snbIndex = entryName.indexOf(".snb/");
            snbFolderName = entryName.left(snbIndex + 4);  // Include ".snb"
            break;
        }
    }
    
    if (snbFolderName.isEmpty()) {
        result.errorMessage = QObject::tr("Invalid package: no .snb folder found");
        cleanup();
        return result;
    }
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "NotebookImporter: Found notebook folder:" << snbFolderName;
    #endif
    
    // Resolve name conflicts (auto-rename if necessary)
    QString finalSnbName = resolveNameConflict(snbFolderName, destDir);
    QString extractedSnbPath = destDir + "/" + finalSnbName;
    
    #ifdef SPEEDYNOTE_DEBUG
    if (finalSnbName != snbFolderName) {
        qDebug() << "NotebookImporter: Renamed to avoid conflict:" << finalSnbName;
    }
    #endif
    
    // Create the .snb folder
    QDir snbDir(extractedSnbPath);
    if (!snbDir.mkpath(".")) {
        result.errorMessage = QObject::tr("Failed to create notebook folder: %1").arg(extractedSnbPath);
        cleanup();
        return result;
    }
    
    // Track if we find an embedded PDF
    QString embeddedPdfPath;
    
    // Compute per-notebook embedded folder to avoid PDF name collisions
    // e.g., "MyNotebook.snb" -> "embedded/MyNotebook_..."
    // We use "embedded/" as the top-level folder but include the notebook name
    QString embeddedFolderPath = destDir + "/embedded";
    
    // Extract all files
    for (int i = 0; i < numFiles; i++) {
        mz_zip_archive_file_stat fileStat;
        if (!mz_zip_reader_file_stat(&zipArchive, i, &fileStat)) {
            qWarning() << "NotebookImporter: Failed to get file stat for index" << i;
            continue;
        }
        
        QString entryName = QString::fromUtf8(fileStat.m_filename);
        
        // A package may come from anyone. Nothing in it may leave the notebook's folder.
        if (!staysInside(entryName)) {
            qWarning() << "NotebookImporter: Skipping entry with an unsafe name:" << entryName;
            continue;
        }
        
        // Skip directory entries
        if (fileStat.m_is_directory) {
            continue;
        }
        
        // Determine where to extract this file
        QString extractPath;
        
        if (entryName.startsWith(snbFolderName + "/") || entryName.startsWith(snbFolderName)) {
            // File inside the .snb folder
            QString relativePath = entryName.mid(snbFolderName.length());
            if (relativePath.startsWith("/")) {
                relativePath = relativePath.mid(1);
            }
            
            if (relativePath.isEmpty()) {
                continue;  // Skip the folder entry itself
            }
            
            extractPath = extractedSnbPath + "/" + relativePath;
        } else if (entryName.startsWith("embedded/")) {
            // Embedded PDF or other file
            // Extract to per-notebook folder: destDir/embedded/NotebookName_filename.pdf
            // This avoids collision when two packages have PDFs with the same filename
            QString embeddedFileName = entryName.mid(9);  // Remove "embedded/"
            
            // Create unique name: NotebookName_originalFileName.pdf
            QString notebookBaseName = finalSnbName;
            if (notebookBaseName.endsWith(".snb", Qt::CaseInsensitive)) {
                notebookBaseName = notebookBaseName.left(notebookBaseName.length() - 4);
            }
            QString uniqueFileName = notebookBaseName + "_" + embeddedFileName;
            
            extractPath = embeddedFolderPath + "/" + uniqueFileName;
            
            // Track PDF path
            if (entryName.endsWith(".pdf", Qt::CaseInsensitive)) {
                embeddedPdfPath = extractPath;
            }
        } else {
            // Unknown file - skip
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "NotebookImporter: Skipping unknown entry:" << entryName;
            #endif
            continue;
        }
        
        // Create parent directory for the file
        QFileInfo extractInfo(extractPath);
        QDir extractDir = extractInfo.absoluteDir();
        if (!extractDir.exists() && !extractDir.mkpath(".")) {
            qWarning() << "NotebookImporter: Failed to create directory:" << extractDir.absolutePath();
            continue;
        }
        
        // Extract the file
        size_t uncompressedSize = static_cast<size_t>(fileStat.m_uncomp_size);
        
        // Allocate buffer for file contents
        void* fileData = malloc(uncompressedSize);
        if (!fileData) {
            qWarning() << "NotebookImporter: Failed to allocate memory for:" << entryName;
            continue;
        }
        
        if (!mz_zip_reader_extract_to_mem(&zipArchive, i, fileData, uncompressedSize, 0)) {
            qWarning() << "NotebookImporter: Failed to extract:" << entryName;
            free(fileData);
            continue;
        }
        
        // Write to file
        QFile outFile(extractPath);
        if (!outFile.open(QIODevice::WriteOnly)) {
            qWarning() << "NotebookImporter: Failed to write:" << extractPath;
            free(fileData);
            continue;
        }
        
        outFile.write(static_cast<const char*>(fileData), static_cast<qint64>(uncompressedSize));
        outFile.close();
        free(fileData);
        
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "NotebookImporter: Extracted:" << extractPath;
        #endif
    }
    
    // Close the ZIP archive
    mz_zip_reader_end(&zipArchive);
    
    const NotebookFile::Contents contents = NotebookFile::read(extractedSnbPath);
    if (!contents.ok()) {
        // Extraction failed - clean up .snb folder
        QDir(extractedSnbPath).removeRecursively();
        
        // Also clean up embedded PDF if extracted
        if (!embeddedPdfPath.isEmpty()) {
            QFile::remove(embeddedPdfPath);
        }
        
        // Try to remove embedded/ folder if empty (only clean up what we created)
        QDir embeddedDir(embeddedFolderPath);
        if (embeddedDir.exists()) {
            // Remove only if empty (other notebooks may have files there)
            embeddedDir.rmdir(".");  // Only succeeds if empty
        }
        
        result.errorMessage = contents.error;
        return result;
    }
    
    // The PDF got another name here, so that it doesn't collide with others
    const QString manifestPath = NotebookFile::currentPath(extractedSnbPath);
    if (!embeddedPdfPath.isEmpty()) {
        QFile manifestFile(manifestPath);
        QJsonObject root;
        if (manifestFile.open(QIODevice::ReadOnly)) {
            root = QJsonDocument::fromJson(manifestFile.readAll()).object();
            manifestFile.close();
        }
        NotebookFile::setMainPdf(root, contents.old, QDir(extractedSnbPath).relativeFilePath(embeddedPdfPath),
                                 embeddedPdfPath);
        const QByteArray data = NotebookFile::toData(root);
        if (!manifestFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
            || manifestFile.write(data) != data.size()) {
            qWarning() << "NotebookImporter: Failed to write the path of the PDF to" << manifestPath;
        }
        manifestFile.close();
    }
    
    // All files are new now. Pages that the list does not mention are not: only
    // files newer than the list are taken for the result of a crash.
    {
        QFile manifestFile(manifestPath);
        if (!manifestFile.open(QIODevice::ReadWrite)
            || !manifestFile.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime)) {
            qWarning() << "NotebookImporter: Cannot set the time of" << manifestPath;
        }
    }
    
    // The notebook this is a copy of may still be here. Then it needs an id of its
    // own. Otherwise it keeps the id: it may have moved here from another device.
    const QString id = Document::peekBundleId(extractedSnbPath);
    const QList<NotebookInfo> known = NotebookLibrary::instance()->recentNotebooks();
    const bool isCopy = std::any_of(known.cbegin(), known.cend(), [&](const NotebookInfo& nb) {
        return !id.isEmpty() && nb.documentId == id && QFileInfo::exists(nb.bundlePath)
            && QFileInfo(nb.bundlePath) != QFileInfo(extractedSnbPath);
    });
    if (isCopy && !Document::giveNewId(extractedSnbPath)) {
        qWarning() << "NotebookImporter: The copy has the same id as the original:" << extractedSnbPath;
    }
    
    // Success!
    result.success = true;
    result.extractedSnbPath = extractedSnbPath;
    result.embeddedPdfPath = embeddedPdfPath;
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "NotebookImporter: Import successful!"
             << "Path:" << result.extractedSnbPath
             << "PDF:" << (result.embeddedPdfPath.isEmpty() ? "(none)" : result.embeddedPdfPath);
    #endif
    
    return result;
}

QString NotebookImporter::resolveNameConflict(const QString& baseName, const QString& destDir)
{
    QDir dir(destDir);
    
    // If no conflict, return the original name
    if (!dir.exists(baseName)) {
        return baseName;
    }
    
    // Remove .snb extension for numbering
    QString nameWithoutExt = baseName;
    if (nameWithoutExt.endsWith(".snb", Qt::CaseInsensitive)) {
        nameWithoutExt = nameWithoutExt.left(nameWithoutExt.length() - 4);
    }
    
    // Find a unique name: "Notebook (1).snb", "Notebook (2).snb", etc.
    int counter = 1;
    QString newName;
    
    do {
        newName = QString("%1 (%2).snb").arg(nameWithoutExt).arg(counter);
        counter++;
        
        // Safety limit to avoid infinite loop
        if (counter > 1000) {
            qWarning() << "NotebookImporter: Too many duplicates for" << baseName;
            break;
        }
    } while (dir.exists(newName));
    
    return newName;
}

