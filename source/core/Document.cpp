// ============================================================================
// Document - Implementation
// ============================================================================
// Part of the new SpeedyNote document architecture (Phase 1.2.3, 1.2.4, 1.2.5)
// ============================================================================

#include "Document.h"
#include "../objects/ImageObject.h"
#include "../objects/OcrTextObject.h"
#include "../objects/LinkObject.h"
#include "../pdf/PdfMaterializer.h"
#include "../pdf/PdfTileCache.h"
#include "../pdf/ThreadPdfProviders.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QImageReader>
#include <QRegularExpression>
#include "../platform/BundleFile.h"
#include "BundleAssets.h"
#include "BundleSave.h"
#include "DeviceStore.h"
#include "NotebookFile.h"
#include "UnknownFields.h"
#include <QSettings>
#include <QtConcurrent>
#ifdef Q_OS_WIN
#include <QNtfsPermissionCheckGuard>
#endif
#include <cmath>
#include <algorithm>  // Phase 5.4: for std::sort, std::greater in merge
#include <functional>
#include <limits>

namespace {

bool imageAssetMatches(const QString& path, const QString& expectedHash,
                       const QByteArray& encodedData, const QImage& sourceImage)
{
    if (!QFileInfo::exists(path)) {
        return false;
    }
    if (!encodedData.isEmpty()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        QCryptographicHash hasher(QCryptographicHash::Sha256);
        if (!hasher.addData(&file)) {
            return false;
        }
        return QString::fromLatin1(hasher.result().toHex()) == expectedHash;
    }

    QImageReader reader(path);
    const QImage persisted = reader.read();
    return !persisted.isNull() && !sourceImage.isNull()
        && persisted.convertToFormat(QImage::Format_RGBA8888)
            == sourceImage.convertToFormat(QImage::Format_RGBA8888);
}

bool isDecodableImageAsset(const QString& path)
{
    QImageReader reader(path);
    return !reader.read().isNull();
}

}  // namespace

#ifdef __GLIBC__
#include <malloc.h>
#endif

// ===== Constructor & Destructor =====

Document::Document()
{
    m_imageWritePool = std::make_unique<QThreadPool>();
    m_imageWritePool->setMaxThreadCount(2);
    m_imageWritePool->setExpiryTimeout(30000);

    // Generate unique ID
    id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    
    // Set timestamps
    created = QDateTime::currentDateTime();
    lastModified = created;
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Document CREATED:" << this << "id=" << id.left(8);
#endif
}

Document::~Document()
{
    // A worker must never outlive the Document or write into a bundle after
    // close-time orphan cleanup has completed.
    flushPendingImageWrites();

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Document DESTROYED:" << this << "id=" << id.left(8) 
             << "pages=" << m_pageOrder.size() << "tiles=" << m_tiles.size();
#endif
    // Note: m_loadedPages, m_tiles, and m_pdfProviders own unique_ptrs, auto-cleaned

    // Release the background renderers' handles on this document's PDFs, so
    // the files can be deleted or replaced right after closing (Windows).
    for (const auto& entry : m_pdfProviderPaths) {
        ThreadPdfProviders::closePdfFiles(entry.second);
    }
    
    m_loadedPages.clear();
    m_tiles.clear();
    ++m_tileLoadVersion;
    m_pdfProviders.clear();

    // Drop any residual outline cache so subsequent document instances
    // cannot observe stale state (cache members are per-instance, but
    // being explicit keeps bundle-reload behavior predictable).
    clearLinkOutlineCache();
    
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

void Document::setBundlePath(const QString& path)
{
    if (m_bundlePath == path) {
        return;
    }
    flushPendingImageWrites();
    m_bundlePath = path;
    ++m_bundleWrites;
}

// ===== Factory Methods =====

std::unique_ptr<Document> Document::createNew(const QString& docName, Mode docMode)
{
    auto doc = std::make_unique<Document>();
    doc->name = docName;
    doc->mode = docMode;
    
    if (docMode == Mode::Edgeless) {
        // Don't create any tiles - they're created on-demand when user draws
        // m_tiles starts empty (default state)
        
        // Phase 5.6: Create default layer in manifest
        LayerDefinition defaultLayer;
        defaultLayer.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        defaultLayer.name = "Layer 1";
        doc->m_edgelessLayers.push_back(defaultLayer);
    } else {
        // Paged mode: ensure at least one page exists
    doc->ensureMinimumPages();
    }
    
    return doc;
}

std::unique_ptr<Document> Document::createForPdf(const QString& docName, const QString& pdfPath)
{
    auto doc = std::make_unique<Document>();
    doc->name = docName;
    doc->mode = Mode::Paged;
    
    // Try to load the PDF
    // Note: loadPdf() stores the path regardless of success (for relink)
    if (doc->loadPdf(pdfPath)) {
        // Create pages for all PDF pages
        doc->createPagesForPdf();
    } else {
        // PDF failed to load, path is already stored by loadPdf()
        // Create a single default page
        doc->ensureMinimumPages();
    }
    
    return doc;
}

// =========================================================================
// PDF Reference Management (Task 1.2.4)
// =========================================================================

bool Document::pdfFileExists() const
{
    const PdfSource* s = primarySource();
    if (!s || s->path.isEmpty()) {
        return false;
    }
    return QFileInfo::exists(s->path);
}

// =========================================================================
// Multi-Source Registry
// =========================================================================

PdfSource& Document::ensurePrimarySource()
{
    // Return the existing flagged primary if there is one.
    for (PdfSource& s : m_pdfSources) {
        if (s.primary) return s;
    }
    // None yet: create a fresh primary at the front. Front placement keeps the
    // legacy "primary first" convention for single-PDF documents; correctness no
    // longer depends on position (primarySource() searches by the flag).
    PdfSource src;
    src.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    src.primary = true;
    m_pdfSources.insert(m_pdfSources.begin(), src);
    return m_pdfSources.front();
}

const PdfSource* Document::pdfSourceById(const QString& sourceId) const
{
    if (sourceId.isEmpty()) {
        return primarySource();
    }
    for (const PdfSource& s : m_pdfSources) {
        if (s.id == sourceId) return &s;
    }
    return nullptr;
}

PdfSource* Document::pdfSourceById(const QString& sourceId)
{
    if (sourceId.isEmpty()) {
        return primarySource();
    }
    for (PdfSource& s : m_pdfSources) {
        if (s.id == sourceId) return &s;
    }
    return nullptr;
}

void Document::cachePdfProviderPath(const QString& registryId, const QString& path) const
{
    const QFileInfo info(path);
    m_pdfProviderPaths[registryId] = info.absoluteFilePath();
    m_pdfProviderPathSizes[registryId] = info.size();
    m_pdfProviderPathModifiedTimes[registryId] =
        info.lastModified().toMSecsSinceEpoch();

    // R2 Task 4.9: let the tile workers open their own copy of this PDF now,
    // in parallel with whatever the GUI thread does next (for a new notebook,
    // creating one page per PDF page). Only an existing cache is used, so
    // headless users of Document (CLI, batch export) never start render threads.
    if (PdfTileCache* tiles = PdfTileCache::existingInstance()) {
        tiles->warmUp(info.absoluteFilePath());
    }
}

bool Document::cachedPdfProviderPathIsCurrent(const QString& registryId) const
{
    auto pathIt = m_pdfProviderPaths.find(registryId);
    auto sizeIt = m_pdfProviderPathSizes.find(registryId);
    auto modifiedIt = m_pdfProviderPathModifiedTimes.find(registryId);
    if (pathIt == m_pdfProviderPaths.end()
        || sizeIt == m_pdfProviderPathSizes.end()
        || modifiedIt == m_pdfProviderPathModifiedTimes.end()) {
        return false;
    }

    const QFileInfo info(pathIt->second);
    return info.exists() && info.isFile()
        && sizeIt->second == info.size()
        && modifiedIt->second == info.lastModified().toMSecsSinceEpoch();
}

void Document::clearCachedPdfProvider(const QString& registryId) const
{
    // Background renderers (tiles, thumbnails) keep their own handles on the
    // file: release them too.
    auto pathIt = m_pdfProviderPaths.find(registryId);
    if (pathIt != m_pdfProviderPaths.end()) {
        ThreadPdfProviders::closePdfFiles(pathIt->second);
    }
    m_pdfProviders.erase(registryId);
    m_pdfProviderPaths.erase(registryId);
    m_pdfProviderPathSizes.erase(registryId);
    m_pdfProviderPathModifiedTimes.erase(registryId);
    m_pdfProvidersUsingBundled.remove(registryId);
    m_pdfProvidersUsingRelative.remove(registryId);
    m_pdfSourceDrifted.remove(registryId);
    m_pdfSourceFailures.erase(registryId);
}

Document::PdfSourceOpenResult Document::openBestPdfSourceCandidate(const PdfSource& source) const
{
    PdfSourceOpenResult result;
    if (!PdfProvider::isAvailable()) {
        result.failureStatus = PdfSourceHealthStatus::Unreadable;
        return result;
    }

    struct Candidate {
        QString path;
        bool bundled = false;
        bool relative = false;
    };
    QVector<Candidate> candidates;
    QSet<QString> seen;
    auto appendCandidate = [&](const QString& path, bool bundled, bool relative) {
        if (path.isEmpty()) return;
        const QString absolute = QFileInfo(path).absoluteFilePath();
        const QString key = QDir::cleanPath(absolute);
        if (seen.contains(key)) return;
        seen.insert(key);
        candidates.append({absolute, bundled, relative});
    };

    appendCandidate(source.path, false, false);
    if (!source.relativePath.isEmpty() && !m_bundlePath.isEmpty()) {
        appendCandidate(QDir(m_bundlePath).absoluteFilePath(source.relativePath), false, true);
    }
    if (source.bundled && !source.bundledFile.isEmpty() && !m_bundlePath.isEmpty()) {
        appendCandidate(QDir(m_bundlePath).absoluteFilePath(source.bundledFile), true, false);
    }

    bool foundExisting = false;
    bool foundIdentityMismatch = false;
    bool foundUnreadable = false;

    // Pass 1: candidates whose identity checks out. An exact match always wins,
    // so a bundled mini-PDF (guaranteed to be the original content) is still
    // preferred over an external file whose bytes have moved on.
    QVector<Candidate> drifted;
    for (const Candidate& candidate : candidates) {
        QFileInfo info(candidate.path);
        if (!info.exists() || !info.isFile()) {
            continue;
        }
        foundExisting = true;

        // A bundled mini-PDF intentionally differs from the original full-file
        // identity. Only full external candidates are verified against hash+size.
        if (!candidate.bundled && !source.hash.isEmpty()) {
            const bool sizeMatches = source.size <= 0 || info.size() == source.size;
            const bool hashMatches = sizeMatches && computePdfHash(candidate.path) == source.hash;
            if (!hashMatches) {
                foundIdentityMismatch = true;
                drifted.append(candidate);
                continue;
            }
        }

        std::unique_ptr<PdfProvider> provider = PdfProvider::create(candidate.path);
        if (!provider || !provider->isValid()) {
            foundUnreadable = true;
            continue;
        }

        if (!candidate.bundled) {
            rememberSourcePageCount(source.id, provider->pageCount());
        }
        result.provider = std::move(provider);
        result.path = candidate.path;
        result.bundled = candidate.bundled;
        result.relative = candidate.relative;
        return result;
    }

    // Pass 2: nothing verified, so fall back to a file that is no longer
    // byte-identical. Re-saving a PDF in another app rewrites the header and
    // metadata that the fingerprint covers without touching any page, and
    // refusing those strands the notebook with no way back. Requiring the page
    // count to still line up is what keeps a genuinely different document out,
    // since page backgrounds are matched by page number.
    for (const Candidate& candidate : drifted) {
        std::unique_ptr<PdfProvider> provider = PdfProvider::create(candidate.path);
        if (!provider || !provider->isValid()) {
            foundUnreadable = true;
            continue;
        }

        const int candidatePages = provider->pageCount();
        const bool compatible = source.pageCount > 0
            ? candidatePages == source.pageCount
            // Unknown original count (pre-"pages" document): settle for every
            // page the notebook actually references still existing.
            : maxReferencedOriginalPage(normalizedPdfSourceId(source)) < candidatePages;
        if (!compatible) {
            continue;
        }

        result.provider = std::move(provider);
        result.path = candidate.path;
        result.bundled = candidate.bundled;
        result.relative = candidate.relative;
        result.drifted = true;
        return result;
    }

    if (foundUnreadable) {
        result.failureStatus = PdfSourceHealthStatus::Unreadable;
    } else if (foundIdentityMismatch) {
        result.failureStatus = PdfSourceHealthStatus::IdentityMismatch;
    } else if (foundExisting) {
        result.failureStatus = PdfSourceHealthStatus::Unreadable;
    } else {
        result.failureStatus = PdfSourceHealthStatus::Missing;
    }
    return result;
}

QString Document::pdfPathForSource(const QString& sourceId) const
{
    const PdfSource* s = pdfSourceById(sourceId);
    if (!s) return QString();
    auto pathIt = m_pdfProviderPaths.find(s->id);
    if (pathIt != m_pdfProviderPaths.end()) {
        if (cachedPdfProviderPathIsCurrent(s->id)) {
            return pathIt->second;
        }
        clearCachedPdfProvider(s->id);
    }
    if (m_pdfSourceFailures.find(s->id) != m_pdfSourceFailures.end()) {
        return QString();
    }

    // Resolve and validate without retaining a provider. Some consumers (notably
    // MuPdfExporter) intentionally own their own MuPDF context and must not race a
    // cached Document provider for the same file.
    PdfSourceOpenResult opened = openBestPdfSourceCandidate(*s);
    if (!opened.provider) {
        m_pdfSourceFailures[s->id] = opened.failureStatus;
        return QString();
    }
    m_pdfSourceFailures.erase(s->id);
    cachePdfProviderPath(s->id, opened.path);
    if (opened.bundled) m_pdfProvidersUsingBundled.insert(s->id);
    else m_pdfProvidersUsingBundled.remove(s->id);
    if (opened.relative) m_pdfProvidersUsingRelative.insert(s->id);
    else m_pdfProvidersUsingRelative.remove(s->id);
    if (opened.drifted) m_pdfSourceDrifted.insert(s->id);
    else m_pdfSourceDrifted.remove(s->id);
    return opened.path;
}

PdfProvider* Document::providerForSource(const QString& sourceId) const
{
    const PdfSource* s = pdfSourceById(sourceId);
    if (!s) return nullptr;

    // Already open?
    auto it = m_pdfProviders.find(s->id);
    if (it != m_pdfProviders.end() && it->second && it->second->isValid()) {
        return it->second.get();
    }
    if (m_pdfSourceFailures.find(s->id) != m_pdfSourceFailures.end()) {
        return nullptr;
    }

    auto resolvedIt = m_pdfProviderPaths.find(s->id);
    if (resolvedIt != m_pdfProviderPaths.end()) {
        if (cachedPdfProviderPathIsCurrent(s->id)) {
            std::unique_ptr<PdfProvider> provider = PdfProvider::create(resolvedIt->second);
            if (provider && provider->isValid()) {
                PdfProvider* raw = provider.get();
                m_pdfProviders[s->id] = std::move(provider);
                m_pdfSourceFailures.erase(s->id);
                return raw;
            }
        }
        clearCachedPdfProvider(s->id);
    }

    PdfSourceOpenResult opened = openBestPdfSourceCandidate(*s);
    if (!opened.provider) {
        clearCachedPdfProvider(s->id);
        m_pdfSourceFailures[s->id] = opened.failureStatus;
        return nullptr;
    }

    PdfProvider* raw = opened.provider.get();
    m_pdfProviders[s->id] = std::move(opened.provider);
    cachePdfProviderPath(s->id, opened.path);
    m_pdfSourceFailures.erase(s->id);
    if (opened.bundled) m_pdfProvidersUsingBundled.insert(s->id);
    else m_pdfProvidersUsingBundled.remove(s->id);
    if (opened.relative) m_pdfProvidersUsingRelative.insert(s->id);
    else m_pdfProvidersUsingRelative.remove(s->id);
    if (opened.drifted) m_pdfSourceDrifted.insert(s->id);
    else m_pdfSourceDrifted.remove(s->id);
    return raw;
}

int Document::notebookPageCountForSource(const QString& sourceId) const
{
    int count = 0;
    for (const auto& [uuid, pdfPage] : m_pagePdfIndex) {
        Q_UNUSED(pdfPage);
        auto sourceIt = m_pagePdfSource.find(uuid);
        const QString pageSource = sourceIt != m_pagePdfSource.end()
            ? sourceIt->second : QString();
        if (pageSource == sourceId) ++count;
    }
    return count;
}

int Document::maxReferencedOriginalPage(const QString& sourceId) const
{
    int highest = -1;
    for (const auto& [uuid, originalPage] : m_pagePdfIndex) {
        auto sourceIt = m_pagePdfSource.find(uuid);
        const QString pageSource = sourceIt != m_pagePdfSource.end()
            ? sourceIt->second : QString();
        if (pageSource == sourceId && originalPage > highest) {
            highest = originalPage;
        }
    }
    return highest;
}

void Document::rememberSourcePageCount(const QString& registryId, int count) const
{
    if (count <= 0) return;
    // Const because every resolution path is const. Filling in a fact about the
    // file on disk is not a document edit, which is also why markModified() is
    // not called: an unsaved notebook must not become dirty just by opening.
    for (const PdfSource& s : m_pdfSources) {
        if (s.id == registryId) {
            if (s.pageCount <= 0) {
                const_cast<PdfSource&>(s).pageCount = count;
            }
            return;
        }
    }
}

void Document::retryPdfSource(const QString& sourceId) const
{
    const PdfSource* source = pdfSourceById(sourceId);
    if (source) clearCachedPdfProvider(source->id);
}

QVector<PdfSourceHealth> Document::pdfSourceHealthSnapshot() const
{
    QHash<QString, int> referencedCounts;
    QHash<QString, QVector<int>> referencedOriginalPages;
    for (const auto& [uuid, originalPage] : m_pagePdfIndex) {
        auto sourceIt = m_pagePdfSource.find(uuid);
        const QString pageSource = sourceIt != m_pagePdfSource.end()
            ? sourceIt->second : QString();
        ++referencedCounts[pageSource];
        referencedOriginalPages[pageSource].append(originalPage);
    }

    QVector<PdfSourceHealth> result;
    result.reserve(static_cast<int>(m_pdfSources.size()));
    for (const PdfSource& source : m_pdfSources) {
        const QString sourceId = normalizedPdfSourceId(source);
        const QString activePath = pdfPathForSource(sourceId);

        PdfSourceHealth health;
        health.sourceId = sourceId;
        health.activePath = activePath;
        health.referencedPages = referencedCounts.value(sourceId);

        auto providerIt = m_pdfProviders.find(source.id);
        if (providerIt != m_pdfProviders.end()
            && providerIt->second && providerIt->second->isValid()) {
            health.title = providerIt->second->title().trimmed();
        }
        if (health.title.isEmpty()) {
            const QString displayPath = !source.path.isEmpty()
                ? source.path
                : (!source.relativePath.isEmpty() ? source.relativePath : activePath);
            health.title = QFileInfo(displayPath).completeBaseName();
        }
        if (health.title.isEmpty()) {
            const int slot = paletteSlotForSource(sourceId);
            health.title = QCoreApplication::translate("Document", "Source %1")
                .arg(slot >= 0 ? slot + 1 : 1);
        }

        if (!activePath.isEmpty()) {
            if (m_pdfProvidersUsingBundled.contains(source.id)) {
                int unavailable = 0;
                PdfProvider* bundledProvider = providerForSource(sourceId);
                const int bundledPageCount =
                    bundledProvider ? bundledProvider->pageCount() : 0;
                QSet<int> usedBundledPages;
                auto pagesIt = referencedOriginalPages.constFind(sourceId);
                if (pagesIt != referencedOriginalPages.cend()) {
                    for (int originalPage : pagesIt.value()) {
                        auto mappedIt = source.pageMap.constFind(originalPage);
                        if (mappedIt == source.pageMap.constEnd()
                            || mappedIt.value() < 0
                            || mappedIt.value() >= bundledPageCount
                            || usedBundledPages.contains(mappedIt.value())) {
                            ++unavailable;
                        } else {
                            usedBundledPages.insert(mappedIt.value());
                        }
                    }
                }
                health.unavailablePages = unavailable;
                health.status = unavailable > 0
                    ? PdfSourceHealthStatus::PartialBundled
                    : PdfSourceHealthStatus::AvailableBundled;
            } else if (m_pdfSourceDrifted.contains(source.id)) {
                // Takes precedence over external/relative: which path it came
                // from matters less than the file no longer being the one that
                // was fingerprinted.
                health.status = PdfSourceHealthStatus::AvailableUpdated;
            } else {
                health.status = m_pdfProvidersUsingRelative.contains(source.id)
                    ? PdfSourceHealthStatus::AvailableRelative
                    : PdfSourceHealthStatus::AvailableExternal;
            }
        } else {
            auto failureIt = m_pdfSourceFailures.find(source.id);
            health.status = failureIt != m_pdfSourceFailures.end()
                ? failureIt->second
                : PdfSourceHealthStatus::Missing;
            health.unavailablePages = health.referencedPages;
        }
        result.append(health);
    }
    return result;
}

QString Document::registerSource(const QString& path, const QString& hash, qint64 size,
                                 bool bundled, int pageCount)
{
    // Dedup by identity (hash + size) against existing sources.
    if (!hash.isEmpty()) {
        for (PdfSource& s : m_pdfSources) {
            if (s.hash == hash && s.size == size) {
                if (s.pageCount <= 0 && pageCount > 0) {
                    s.pageCount = pageCount;
                }
                // A newly selected copy can recover an existing deduplicated
                // source whose old absolute path has gone stale.
                if (!path.isEmpty() && QFileInfo::exists(path)
                    && (s.path.isEmpty() || !QFileInfo::exists(s.path))) {
                    locateSource(s.id, path);
                }
                return s.id;
            }
        }
    }

    PdfSource src;
    src.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    src.path = path;
    src.hash = hash;
    src.size = size;
    src.pageCount = pageCount;
    src.bundled = bundled;
    src.primary = false;  // Registered (imported) sources are never the primary base PDF.
    m_pdfSources.push_back(src);
    return src.id;
}

Document::SourceCandidateProbe Document::probeSourceCandidate(
    const QString& sourceId, const QString& path) const
{
    SourceCandidateProbe probe;

    const PdfSource* source = pdfSourceById(sourceId);
    if (!source || path.isEmpty() || !PdfProvider::isAvailable()) return probe;

    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) return probe;

    probe.hash = computePdfHash(path);
    probe.size = info.size();
    if (probe.hash.isEmpty()) {
        probe.result = SourceCandidateProbe::Result::Unreadable;
        return probe;
    }

    std::unique_ptr<PdfProvider> provider = PdfProvider::create(path);
    if (!provider || !provider->isValid()) {
        probe.result = SourceCandidateProbe::Result::Unreadable;
        return probe;
    }
    probe.pageCount = provider->pageCount();

    const bool identityKnown = !source->hash.isEmpty();
    const bool matches = !identityKnown
        || (probe.hash == source->hash
            && (source->size <= 0 || probe.size == source->size));
    probe.result = matches ? SourceCandidateProbe::Result::Match
                           : SourceCandidateProbe::Result::Mismatch;
    return probe;
}

bool Document::locateSource(const QString& sourceId, const QString& newPath,
                            bool acceptMismatch)
{
    PdfSource* source = pdfSourceById(sourceId);
    if (!source || newPath.isEmpty()) return false;

    const SourceCandidateProbe probe = probeSourceCandidate(sourceId, newPath);
    using Result = SourceCandidateProbe::Result;
    if (probe.result == Result::InvalidTarget || probe.result == Result::Unreadable) {
        return false;
    }
    if (probe.result == Result::Mismatch && !acceptMismatch) {
        return false;
    }

    QFileInfo info(newPath);
    std::unique_ptr<PdfProvider> provider = PdfProvider::create(newPath);
    if (!provider || !provider->isValid()) return false;

    if (source->hash.isEmpty() || probe.result == Result::Mismatch) {
        // Re-anchor to what the user actually has. Without this write a source
        // whose file was rewritten stays permanently unmatchable, because
        // verification can only ever compare against the bytes that are gone.
        source->hash = probe.hash;
        source->size = probe.size;
        source->pageCount = probe.pageCount;
    } else if (source->pageCount <= 0) {
        source->pageCount = probe.pageCount;
    }
    source->path = info.absoluteFilePath();
    if (!m_bundlePath.isEmpty()) {
        source->relativePath = QDir(m_bundlePath).relativeFilePath(source->path);
    }
    clearCachedPdfProvider(source->id);
    cachePdfProviderPath(source->id, source->path);
    m_pdfProviders[source->id] = std::move(provider);
    markModified();
    return true;
}

QStringList Document::unreferencedSourceIds() const
{
    // Collect ids referenced by any page (empty = primary).
    QSet<QString> referenced;
    bool primaryReferenced = false;
    for (const auto& [uuid, pdfIdx] : m_pagePdfIndex) {
        Q_UNUSED(pdfIdx);
        auto it = m_pagePdfSource.find(uuid);
        if (it == m_pagePdfSource.end() || it->second.isEmpty()) {
            primaryReferenced = true;
        } else {
            referenced.insert(it->second);
        }
    }

    QStringList result;
    for (const PdfSource& s : m_pdfSources) {
        if (m_undoRetainedPdfSourceIds.contains(s.id)) {
            continue;
        }
        if (s.primary) {
            if (!primaryReferenced) result.append(s.id);
        } else if (!referenced.contains(s.id)) {
            result.append(s.id);
        }
    }
    return result;
}

void Document::retainPdfSourceForUndo(const QString& sourceId)
{
    const PdfSource* source = pdfSourceById(sourceId);
    if (source) m_undoRetainedPdfSourceIds.insert(source->id);
}

QStringList Document::pruneUnreferencedSources()
{
    const QStringList stale = unreferencedSourceIds();
    QStringList bundledFiles;
    for (const QString& id : stale) {
        clearCachedPdfProvider(id);
        const PdfSource* s = pdfSourceById(id);
        if (s && s->bundled && !s->bundledFile.isEmpty()) {
            bundledFiles.append(s->bundledFile);
        }
    }
    if (stale.isEmpty()) {
        return bundledFiles;
    }

    // Erase the sources from the registry. toJson() will re-derive the legacy
    // pdf_path mirror from whatever primary survives (or write an empty path
    // when the registry becomes empty).
    m_pdfSources.erase(
        std::remove_if(m_pdfSources.begin(), m_pdfSources.end(),
                       [&stale](const PdfSource& s) { return stale.contains(s.id); }),
        m_pdfSources.end());

    markModified();
    return bundledFiles;
}

int Document::resolveSourcePageIndex(const QString& sourceId, int originalPage) const
{
    const PdfSource* s = pdfSourceById(sourceId);
    if (!s) {
        return originalPage;
    }
    pdfPathForSource(sourceId);
    if (!m_pdfProvidersUsingBundled.contains(s->id)) {
        return originalPage;
    }
    auto it = s->pageMap.constFind(originalPage);
    if (it == s->pageMap.constEnd() || it.value() < 0) return -1;
    for (auto other = s->pageMap.constBegin(); other != s->pageMap.constEnd(); ++other) {
        if (other.key() != originalPage && other.value() == it.value()) return -1;
    }
    PdfProvider* provider = providerForSource(sourceId);
    return provider && it.value() < provider->pageCount() ? it.value() : -1;
}

bool Document::needsMaterialization() const
{
    if (m_bundlePath.isEmpty()) {
        return false;
    }
    QHash<QString, int> bundledPageCounts;
    // Collect referenced (sourceId -> original pages) from live pages, skipping
    // the primary source (empty id), which always stays external.
    for (int i = 0; i < pageCount(); ++i) {
        const Page* p = page(i);
        if (!p || p->pdfPageNumber < 0 || p->pdfSourceId.isEmpty()) {
            continue;
        }
        const PdfSource* s = pdfSourceById(p->pdfSourceId);
        if (!s) {
            continue;
        }
        // A referenced page not present in the (bundled) source's page map means
        // there is un-bundled imported content to materialize.
        auto mappedIt = s->pageMap.constFind(p->pdfPageNumber);
        if (!s->bundled || mappedIt == s->pageMap.constEnd()
            || mappedIt.value() < 0) {
            return true;
        }
        for (auto other = s->pageMap.constBegin(); other != s->pageMap.constEnd(); ++other) {
            if (other.key() != p->pdfPageNumber && other.value() == mappedIt.value()) {
                return true;
            }
        }

        if (!bundledPageCounts.contains(s->id)) {
            const QString bundledPath =
                QDir(m_bundlePath).absoluteFilePath(s->bundledFile);
            std::unique_ptr<PdfProvider> provider = PdfProvider::create(bundledPath);
            bundledPageCounts.insert(
                s->id, provider && provider->isValid() ? provider->pageCount() : 0);
        }
        if (mappedIt.value() >= bundledPageCounts.value(s->id)) {
            return true;
        }
    }
    return false;
}

int Document::materializeSources(QString* errorOut)
{
    if (m_bundlePath.isEmpty()) {
        return 0;
    }

    // Build sourceId -> set of referenced original page numbers (skip primary).
    std::map<QString, QList<int>> refs;
    for (int i = 0; i < pageCount(); ++i) {
        const Page* p = page(i);
        if (!p || p->pdfPageNumber < 0 || p->pdfSourceId.isEmpty()) {
            continue;
        }
        refs[p->pdfSourceId].append(p->pdfPageNumber);
    }
    if (refs.empty()) {
        return 0;
    }

    const QString pdfsDir = QDir(m_bundlePath).absoluteFilePath(QStringLiteral("pdfs"));
    int materialized = 0;

    for (auto& [sourceId, pages] : refs) {
        PdfSource* s = pdfSourceById(sourceId);
        if (!s) {
            continue;
        }
        // Skip sources that already have every referenced page bundled.
        bool anyMissing = !s->bundled;
        if (s->bundled) {
            const QString bundledPath =
                QDir(m_bundlePath).absoluteFilePath(s->bundledFile);
            std::unique_ptr<PdfProvider> bundledProvider =
                PdfProvider::create(bundledPath);
            if (!bundledProvider || !bundledProvider->isValid()) {
                bundledProvider.reset();
                clearCachedPdfProvider(s->id);
                // Perhaps only in use right now, and its original may be gone
                QFile::rename(bundledPath, bundledPath + QStringLiteral(".unreadable-")
                    + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss")));
                s->pageMap.clear();
                s->bundled = false;
                anyMissing = true;
            }
            const int bundledCount = bundledProvider && bundledProvider->isValid()
                ? bundledProvider->pageCount() : 0;
            QSet<int> usedBundledPages;
            for (int pg : pages) {
                auto mappedIt = s->pageMap.constFind(pg);
                if (mappedIt == s->pageMap.constEnd()
                    || mappedIt.value() < 0
                    || mappedIt.value() >= bundledCount
                    || usedBundledPages.contains(mappedIt.value())) {
                    s->pageMap.remove(pg);
                    anyMissing = true;
                } else {
                    usedBundledPages.insert(mappedIt.value());
                }
            }
        }
        if (!anyMissing) {
            continue;
        }

        if (!QDir().mkpath(pdfsDir)) {
            if (errorOut) *errorOut = QStringLiteral("Could not create bundle pdfs directory");
            continue;
        }

        const QString relFile = QStringLiteral("pdfs/src-%1.pdf").arg(s->id);
        const QString absFile = QDir(m_bundlePath).absoluteFilePath(relFile);

        // Resolve a validated full source. A bundled mini-PDF cannot be used as
        // the origin because its compact page indices differ from originalPages.
        PdfSourceOpenResult origin = openBestPdfSourceCandidate(*s);
        const QString originPath =
            origin.provider && !origin.bundled ? origin.path : QString();
        origin.provider.reset();

        // Release any cached provider before we overwrite the mini-PDF file.
        clearCachedPdfProvider(s->id);

        QString err;
        if (PdfMaterializer::materialize(originPath, absFile, pages, s->pageMap, &err)) {
            if (!s->pageMap.isEmpty()) {
                s->bundled = true;
                s->bundledFile = relFile;
                markModified();
                ++materialized;
            }
        } else if (errorOut && !err.isEmpty()) {
            *errorOut = err;
        }
        // Drop the provider again so the next open uses the (now bundled) file.
        clearCachedPdfProvider(s->id);
    }

    return materialized;
}

QString Document::computePdfHash(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    
    // Read first 1MB for hashing (fast even for large PDFs)
    constexpr qint64 HASH_CHUNK_SIZE = 1024 * 1024; // 1 MB
    QByteArray data = file.read(HASH_CHUNK_SIZE);
    file.close();
    
    if (data.isEmpty()) {
        return QString();
    }
    
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(data);
    QByteArray result = hash.result();
    
    return QStringLiteral("sha256:") + result.toHex();
}

qint64 Document::getPdfFileSize(const QString& path)
{
    QFileInfo info(path);
    if (!info.exists()) {
        return -1;
    }
    return info.size();
}

bool Document::verifyPdfHash(const QString& path) const
{
    const PdfSource* s = primarySource();
    // Legacy document without hash - can't verify, assume OK
    if (!s || s->hash.isEmpty()) {
        return true;
    }
    
    // Compute hash of the candidate file
    QString candidateHash = computePdfHash(path);
    if (candidateHash.isEmpty()) {
        return false; // Can't read file
    }
    
    return (candidateHash == s->hash);
}

bool Document::loadPdf(const QString& path)
{
    // Operate on the primary source (index 0), creating it if needed.
    PdfSource& primary = ensurePrimarySource();
    
    // Unload any existing primary provider first
    clearCachedPdfProvider(primary.id);
    
    // Store the path regardless of load success (for relink)
    primary.path = path;
    
    if (path.isEmpty()) {
        return false;
    }
    
    // Check if file exists
    if (!QFileInfo::exists(path)) {
        return false;
    }
    
    // Check if PDF provider is available
    if (!PdfProvider::isAvailable()) {
        return false;
    }
    
    // Try to load the PDF
    std::unique_ptr<PdfProvider> provider = PdfProvider::create(path);
    
    if (!provider || !provider->isValid()) {
        return false;
    }
    
    // Compute and store hash if not already set (first load or legacy document)
    if (primary.hash.isEmpty()) {
        primary.hash = computePdfHash(path);
        primary.size = getPdfFileSize(path);
    }
    if (primary.pageCount <= 0) {
        primary.pageCount = provider->pageCount();
    }
    
    cachePdfProviderPath(primary.id, path);
    m_pdfProviders[primary.id] = std::move(provider);
    return true;
}

void Document::unloadPdf()
{
    // Release the primary provider only; source metadata is preserved for recovery.
    if (const PdfSource* s = primarySource()) {
        clearCachedPdfProvider(s->id);
    }
}

void Document::clearPdfReference()
{
    for (const auto& entry : m_pdfProviderPaths) {
        ThreadPdfProviders::closePdfFiles(entry.second);
    }
    m_pdfProviders.clear();
    m_pdfProviderPaths.clear();
    m_pdfProviderPathSizes.clear();
    m_pdfProviderPathModifiedTimes.clear();
    m_pdfProvidersUsingBundled.clear();
    m_pdfProvidersUsingRelative.clear();
    m_pdfSourceDrifted.clear();
    m_pdfSourceFailures.clear();
    m_undoRetainedPdfSourceIds.clear();
    m_pdfSources.clear();
    m_pagePdfSource.clear();
    m_listChanged = true;
    markModified();
}

QImage Document::renderPdfPageToImage(int pageIndex, qreal dpi) const
{
    return renderPdfPageToImage(QString(), pageIndex, dpi);
}

QImage Document::renderPdfPageToImage(const QString& sourceId, int pageIndex, qreal dpi) const
{
    // Resolve BEFORE taking the provider: resolveSourcePageIndex() validates the
    // file and drops a provider whose PDF changed on disk.
    // pageIndex is the ORIGINAL page number; a bundled source needs its mini-PDF index.
    const int providerPage = resolveSourcePageIndex(sourceId, pageIndex);
    if (providerPage < 0) {
        return QImage();
    }
    PdfProvider* provider = providerForSource(sourceId);
    if (!provider || !provider->isValid()) {
        return QImage();
    }
    return provider->renderPageToImage(providerPage, dpi);
}

QPixmap Document::renderPdfPageToPixmap(int pageIndex, qreal dpi) const
{
    PdfProvider* provider = providerForSource(QString());
    if (!provider || !provider->isValid()) {
        return QPixmap();
    }
    return provider->renderPageToPixmap(pageIndex, dpi);
}

QVector<QRect> Document::pdfImageRegions(int pageIndex, qreal dpi) const
{
    return pdfImageRegions(QString(), pageIndex, dpi);
}

QVector<QRect> Document::pdfImageRegions(const QString& sourceId, int pageIndex, qreal dpi) const
{
    // Resolve BEFORE taking the provider: resolveSourcePageIndex() validates the
    // file and drops a provider whose PDF changed on disk.
    const int providerPage = resolveSourcePageIndex(sourceId, pageIndex);
    if (providerPage < 0) {
        return {};
    }
    PdfProvider* provider = providerForSource(sourceId);
    if (!provider || !provider->isValid()) {
        return {};
    }
    return provider->imageRegions(providerPage, dpi);
}

void Document::trimPdfStore() const
{
    for (const auto& [id, provider] : m_pdfProviders) {
        Q_UNUSED(id);
        if (provider && provider->isValid()) {
            provider->trimStore();
        }
    }
}

int Document::pdfPageCount() const
{
    return pdfPageCount(QString());
}

int Document::pdfPageCount(const QString& sourceId) const
{
    PdfProvider* provider = providerForSource(sourceId);
    if (!provider || !provider->isValid()) {
        return 0;
    }
    return provider->pageCount();
}

QSizeF Document::pdfPageSize(int pageIndex) const
{
    return pdfPageSize(QString(), pageIndex);
}

QSizeF Document::pdfPageSize(const QString& sourceId, int pageIndex) const
{
    // Resolve BEFORE taking the provider: resolveSourcePageIndex() validates the
    // file and drops a provider whose PDF changed on disk.
    const int providerPage = resolveSourcePageIndex(sourceId, pageIndex);
    if (providerPage < 0) {
        return QSizeF();
    }
    PdfProvider* provider = providerForSource(sourceId);
    if (!provider || !provider->isValid()) {
        return QSizeF();
    }
    return provider->pageSize(providerPage);
}

int Document::notebookPageIndexForPdfPage(int pdfPageIndex) const
{
    // Use m_pagePdfIndex which maps UUID → PDF page index
    // We need to find the UUID with matching PDF page, then use pageIndexByUuid() for O(1) lookup
    // NOTE: This maps against the PRIMARY source only. Pages backed by a non-primary
    // source (m_pagePdfSource has a non-empty id) are skipped so that primary PDF
    // outline/link navigation stays correct even when extra-source pages are present.
    // Full multi-source resolution is a later plan (search/outline generalization).
    for (const auto& [uuid, pdfIdx] : m_pagePdfIndex) {
        if (pdfIdx == pdfPageIndex) {
            auto srcIt = m_pagePdfSource.find(uuid);
            if (srcIt != m_pagePdfSource.end() && !srcIt->second.isEmpty()) {
                continue;  // Not a primary-source page
            }
            // Found the UUID, use cached lookup for O(1) instead of indexOf() O(n)
            return pageIndexByUuid(uuid);
        }
    }
    return -1;  // Not found (PDF page not in notebook, or non-PDF document)
}

int Document::pdfPageIndexForNotebookPage(int notebookPageIndex) const
{
    // Bounds check
    if (notebookPageIndex < 0 || notebookPageIndex >= m_pageOrder.size()) {
        return -1;
    }
    
    // Get the UUID at this notebook page index
    QString uuid = m_pageOrder[notebookPageIndex];

    // Only primary-source pages participate in primary outline/link mapping.
    auto srcIt = m_pagePdfSource.find(uuid);
    if (srcIt != m_pagePdfSource.end() && !srcIt->second.isEmpty()) {
        return -1;  // Backed by a non-primary source
    }
    
    // Look up the PDF page index for this UUID
    auto it = m_pagePdfIndex.find(uuid);
    if (it != m_pagePdfIndex.end()) {
        return it->second;
    }
    
    return -1;  // Not a PDF page (blank or custom background)
}

bool Document::pdfBindingForNotebookPage(int notebookPageIndex, QString& outSourceId, int& outPdfPage) const
{
    // Read live Page fields so this is correct even for pages imported at runtime
    // (D1/D2), whose (sourceId, pdfPageNumber) may not yet be mirrored into the
    // manifest maps. Empty sourceId means the document's primary source.
    const Page* p = page(notebookPageIndex);
    if (!p || p->pdfPageNumber < 0) {
        return false;
    }
    outSourceId = p->pdfSourceId;
    outPdfPage = p->pdfPageNumber;
    return true;
}

bool Document::pdfBindingWithoutLoading(int notebookPageIndex, QString& outSourceId,
                                        int& outPdfPage) const
{
    if (notebookPageIndex < 0 || notebookPageIndex >= m_pageOrder.size()) {
        return false;
    }
    const QString& uuid = m_pageOrder[notebookPageIndex];
    auto loaded = m_loadedPages.find(uuid);
    if (loaded != m_loadedPages.end()) {
        const Page* p = loaded->second.get();
        if (!p || p->pdfPageNumber < 0) {
            return false;
        }
        outSourceId = p->pdfSourceId;
        outPdfPage = p->pdfPageNumber;
        return true;
    }
    auto pdfIt = m_pagePdfIndex.find(uuid);
    if (pdfIt == m_pagePdfIndex.end() || pdfIt->second < 0) {
        return false;
    }
    auto srcIt = m_pagePdfSource.find(uuid);
    outSourceId = srcIt != m_pagePdfSource.end() ? srcIt->second : QString();
    outPdfPage = pdfIt->second;
    return true;
}

int Document::notebookPageIndexForSourcePage(const QString& sourceId, int originalPage) const
{
    if (originalPage < 0) {
        return -1;
    }
    // Resolve via the manifest maps (kept in sync on insert/import/remove and keyed
    // by page uuid) plus the O(1) uuid->index cache, rather than page(i) which would
    // force-load every page (and its images) from disk just to navigate one link.
    // Matching by (source, original page number) means partial/reordered imports
    // resolve correctly; a destination not present in this document returns -1.
    for (const auto& [uuid, pdfIdx] : m_pagePdfIndex) {
        if (pdfIdx != originalPage) {
            continue;
        }
        auto srcIt = m_pagePdfSource.find(uuid);
        const QString pageSrc = (srcIt != m_pagePdfSource.end()) ? srcIt->second : QString();
        if (pageSrc == sourceId) {
            return pageIndexByUuid(uuid);
        }
    }
    return -1;
}

int Document::originalPageForProviderIndex(const QString& sourceId, int providerPage) const
{
    if (providerPage < 0) {
        return -1;
    }
    const PdfSource* s = pdfSourceById(sourceId);
    pdfPathForSource(sourceId);
    if (!s || !m_pdfProvidersUsingBundled.contains(s->id)) {
        return providerPage;
    }
    // Bundled mini-PDF: reverse the original->bundled page map.
    for (auto it = s->pageMap.constBegin(); it != s->pageMap.constEnd(); ++it) {
        if (it.value() == providerPage) {
            return it.key();
        }
    }
    return -1;
}

void Document::ensureAllPdfProvidersLoaded() const
{
    for (const PdfSource& s : m_pdfSources) {
        providerForSource(s.id);  // Open + cache; ignore unavailable sources.
    }
}

QString Document::pdfTitle() const
{
    PdfProvider* p = primaryProvider();
    if (!p || !p->isValid()) {
        return QString();
    }
    return p->title();
}

QString Document::pdfAuthor() const
{
    PdfProvider* p = primaryProvider();
    if (!p || !p->isValid()) {
        return QString();
    }
    return p->author();
}

bool Document::pdfHasOutline() const
{
    PdfProvider* p = primaryProvider();
    if (!p || !p->isValid()) {
        return false;
    }
    return p->hasOutline();
}

QVector<PdfOutlineItem> Document::pdfOutline() const
{
    PdfProvider* p = primaryProvider();
    if (!p || !p->isValid()) {
        return QVector<PdfOutlineItem>();
    }
    return p->outline();
}

// -------------------------------------------------------------------------
// OUT1: Multi-source outline aggregation + reusable source ordering/palette
// -------------------------------------------------------------------------

QStringList Document::sourceDisplayOrder() const
{
    QStringList order;
    QSet<QString> seen;

    // Primary always sorts first (represented by the empty id, matching page
    // storage where primary-backed pages carry an empty pdfSourceId).
    const bool hasPrimary = primarySource() != nullptr;
    if (hasPrimary) {
        order << QString();
        seen.insert(QString());
    }

    // Remaining sources by first appearance in page order.
    for (const QString& uuid : m_pageOrder) {
        if (m_pagePdfIndex.find(uuid) == m_pagePdfIndex.end()) {
            continue;  // not PDF-backed
        }
        auto it = m_pagePdfSource.find(uuid);
        const QString src = (it != m_pagePdfSource.end()) ? it->second : QString();
        if (src.isEmpty() && !hasPrimary) {
            continue;  // stray empty binding with no primary source
        }
        if (!seen.contains(src)) {
            seen.insert(src);
            order << src;
        }
    }
    return order;
}

int Document::paletteSlotForSource(const QString& sourceId) const
{
    return sourceDisplayOrder().indexOf(sourceId);
}

QString Document::sourceDisplayTitle(const QString& sourceId) const
{
    if (PdfProvider* p = providerForSource(sourceId)) {
        const QString t = p->title().trimmed();
        if (!t.isEmpty()) {
            return t;
        }
    }
    if (const PdfSource* s = pdfSourceById(sourceId)) {
        const QString path = !s->path.isEmpty() ? s->path : s->relativePath;
        if (!path.isEmpty()) {
            const QString base = QFileInfo(path).completeBaseName();
            if (!base.isEmpty()) {
                return base;
            }
        }
    }
    const int slot = paletteSlotForSource(sourceId);
    return QCoreApplication::translate("Document", "Source %1").arg(slot >= 0 ? slot + 1 : 1);
}

QVector<PdfOutlineItem> Document::aggregatedOutline() const
{
    const QStringList order = sourceDisplayOrder();
    if (order.isEmpty()) {
        return {};
    }

    // Collect the pruned/converted subtree for each contributing source.
    QVector<QPair<QString, QVector<PdfOutlineItem>>> contributions;
    for (const QString& src : order) {
        PdfProvider* p = providerForSource(src);
        if (!p || !p->isValid() || !p->hasOutline()) {
            continue;
        }
        const QVector<PdfOutlineItem> raw = p->outline();
        if (raw.isEmpty()) {
            continue;
        }

        // ORIGINAL pages of this source currently present in the document (sorted).
        QList<int> presentPages;
        for (const auto& [uuid, pdfIdx] : m_pagePdfIndex) {
            auto it = m_pagePdfSource.find(uuid);
            const QString pageSrc = (it != m_pagePdfSource.end()) ? it->second : QString();
            if (pageSrc == src) {
                presentPages.append(pdfIdx);
            }
        }
        if (presentPages.isEmpty()) {
            continue;  // none of this source's pages are in the document
        }
        std::sort(presentPages.begin(), presentPages.end());
        presentPages.erase(std::unique(presentPages.begin(), presentPages.end()),
                           presentPages.end());

        // All outline target pages (ORIGINAL space, sorted) so each entry's
        // covered page span is [target, nextTarget) - standard TOC semantics.
        QList<int> targets;
        std::function<void(const QVector<PdfOutlineItem>&)> gatherTargets =
            [&](const QVector<PdfOutlineItem>& items) {
                for (const PdfOutlineItem& it : items) {
                    if (it.targetPage >= 0) {
                        const int o = originalPageForProviderIndex(src, it.targetPage);
                        if (o >= 0) targets.append(o);
                    }
                    if (!it.children.isEmpty()) gatherTargets(it.children);
                }
            };
        gatherTargets(raw);
        std::sort(targets.begin(), targets.end());
        targets.erase(std::unique(targets.begin(), targets.end()), targets.end());

        auto isPresent = [&](int orig) -> bool {
            return orig >= 0 &&
                   std::binary_search(presentPages.begin(), presentPages.end(), orig);
        };
        auto coverageEnd = [&](int t) -> int {
            auto it = std::upper_bound(targets.begin(), targets.end(), t);
            return (it == targets.end()) ? std::numeric_limits<int>::max() : *it;
        };
        // Page this entry should navigate to: its exact target if imported, else the
        // first imported page within its covered span; -1 when nothing is present
        // (an inert header / greyed context entry).
        auto resolveNav = [&](int origTarget) -> int {
            if (origTarget < 0) return -1;
            if (isPresent(origTarget)) return origTarget;
            auto it = std::lower_bound(presentPages.begin(), presentPages.end(), origTarget);
            if (it != presentPages.end() && *it < coverageEnd(origTarget)) return *it;
            return -1;
        };
        auto navOf = [&](const PdfOutlineItem& it) -> int {
            return resolveNav(it.targetPage >= 0 ? originalPageForProviderIndex(src, it.targetPage) : -1);
        };
        // reaches: this entry resolves to a present page, or a descendant does.
        std::function<bool(const PdfOutlineItem&)> reaches =
            [&](const PdfOutlineItem& it) -> bool {
                if (navOf(it) >= 0) return true;
                for (const PdfOutlineItem& c : it.children) {
                    if (reaches(c)) return true;
                }
                return false;
            };
        // Unified prune + grey (Q13.6): keep a subtree that reaches a present page;
        // also keep an unresolved LEAF among present siblings (greyed context);
        // prune whole absent subtrees. Entries that reach a present page navigate
        // there (targetPage = resolved page); unresolved kept entries keep their
        // original target so computeUnavailableOutlinePages() greys them inert.
        std::function<QVector<PdfOutlineItem>(const QVector<PdfOutlineItem>&)> build =
            [&](const QVector<PdfOutlineItem>& items) -> QVector<PdfOutlineItem> {
                bool levelActive = false;
                for (const PdfOutlineItem& it : items) {
                    if (reaches(it)) { levelActive = true; break; }
                }
                QVector<PdfOutlineItem> out;
                for (const PdfOutlineItem& it : items) {
                    const bool itemReaches = reaches(it);
                    const bool keepAsContext = !itemReaches && it.children.isEmpty() && levelActive;
                    if (!itemReaches && !keepAsContext) {
                        continue;  // prune whole absent subtree
                    }
                    PdfOutlineItem copy = it;
                    copy.sourceId = src;
                    const int nav = navOf(it);
                    copy.targetPage = (nav >= 0)
                        ? nav
                        : (it.targetPage >= 0 ? originalPageForProviderIndex(src, it.targetPage) : -1);
                    copy.children = itemReaches ? build(it.children) : QVector<PdfOutlineItem>();
                    out.append(copy);
                }
                return out;
            };

        QVector<PdfOutlineItem> tree = build(raw);
        if (!tree.isEmpty()) {
            contributions.append({src, std::move(tree)});
        }
    }

    if (contributions.isEmpty()) {
        return {};
    }
    // Single contributor: no synthetic root, identical to the legacy single-PDF
    // panel. Multiple contributors: wrap each under a titled, non-navigable root.
    if (contributions.size() == 1) {
        return contributions.first().second;
    }

    QVector<PdfOutlineItem> result;
    result.reserve(contributions.size());
    for (auto& [src, tree] : contributions) {
        PdfOutlineItem root;
        root.title = sourceDisplayTitle(src);
        root.targetPage = -1;   // header, not navigable
        root.sourceId = src;
        root.isOpen = true;
        root.children = std::move(tree);
        result.append(std::move(root));
    }
    return result;
}

// =========================================================================
// Page Management (Task 1.2.5)
// =========================================================================

Page* Document::page(int index)
{
    // Bounds check
    if (index < 0 || index >= m_pageOrder.size()) {
        return nullptr;
    }
    
    QString uuid = m_pageOrder[index];
    
    // Check if already loaded
    auto it = m_loadedPages.find(uuid);
    if (it != m_loadedPages.end()) {
        return it->second.get();
    }
    
    // Load on demand
    if (failedLately(uuid) || !loadPageFromDisk(index)) {
        return nullptr;
    }
    
    // Use find() instead of [] to avoid inserting nullptr if something went wrong
    // (defensive programming - loadPageFromDisk should have inserted it)
    it = m_loadedPages.find(uuid);
    return it != m_loadedPages.end() ? it->second.get() : nullptr;
}

const Page* Document::page(int index) const
{
    // Bounds check
    if (index < 0 || index >= m_pageOrder.size()) {
        return nullptr;
    }
    
    QString uuid = m_pageOrder[index];
    
    // Check if already loaded
    auto it = m_loadedPages.find(uuid);
    if (it != m_loadedPages.end()) {
        return it->second.get();
    }
    
    // Load on demand
    if (failedLately(uuid) || !loadPageFromDisk(index)) {
        return nullptr;
    }
    
    // Use find() instead of at() to avoid potential std::out_of_range exception
    // (defensive programming - loadPageFromDisk should have inserted it)
    it = m_loadedPages.find(uuid);
    return it != m_loadedPages.end() ? it->second.get() : nullptr;
}

// ===== Paged Mode Lazy Loading Accessors (Phase O1.7) =====

bool Document::isPageLoaded(int index) const
{
    // Bounds check
    if (index < 0 || index >= m_pageOrder.size()) {
        return false;
    }
    QString uuid = m_pageOrder[index];
    return m_loadedPages.find(uuid) != m_loadedPages.end();
}

QVector<int> Document::loadedPageIndices() const
{
    QVector<int> result;
    result.reserve(static_cast<int>(m_loadedPages.size()));
    
    // Iterate through loaded pages and use cached UUID→index lookup
    // This is O(loaded) after cache is built (vs O(loaded * pageCount) before)
    for (const auto& [uuid, page] : m_loadedPages) {
        int idx = pageIndexByUuid(uuid);  // O(1) cached lookup
        if (idx >= 0) {
            result.append(idx);
        }
    }
    return result;
}

QString Document::pageUuidAt(int index) const
{
    if (index < 0 || index >= m_pageOrder.size()) {
        return QString();
    }
    return m_pageOrder[index];
}

QSizeF Document::pageSizeAt(int index) const
{
    // Bounds check
    if (index < 0 || index >= m_pageOrder.size()) {
        return QSizeF();
    }
    
    // Use cached metadata (avoids loading the full page)
    QString uuid = m_pageOrder[index];
    auto it = m_pageMetadata.find(uuid);
    if (it != m_pageMetadata.end()) {
        return it->second;
    }
    
    // Fallback: load the page and get its size
    const Page* p = page(index);
    return p ? p->size : QSizeF();
}

void Document::setPageSize(int index, const QSizeF& size)
{
    if (isReadOnly()) {
        return;
    }
    if (index < 0 || index >= m_pageOrder.size()) {
        return;
    }
    
    // Update the layout metadata so pageSizeAt() returns the new size
    QString uuid = m_pageOrder[index];
    notePageSize(uuid, size);
    
    // Update the actual page object if it is loaded in memory
    Page* p = page(index);
    if (p) {
        p->size = size;
        m_dirtyPages.insert(uuid);
    }
    
    markModified();
}

bool Document::loadPageFromDisk(int index) const
{
    const ContainerRequest request = pageRequest(index);
    return !request.bundlePath.isEmpty() && adoptPage(index, ContainerFile::read(request));
}

ContainerRequest Document::pageRequest(int index) const
{
    if (index < 0 || index >= m_pageOrder.size()) {
        return {};
    }
    return {m_bundlePath, m_pageOrder[index], {}, m_bundleWrites};
}

ContainerRequest Document::tileRequest(TileCoord coord) const
{
    return {m_bundlePath, QString(), coord, m_bundleWrites};
}

Document::Adoption Document::adopt(const ContainerRequest& request, ContainerFile&& file)
{
    if (request.bundlePath != m_bundlePath || request.bundleWrites != m_bundleWrites) {
        return Adoption::Outdated;
    }
    if (!request.isPage()) {
        if (isTileLoaded(request.tile) || !tileExistsOnDisk(request.tile)) {
            return Adoption::Outdated;
        }
        return adoptTile(request.tile, std::move(file)) ? Adoption::Loaded : Adoption::Failed;
    }
    const int index = pageIndexByUuid(request.uuid);
    if (index < 0 || isPageLoaded(index)) {
        return Adoption::Outdated;
    }
    return adoptPage(index, std::move(file)) ? Adoption::Loaded : Adoption::Failed;
}

bool Document::pageNeedsFile(int index) const
{
    if (!m_lazyLoadEnabled || index < 0 || index >= m_pageOrder.size() || isPageLoaded(index)) {
        return false;
    }
    return m_pagePdfIndex.find(m_pageOrder[index]) == m_pagePdfIndex.end()
        || QFile::exists(pageRequest(index).pathStem() + QStringLiteral(".json"));
}

bool Document::isPdfPageAt(int index) const
{
    return index >= 0 && index < m_pageOrder.size()
        && m_pagePdfIndex.find(m_pageOrder[index]) != m_pagePdfIndex.end();
}

bool Document::adoptPage(int index, ContainerFile&& file) const
{
    const QString uuid = m_pageOrder[index];
    if (file.status == ContainerFile::Status::Missing) {
        // File doesn't exist - check if we can synthesize a pristine PDF page
        auto pdfIt = m_pagePdfIndex.find(uuid);
        if (pdfIt != m_pagePdfIndex.end()) {
            // Synthesize pristine PDF page from manifest metadata
            auto page = std::make_unique<Page>();
            page->uuid = uuid;
            page->pageIndex = index;
            page->backgroundType = Page::BackgroundType::PDF;
            page->pdfPageNumber = pdfIt->second;
            // Resolve the page's PDF source (empty = primary).
            auto srcIt = m_pagePdfSource.find(uuid);
            const QString pageSourceId = (srcIt != m_pagePdfSource.end()) ? srcIt->second : QString();
            page->pdfSourceId = pageSourceId;
            
            // Get size from metadata
            auto sizeIt = m_pageMetadata.find(uuid);
            if (sizeIt != m_pageMetadata.end()) {
                page->size = sizeIt->second;
            } else {
                // Fallback to PDF page size if available (from the page's own source).
                // Bounds-check against the provider using the resolved (mini-PDF) index,
                // since bundled sources remap the original page number.
                const int providerPage = resolveSourcePageIndex(pageSourceId, pdfIt->second);
                if (providerPage >= 0 && providerPage < pdfPageCount(pageSourceId)) {
                    QSizeF pdfSize = pdfPageSize(pageSourceId, pdfIt->second);
                    qreal scale = 96.0 / 72.0;  // PDF points to 96 dpi
                    page->size = QSizeF(pdfSize.width() * scale, pdfSize.height() * scale);
                }
            }
            
            // Apply document defaults for colors/spacing
            page->backgroundColor = defaultBackgroundColor;
            page->gridColor = defaultGridColor;
            page->gridSpacing = defaultGridSpacing;
            page->lineSpacing = defaultLineSpacing;
            
            m_loadedPages[uuid] = std::move(page);
            
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "Synthesized pristine PDF page" << index << "(" << uuid.left(8) << ")";
#endif
            return true;
        }
        
        // Not a PDF page and file doesn't exist - actual error
        noteUnread(uuid, file);
        return false;
    }
    
    if (file.status == ContainerFile::Status::Broken) {
        noteUnread(uuid, file);
        return false;
    }
    
    m_unread.remove(uuid);
    auto page = Page::fromJson(file.json, std::move(file.layers));
    if (!page) {
        qWarning() << "Cannot load page: Page::fromJson failed";
        return false;
    }
    
    // Phase O2 (BF.3): Load image objects from assets folder.
    // Page::fromJson() only sets imagePath; it does NOT load the actual pixmap.
    // We must call loadImages() to load image files into memory for rendering.
    int imagesLoaded = page->loadImages(m_bundlePath, file.images);
    if (imagesLoaded > 0) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "adoptPage: Loaded" << imagesLoaded << "images for page" << index;
        #endif
    }
    
    Page* rawPagePtr = page.get();
    m_loadedPages[uuid] = std::move(page);
    
    // Load OCR sidecar data and materialize text objects
    applyOcrSidecar(rawPagePtr, file.ocr);
    materializeOcrTextObjects(rawPagePtr);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Loaded page" << index << "(" << uuid.left(8) << ") from disk";
#endif

    // Outline cache: in-memory page is now authoritative.
    refreshLinkOutlineFor(index);

    return true;
}

QByteArray Document::pageData(Page* page, bool forOldFormat) const
{
    page->noteChange();
    QJsonObject json = page->toJson();
    if (forOldFormat) {
        json[QStringLiteral("objects")] = page->objectsToJson(true);
    }
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

bool Document::writeBundleFile(const QString& file, const QByteArray& data) const
{
    const QString path = m_bundlePath + QLatin1Char('/') + file;
    BundleFile out(path);
    out.setDirectWriteFallback(false);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !out.open(QIODevice::WriteOnly)
        || out.write(data) != data.size() || !out.commit()) {
        qWarning() << "Cannot write" << path << out.errorString();
        return false;
    }
    return true;
}

bool Document::prepareToWrite()
{
    ++m_bundleWrites;  // whatever is being read may be outdated
    if (m_bundlePath.isEmpty() || isReadOnly()) {
        return false;
    }
    // JSON must never reference an asset whose background write has not
    // completed. A failed worker is retried synchronously from in-memory data.
    flushPendingImageWrites();
    // Files of an unfinished save would otherwise replace the ones written now
    return BundleSave::finish(m_bundlePath) && saveUnsavedImages(m_bundlePath) >= 0;
}

bool Document::savePage(int index)
{
    if (!prepareToWrite() || index < 0 || index >= m_pageOrder.size()) {
        return false;
    }
    
    QString uuid = m_pageOrder[index];
    auto it = m_loadedPages.find(uuid);
    if (it == m_loadedPages.end()) {
        return false;  // Not loaded, nothing to save
    }
    
    if (!writeBundleFile(QStringLiteral("pages/%1.json").arg(uuid), pageData(it->second.get(), m_oldFormat))) {
        return false;
    }
    
    // Save OCR sidecar file
    savePageOcr(uuid, it->second.get());
    
    // Clear dirty flag
    m_dirtyPages.erase(uuid);
    
    // Update metadata
    notePageSize(uuid, it->second->size);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Saved page" << index << "(" << uuid.left(8) << ") to disk";
#endif

    // Outline cache: disk + in-memory agree now; refresh from memory.
    refreshLinkOutlineFor(index);

    return true;
}

bool Document::saveDirtyContainers()
{
    if (!prepareToWrite()) {
        return false;
    }
    // Something may have been moved from one of them to another. Written one by
    // one, a crash in between would lose it.
    BundleSave save(m_bundlePath);
    if (isEdgeless()) {
        const std::set<TileCoord> dirty = m_dirtyTiles;
        for (const TileCoord& coord : dirty) {
            if (!isTileLoaded(coord)) {
                continue;
            }
            keepSavedVersion(QStringLiteral("tiles/") + tileKey(coord));
            if (!addTileTo(save, coord, m_bundlePath, m_oldFormat)) {
                return false;
            }
        }
        if (!save.commit()) {
            return false;
        }
        for (const TileCoord& coord : dirty) {
            if (isTileLoaded(coord)) {
                tileWasSaved(coord);
            }
        }
        return true;
    }
    const std::set<QString> dirty = m_dirtyPages;
    for (const QString& uuid : dirty) {
        const auto it = m_loadedPages.find(uuid);
        if (it == m_loadedPages.end()) {
            continue;
        }
        keepSavedVersion(QStringLiteral("pages/") + uuid);
        if (!addPageTo(save, uuid, it->second.get(), m_oldFormat)) {
            return false;
        }
    }
    if (!save.commit()) {
        return false;
    }
    for (const QString& uuid : dirty) {
        const auto it = m_loadedPages.find(uuid);
        if (it != m_loadedPages.end()) {
            m_dirtyPages.erase(uuid);
            notePageSize(uuid, it->second->size);
            refreshLinkOutlineFor(pageIndexByUuid(uuid));
        }
    }
    return true;
}

void Document::keepSavedVersion(const QString& stem)
{
    const QString folder = m_bundlePath + QLatin1Char('/') + QLatin1String(kUnsavedFolder) + QLatin1Char('/');
    for (const char* suffix : {".json", ".ocr.json"}) {
        const QString file = stem + QLatin1String(suffix);
        if (m_savedVersions.contains(file)) {
            continue;  // that is what was saved; the file is newer
        }
        const QString source = m_bundlePath + QLatin1Char('/') + file;
        const bool exists = QFile::exists(source);
        if (exists) {
            QDir().mkpath(QFileInfo(folder + file).absolutePath());
            QFile::remove(folder + file);
            if (!QFile::copy(source, folder + file)) {
                qWarning() << "Cannot keep the saved version of" << source;
                continue;  // "Discard" cannot bring it back, but nothing else suffers
            }
        }
        m_savedVersions.insert(file, exists);
    }
}

void Document::restoreSavedVersions(const QString& bundlePath)
{
    const QString folder = bundlePath + QLatin1Char('/') + QLatin1String(kUnsavedFolder);
    if (!m_savedVersions.isEmpty()) {
        BundleSave save(bundlePath);
        for (auto it = m_savedVersions.cbegin(); it != m_savedVersions.cend(); ++it) {
            if (it.value()) {
                save.copy(folder + QLatin1Char('/') + it.key(), it.key());
            } else {
                save.remove(it.key());
            }
        }
        if (!save.commit()) {
            qWarning() << "Cannot restore the saved version of" << bundlePath;
        }
        m_savedVersions.clear();
    }
    QDir(folder).removeRecursively();
}

void Document::discardUnsaved()
{
    m_discarded = true;
    // Nothing may be written any more until the document is gone
    m_dirtyPages.clear();
    m_dirtyTiles.clear();
    ++m_bundleWrites;
    if (!m_bundlePath.isEmpty()) {
        restoreSavedVersions(m_bundlePath);
    }
}

bool Document::addPageTo(BundleSave& save, const QString& uuid, Page* page, bool forOldFormat) const
{
    const QString stem = QStringLiteral("pages/") + uuid;
    return save.write(stem + QStringLiteral(".json"), pageData(page, forOldFormat))
        && addOcrTo(save, stem, page);
}

bool Document::addTileTo(BundleSave& save, TileCoord coord, const QString& oldBundlePath, bool forOldFormat)
{
    const QString stem = QStringLiteral("tiles/%1,%2").arg(coord.first).arg(coord.second);
    return takeInUnreadTile(coord, oldBundlePath) && save.write(stem + QStringLiteral(".json"), tileData(coord, forOldFormat))
        && addOcrTo(save, stem, m_tiles.at(coord).get());
}

bool Document::addOcrTo(BundleSave& save, const QString& stem, const Page* page)
{
    const QByteArray ocr = ocrData(page);
    if (ocr.isEmpty()) {
        save.remove(stem + QStringLiteral(".ocr.json"));
        return true;
    }
    return save.write(stem + QStringLiteral(".ocr.json"), ocr);
}

void Document::tileWasSaved(TileCoord coord)
{
    m_dirtyTiles.erase(coord);
    m_listChanged |= m_tileIndex.insert(coord).second;
    m_deletedTiles.erase(coord);  // it was emptied and has content again
    if (m_unread.remove(tileKey(coord)) > 0) {
        m_reachToUpdate.insert(coord);
    }
    // Outline cache: in-memory tile is authoritative and now saved.
    refreshLinkOutlineFor(coord);
}

void Document::evictPage(int index)
{
    if (index < 0 || index >= m_pageOrder.size()) {
        return;
    }
    
    QString uuid = m_pageOrder[index];
    auto it = m_loadedPages.find(uuid);
    if (it == m_loadedPages.end()) {
        return;  // Not loaded, nothing to evict
    }
    
    // Save if dirty
    if (m_dirtyPages.count(uuid) > 0) {
        if (!saveDirtyContainers()) {
            qWarning() << "Failed to save page before eviction" << index;
            return;  // Keep the authoritative in-memory page.
        }
    }
    
    // Remove from memory
    m_loadedPages.erase(it);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Evicted page" << index << "(" << uuid.left(8) << ") from memory";
#endif
}

void Document::markPageDirty(int index)
{
    if (index < 0 || index >= m_pageOrder.size()) {
        return;
    }
    QString uuid = m_pageOrder[index];
    m_dirtyPages.insert(uuid);
    markModified();
}

bool Document::isPageDirty(int index) const
{
    if (index < 0 || index >= m_pageOrder.size()) {
        return false;
    }
    QString uuid = m_pageOrder[index];
    return m_dirtyPages.count(uuid) > 0;
}

// =========================================================================
// UUID→Index Cache (Phase C.0.2)
// =========================================================================

void Document::rebuildUuidCache() const
{
    m_uuidToIndexCache.clear();
    
    // Build cache from m_pageOrder (no disk I/O needed)
    for (int i = 0; i < m_pageOrder.size(); i++) {
        const QString& uuid = m_pageOrder[i];
        if (!uuid.isEmpty()) {
            m_uuidToIndexCache[uuid] = i;
        }
    }
    
    m_uuidCacheDirty = false;
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Rebuilt UUID cache with" << m_uuidToIndexCache.size() << "entries";
#endif
}

int Document::pageIndexByUuid(const QString& uuid) const
{
    if (uuid.isEmpty()) {
        return -1;
    }
    
    if (m_uuidCacheDirty) {
        rebuildUuidCache();  // O(n) but only once per page change
    }
    
    return m_uuidToIndexCache.value(uuid, -1);  // O(1)
}

void Document::invalidateUuidCache()
{
    m_uuidCacheDirty = true;
    m_listChanged = true;
}

void Document::notePageSize(const QString& uuid, const QSizeF& size)
{
    QSizeF& known = m_pageMetadata[uuid];
    if (known != size) {
        known = size;
        m_listChanged = true;
    }
}

Page* Document::addPage()
{
    if (isReadOnly()) {
        return nullptr;
    }
    auto newPage = createDefaultPage();
    Page* pagePtr = newPage.get();
    
    // Use page's own UUID (generated in Page constructor)
    QString uuid = newPage->uuid;
    
    // Add to page order and metadata
    m_pageOrder.append(uuid);
    m_pageMetadata[uuid] = newPage->size;
    
    // Store in loaded pages
    m_loadedPages[uuid] = std::move(newPage);
    
    // Mark as dirty
    m_dirtyPages.insert(uuid);
    invalidateUuidCache();

    // Outline cache: new empty page contributes no entries, but keep the
    // cache consistent by explicitly registering the container.
    if (m_linkOutlineCacheReady) {
        m_pageOutline[static_cast<int>(m_pageOrder.size()) - 1] = {};
    }

    markModified();
    return pagePtr;
}

Page* Document::insertPage(int index)
{
    if (isReadOnly()) {
        return nullptr;
    }
    // Allow inserting at the end (index == size)
    if (index < 0 || index > m_pageOrder.size()) {
        return nullptr;
    }
    
    auto newPage = createDefaultPage();
    Page* pagePtr = newPage.get();
    
    // Use page's own UUID (generated in Page constructor)
    QString uuid = newPage->uuid;
    
    // Insert into page order
    m_pageOrder.insert(index, uuid);
    m_pageMetadata[uuid] = newPage->size;
    
    // Store in loaded pages
    m_loadedPages[uuid] = std::move(newPage);
    
    // Mark as dirty
    m_dirtyPages.insert(uuid);
    invalidateUuidCache();

    // Outline cache: shift all entries >= index up by one, then insert
    // an empty vector at `index` for the newcomer.
    if (m_linkOutlineCacheReady) {
        std::map<int, QVector<LinkOutlineEntry>> shifted;
        for (auto& kv : m_pageOutline) {
            const int newKey = (kv.first >= index) ? (kv.first + 1) : kv.first;
            QVector<LinkOutlineEntry> v = std::move(kv.second);
            if (newKey != kv.first) {
                for (auto& e : v) e.pageIndex = newKey;
            }
            shifted[newKey] = std::move(v);
        }
        shifted[index] = {};
        m_pageOutline = std::move(shifted);
    }

    markModified();
    return pagePtr;
}

Page* Document::addPageForPdf(int pdfPageIndex)
{
    auto newPage = createDefaultPage();
    
    // Configure for PDF background
    newPage->backgroundType = Page::BackgroundType::PDF;
    newPage->pdfPageNumber = pdfPageIndex;
    
    // Set page size from PDF (convert from 72 dpi to 96 dpi)
    if (isPdfLoaded() && pdfPageIndex >= 0 && pdfPageIndex < pdfPageCount()) {
        QSizeF pdfSize = pdfPageSize(pdfPageIndex);
        // PDF points are at 72 dpi, convert to 96 dpi
        qreal scale = 96.0 / 72.0;
        newPage->size = QSizeF(pdfSize.width() * scale, pdfSize.height() * scale);
    }
    
    // Use lazy loading mode from the start
    QString uuid = newPage->uuid;
    Page* pagePtr = newPage.get();
    
    m_pageOrder.append(uuid);
    m_pageMetadata[uuid] = newPage->size;
    m_pagePdfIndex[uuid] = pdfPageIndex;  // Track PDF page mapping
    m_loadedPages[uuid] = std::move(newPage);
    m_dirtyPages.insert(uuid);
    invalidateUuidCache();

    if (m_linkOutlineCacheReady) {
        m_pageOutline[static_cast<int>(m_pageOrder.size()) - 1] = {};
    }

    markModified();
    return pagePtr;
}

bool Document::removePage(int index)
{
    if (isReadOnly()) {
        return false;
    }
    // Cannot remove if index invalid
    if (index < 0 || index >= m_pageOrder.size()) {
        return false;
    }
    
    // Cannot remove the last page
    if (m_pageOrder.size() <= 1) {
        return false;
    }
    
    QString uuid = m_pageOrder[index];
    
    // Remove from page order
    m_pageOrder.removeAt(index);
    
    // Evict from memory if loaded
    m_loadedPages.erase(uuid);
    
    // Remove from dirty tracking
    m_dirtyPages.erase(uuid);
    
    // Remove metadata
    m_pageMetadata.erase(uuid);
    
    // Remove PDF page index tracking
    m_pagePdfIndex.erase(uuid);
    m_pagePdfSource.erase(uuid);
    
    // Track for deletion on next save
    m_deletedPages.insert(uuid);
    noteDeleted(m_gonePages, uuid);
    
    invalidateUuidCache();

    // Outline cache: drop the page's contribution and renumber subsequent
    // entries down by 1 (dropLinkOutlineFor does both).
    dropLinkOutlineFor(index);

    markModified();
    return true;
}

bool Document::restorePageFromSnapshot(int index, const QJsonObject& pageJson)
{
    if (isReadOnly()) {
        return false;
    }
    // Allow reinserting at the end (index == size).
    if (index < 0 || index > static_cast<int>(m_pageOrder.size())) {
        return false;
    }

    auto page = Page::fromJson(pageJson);
    if (!page) {
        return false;
    }

    const QString uuid = page->uuid;

    // Reinsert into page order at the requested position.
    m_pageOrder.insert(index, uuid);

    // Restore metadata + PDF-source mappings from the page's own fields.
    m_pageMetadata[uuid] = page->size;
    if (page->pdfPageNumber >= 0) {
        m_pagePdfIndex[uuid] = page->pdfPageNumber;
        if (!page->pdfSourceId.isEmpty()) {
            m_pagePdfSource[uuid] = page->pdfSourceId;
        }
    }

    // Cancel any pending on-disk deletion scheduled by removePage().
    m_deletedPages.erase(uuid);

    // Load images from the bundle. Unsaved images survive via the base64
    // fallback embedded in Page::toJson().
    if (!m_bundlePath.isEmpty()) {
        page->loadImages(m_bundlePath);
    }

    // Store the live page and mark it dirty so it re-persists on save.
    m_loadedPages[uuid] = std::move(page);
    m_dirtyPages.insert(uuid);

    invalidateUuidCache();

    // Outline cache: open a slot at `index` (shift entries >= index up by one,
    // mirroring insertPage()), then repopulate the restored page's own links.
    if (m_linkOutlineCacheReady) {
        std::map<int, QVector<LinkOutlineEntry>> shifted;
        for (auto& kv : m_pageOutline) {
            const int newKey = (kv.first >= index) ? (kv.first + 1) : kv.first;
            QVector<LinkOutlineEntry> v = std::move(kv.second);
            if (newKey != kv.first) {
                for (auto& e : v) e.pageIndex = newKey;
            }
            shifted[newKey] = std::move(v);
        }
        m_pageOutline = std::move(shifted);
        refreshLinkOutlineFor(index);
    }

    markModified();
    return true;
}

// =========================================================================
// Cross-document page import (Plan B)
// =========================================================================

QJsonObject Document::regeneratePageIds(const QJsonObject& pageJson,
                                        QHash<QString, QString>& pageMap,
                                        QHash<QString, QString>& objMap) const
{
    QJsonObject out = pageJson;

    // New page uuid. If importPagesFrom pre-assigned one (pass 1), reuse it so
    // in-set link targets can be remapped regardless of page order; otherwise
    // generate a fresh one (Plan B single-page behavior).
    const QString oldPageUuid = out.value("uuid").toString();
    QString newPageUuid;
    auto pageIt = pageMap.find(oldPageUuid);
    if (!oldPageUuid.isEmpty() && pageIt != pageMap.end()) {
        newPageUuid = pageIt.value();
    } else {
        newPageUuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!oldPageUuid.isEmpty()) {
            pageMap.insert(oldPageUuid, newPageUuid);
        }
    }
    out["uuid"] = newPageUuid;

    // New layer ids. Stroke ids are intentionally preserved: they are
    // cross-document-unique UUIDs, are effectively page-scoped (OCR suppression
    // and undo are keyed per page), and keeping them preserves locked-OCR
    // sourceStrokeIds linkage without any remap.
    QHash<QString, QString> layerMap;
    QJsonArray layers = out.value("layers").toArray();
    for (int i = 0; i < layers.size(); ++i) {
        QJsonObject layer = layers[i].toObject();
        const QString newId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        layerMap.insert(layer.value("id").toString(), newId);
        layer["id"] = newId;
        layers[i] = layer;
    }
    out["layers"] = layers;
    
    // What happened to the original is not what happened to the copy
    for (const char* field : {Revision::kNumber, Revision::kBy, Revision::kAt, "deleted"}) {
        out.remove(QLatin1String(field));
    }

    // New object ids.
    QJsonArray objects = out.value("objects").toArray();
    for (int i = 0; i < objects.size(); ++i) {
        QJsonObject obj = objects[i].toObject();
        const QString oldId = obj.value("id").toString();
        const QString newId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        obj["id"] = newId;
        if (obj.contains("layer")) {
            obj["layer"] = layerMap.value(obj.value("layer").toString());
        }
        if (!oldId.isEmpty()) {
            objMap.insert(oldId, newId);
        }
        objects[i] = obj;
    }
    out["objects"] = objects;

    return out;
}

bool Document::takeAsset(const QString& file, const QString& source,
                         const std::optional<QByteArray>& data)
{
    if (!BundleAssets::isInside(file)) {
        return false;
    }
    if (m_bundlePath.isEmpty()) {
        if (!m_waitingAssets.contains(file)) {
            QFile in(source);
            if (!data && !in.open(QIODevice::ReadOnly)) {
                return false;
            }
            m_waitingAssets.insert(file, data ? *data : in.readAll());
        }
        return true;
    }
    if (QFile::exists(m_bundlePath + QLatin1Char('/') + file)) {
        return true;
    }
    if (data) {
        return writeBundleFile(file, *data);
    }
    const QString target = m_bundlePath + QLatin1Char('/') + file;
    return QFile::exists(source) && QDir().mkpath(QFileInfo(target).absolutePath())
        && BundleSave::copyFile(source, target);
}

void Document::copyAssets(const Document& srcDoc, const QJsonObject& pageJson)
{
    const QStringList files = BundleAssets::of(pageJson);
    for (const QString& file : files) {
        // Missing ones were missing before. An image that isn't written yet is
        // in the JSON itself.
        const auto waiting = srcDoc.m_waitingAssets.constFind(file);
        const auto data = waiting == srcDoc.m_waitingAssets.cend()
            ? std::nullopt : std::optional<QByteArray>(*waiting);
        if (!takeAsset(file, srcDoc.m_bundlePath + QLatin1Char('/') + file, data)) {
            qWarning() << "Cannot copy" << file << "of" << srcDoc.m_bundlePath;
        }
    }
}

QString Document::ensureImportedPdfSourceId(Document* srcDoc, const QString& originSourceId)
{
    if (!srcDoc) {
        return QString();
    }

    const PdfSource* os = srcDoc->pdfSourceById(originSourceId);
    if (!os) {
        return QString();  // Origin source unresolved; page stays blank.
    }

    // Reference the origin's ORIGINAL external PDF, never its bundled mini-PDF:
    // imported pages keep their original page numbers, so pointing at a compact
    // mini-PDF (a subset, re-indexed) would make them render out of range. Identity
    // (hash+size) still dedups against a matching full PDF already in this document
    // (e.g. the destination's own copy), and if no local file exists the page shows
    // a relink prompt instead of looping on an unrenderable reference.
    const QString path = os->path;
    const QString hash = os->hash;
    const qint64 size = os->size;
    const int pageCount = os->pageCount;

    // Broken/dismissed origin with neither identity nor path: nothing to
    // reference. Leave the page unresolved (blank) rather than registering a
    // junk empty source that would accumulate in pdf_sources on every import.
    if (hash.isEmpty() && path.isEmpty()) {
        return QString();
    }

    QString destId;
    if (!hash.isEmpty()) {
        // registerSource dedups by hash+size, returning an existing id on match.
        destId = registerSource(path, hash, size, /*bundled*/ false, pageCount);
    } else {
        // Hashless origin (e.g. legacy doc): dedup on absolute path so repeated
        // imports of the same file don't proliferate sources.
        for (const PdfSource& s : m_pdfSources) {
            if (!s.path.isEmpty() && s.path == path) {
                destId = s.id;
                break;
            }
        }
        if (destId.isEmpty()) {
            destId = registerSource(path, hash, size, /*bundled*/ false, pageCount);
        }
    }

    // A page that deduped onto the document's own base (primary) PDF must carry an
    // empty source id: unreferencedSourceIds() only counts empty-id pages as
    // referencing the primary, so an explicit primary id would cause it to be pruned
    // on save. Imported sources are non-primary, so they keep their explicit id and
    // get materialized into a mini-PDF rather than promoted to the main PDF.
    const PdfSource* dst = pdfSourceById(destId);
    if (dst && dst->primary) {
        return QString();
    }
    return destId;
}

void Document::remapImportedPdfSource(QJsonObject& pageJson, Document* srcDoc)
{
    if (pageJson.value("backgroundType").toInt(0) !=
        static_cast<int>(Page::BackgroundType::PDF)) {
        return;
    }
    if (pageJson.value("pdfPageNumber").toInt(-1) < 0) {
        return;
    }

    const QString originId = pageJson.value("pdfSourceId").toString();
    const QString destId = ensureImportedPdfSourceId(srcDoc, originId);

    if (destId.isEmpty()) {
        // Primary or unresolved: match how Page::toJson omits the key for primary
        // pages, and clear any stale origin id.
        pageJson.remove("pdfSourceId");
    } else {
        pageJson["pdfSourceId"] = destId;
    }
}

void Document::remapImportedLinkTargets(QJsonObject& pageJson,
                                        const QHash<QString, QString>& pageUuidMap) const
{
    QJsonArray objects = pageJson.value("objects").toArray();
    bool objectsChanged = false;

    for (int i = 0; i < objects.size(); ++i) {
        QJsonObject obj = objects[i].toObject();
        if (obj.value("type").toString() != QStringLiteral("link")) {
            continue;
        }

        QJsonArray slotArr = obj.value("slots").toArray();
        bool slotsChanged = false;

        for (int j = 0; j < slotArr.size(); ++j) {
            QJsonObject slot = slotArr[j].toObject();
            if (slot.value("type").toString() != QStringLiteral("position")) {
                continue;  // url / markdown / empty are left untouched.
            }

            if (slot.value("edgeless").toBool()) {
                // Edgeless tile coordinates cannot be validly remapped into
                // another document: make the slot inert.
                slotArr[j] = QJsonObject{{"type", "empty"}};
                slotsChanged = true;
                continue;
            }

            const QString targetUuid = slot.value("pageUuid").toString();
            auto it = pageUuidMap.find(targetUuid);
            if (it != pageUuidMap.end()) {
                // Target page is inside the copied set: repoint to its new uuid.
                slot["pageUuid"] = it.value();
                slotArr[j] = slot;
            } else {
                // Target is outside the set / another document: make inert but
                // keep the LinkObject itself (description, icon, other slots).
                slotArr[j] = QJsonObject{{"type", "empty"}};
            }
            slotsChanged = true;
        }

        if (slotsChanged) {
            obj["slots"] = slotArr;
        }

        // A highlight's source range points at the page it lives on, which is
        // by definition in the copy set, so it normally maps cleanly. The rects
        // are the rendering truth and must survive regardless: an unresolvable
        // range is marked stale (Adjust falls back to drag-redefine) rather
        // than dropping the highlight.
        bool regionChanged = false;
        if (obj.contains(QStringLiteral("region"))) {
            QJsonObject region = obj.value("region").toObject();
            if (region.contains(QStringLiteral("sourceRange"))) {
                QJsonObject range = region.value("sourceRange").toObject();
                const QString targetUuid = range.value("pageUuid").toString();

                if (!targetUuid.isEmpty()) {
                    auto it = pageUuidMap.find(targetUuid);
                    if (it != pageUuidMap.end()) {
                        range["pageUuid"] = it.value();
                    } else {
                        range.remove(QStringLiteral("pageUuid"));
                        range["stale"] = true;
                    }
                    region["sourceRange"] = range;
                    obj["region"] = region;
                    regionChanged = true;
                }
            }
        }

        if (slotsChanged || regionChanged) {
            objects[i] = obj;
            objectsChanged = true;
        }
    }

    if (objectsChanged) {
        pageJson["objects"] = objects;
    }
}

PageImportResult Document::importPagesFrom(Document* srcDoc, const QStringList& srcPageUuids, int destIndex)
{
    if (isReadOnly()) {
        return {};
    }
    PageImportResult result;
    if (!srcDoc || srcPageUuids.isEmpty()) {
        return result;
    }

    // Clamp the insertion point into [0, pageCount()].
    const int maxIndex = static_cast<int>(m_pageOrder.size());
    if (destIndex < 0) destIndex = 0;
    if (destIndex > maxIndex) destIndex = maxIndex;

    // Validate + preserve order, dropping duplicates: a repeated uuid would be
    // assigned the same pre-seeded page uuid in pass 1 and then copied twice in
    // pass 2, inserting two pages that share one uuid and corrupting page order.
    QStringList validUuids;
    QSet<QString> seenUuids;
    for (const QString& u : srcPageUuids) {
        if (!seenUuids.contains(u) && srcDoc->pageIndexByUuid(u) >= 0) {
            seenUuids.insert(u);
            validUuids.append(u);
        }
    }
    if (validUuids.isEmpty()) {
        return result;
    }

    // Pass 1: pre-assign every new page uuid so in-set link targets can be
    // remapped regardless of page order (a link on the first page may target
    // the last page). regeneratePageIds reuses these pre-seeded mappings.
    for (const QString& u : validUuids) {
        result.pageUuidMap.insert(u, QUuid::createUuid().toString(QUuid::WithoutBraces));
    }

    // Pass 2: per-page deep copy.
    int inserted = 0;
    for (const QString& srcUuid : validUuids) {
        Page* srcPage = srcDoc->page(srcDoc->pageIndexByUuid(srcUuid));  // Loads page + images.
        if (!srcPage) {
            continue;
        }

        // Serialize the source page. Persisted images serialize as imagePath +
        // imageHash; unsaved images embed base64 (recovery fallback).
        QJsonObject json = srcPage->toJson();

        // The files it uses, BEFORE insertion, so that restorePageFromSnapshot's
        // loadImages() finds them. Their names stay, so nothing has to point to
        // new ones.
        copyAssets(*srcDoc, json);

        // Plan B-pdf: resolve the page's PDF source into THIS document's registry
        // (dedup by identity, else register an external reference) and rewrite
        // its pdfSourceId so the copied page renders in the destination.
        remapImportedPdfSource(json, srcDoc);

        // Regenerate ids so the copy is fully independent of the source (reuses
        // the page uuid pre-assigned in pass 1).
        QJsonObject finalJson = regeneratePageIds(json, result.pageUuidMap, result.objectIdMap);

        // Plan B-links: remap position-link targets (in-set -> new page uuid;
        // out-of-set / edgeless -> inert). Runs after regen because the full
        // pageUuidMap is now known.
        remapImportedLinkTargets(finalJson, result.pageUuidMap);

        if (restorePageFromSnapshot(destIndex + inserted, finalJson)) {
            if (result.destStartIndex < 0) {
                result.destStartIndex = destIndex;
            }
            result.insertedPageJson.append(finalJson);
            ++inserted;
        }
    }

    if (!result.insertedPageJson.isEmpty()) {
        markModified();
    }
    return result;
}

bool Document::movePage(int from, int to)
{
    if (isReadOnly()) {
        return false;
    }
    int count = static_cast<int>(m_pageOrder.size());
    
    // Validate indices
    if (from < 0 || from >= count || to < 0 || to >= count) {
        return false;
    }
    
    // No-op if same position
    if (from == to) {
        return true;
    }
    
    // Just reorder the UUID list - no file changes needed!
    QString uuid = m_pageOrder[from];
    m_pageOrder.removeAt(from);
    m_pageOrder.insert(to, uuid);
    
    invalidateUuidCache();

    // Outline cache: page indices are re-keyed; rebuild the map by
    // remapping old → new indices.  Cheap because values are moved, not
    // recomputed.
    if (m_linkOutlineCacheReady) {
        const int lo = qMin(from, to);
        const int hi = qMax(from, to);
        std::map<int, QVector<LinkOutlineEntry>> remapped;
        for (auto& kv : m_pageOutline) {
            int oldIdx = kv.first;
            int newIdx = oldIdx;
            if (oldIdx < lo || oldIdx > hi) {
                newIdx = oldIdx;
            } else if (oldIdx == from) {
                newIdx = to;
            } else if (from < to) {   // moved forward: pages in (from, to] shift left
                newIdx = oldIdx - 1;
            } else {                  // moved backward: pages in [to, from) shift right
                newIdx = oldIdx + 1;
            }
            QVector<LinkOutlineEntry> v = std::move(kv.second);
            if (newIdx != oldIdx) {
                for (auto& e : v) e.pageIndex = newIdx;
            }
            remapped[newIdx] = std::move(v);
        }
        m_pageOutline = std::move(remapped);
    }

    markModified();
    return true;
}

Page* Document::edgelessPage()
{
    if (mode != Mode::Edgeless) {
        return nullptr;
    }
    
    // For compatibility, return origin tile (0,0)
    // Creates it if doesn't exist
    return getOrCreateTile(0, 0);
}

const Page* Document::edgelessPage() const
{
    if (mode != Mode::Edgeless) {
        return nullptr;
    }
    // Const version uses getTile (doesn't create)
    return getTile(0, 0);
}

void Document::ensureMinimumPages()
{
    // Check if we already have pages
    if (!m_pageOrder.isEmpty()) {
        return;
    }
    
    auto newPage = createDefaultPage();
    
    // For edgeless mode, mark the page as unbounded
    if (mode == Mode::Edgeless) {
        // Edgeless pages have no fixed size (effectively infinite)
        // We use a large default but it can extend beyond
        newPage->size = QSizeF(4096, 4096);
    }
    
    // Use lazy loading mode from the start
    QString uuid = newPage->uuid;
    m_pageOrder.append(uuid);
    m_pageMetadata[uuid] = newPage->size;
    m_loadedPages[uuid] = std::move(newPage);
    m_dirtyPages.insert(uuid);
    invalidateUuidCache();
}

void Document::createPagesForPdf()
{
    // Clear existing pages (lazy loading structures)
    m_pageOrder.clear();
    m_pageMetadata.clear();
    m_pagePdfIndex.clear();
    m_pagePdfSource.clear();
    m_loadedPages.clear();
    m_dirtyPages.clear();
    invalidateUuidCache();

    // Outline cache is keyed by page index; wiping the order invalidates
    // every entry, so rebuild from scratch on next enumerate.
    clearLinkOutlineCache();
    
    if (!isPdfLoaded()) {
        // No PDF loaded, create a single default page
        ensureMinimumPages();
        return;
    }
    
    // Create one page per PDF page
    int count = pdfPageCount();
    m_pageOrder.reserve(count);
    
    for (int i = 0; i < count; ++i) {
        addPageForPdf(i);
    }
    
    // Ensure at least one page
    if (m_pageOrder.isEmpty()) {
        ensureMinimumPages();
    }
    
    // Don't mark as modified since this is initial creation
    modified = false;
}

std::unique_ptr<Page> Document::createDefaultPage()
{
    auto page = std::make_unique<Page>();
    
    // Apply document defaults
    page->size = defaultPageSize;
    page->backgroundType = defaultBackgroundType;
    page->backgroundColor = defaultBackgroundColor;
    page->gridColor = defaultGridColor;
    page->gridSpacing = defaultGridSpacing;
    page->lineSpacing = defaultLineSpacing;
    
    return page;
}

void Document::loadAllEvictedTiles()
{
    // CR-L13: Load all tiles that exist on disk but aren't in memory.
    // This ensures destructive layer operations affect ALL tiles.
    
    if (!m_lazyLoadEnabled) {
        return;  // No evicted tiles if lazy loading isn't enabled
    }
    
    // Copy tile index since loadTileFromDisk modifies m_tiles
    std::set<TileCoord> tilesToLoad;
    for (const auto& coord : m_tileIndex) {
        if (m_tiles.find(coord) == m_tiles.end()) {
            tilesToLoad.insert(coord);
        }
    }
    
    if (!tilesToLoad.empty()) {
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "CR-L13: Loading" << tilesToLoad.size() << "evicted tiles for layer operation";
#endif
    }
    
    for (const auto& coord : tilesToLoad) {
        loadTileFromDisk(coord);
    }
}

// =========================================================================
// Edgeless Tile Management (Phase E1)
// =========================================================================

Document::TileCoord Document::tileCoordForPoint(QPointF docPt) const
{
    int tx = static_cast<int>(std::floor(docPt.x() / EDGELESS_TILE_SIZE));
    int ty = static_cast<int>(std::floor(docPt.y() / EDGELESS_TILE_SIZE));
    return {tx, ty};
}

Page* Document::getTile(int tx, int ty) const
{
    TileCoord coord(tx, ty);
    
    // 1. Check if already in memory
    auto it = m_tiles.find(coord);
    if (it != m_tiles.end()) {
        return it->second.get();
    }
    
    // 2. If lazy loading enabled, try to load from disk
    // m_tiles is mutable, so this works on const Document
    if (m_lazyLoadEnabled && m_tileIndex.count(coord) > 0
        && (m_unread.isEmpty() || !failedLately(tileKey(coord)))) {
        if (loadTileFromDisk(coord)) {
            // Phase 5.6.5: No sync needed - loadTileFromDisk reconstructs layers from manifest
            return m_tiles.at(coord).get();
        }
    }
    
    // 3. Tile doesn't exist
    return nullptr;
}

Page* Document::getOrCreateTile(int tx, int ty)
{
    TileCoord coord(tx, ty);
    
    // 1. Check if already in memory
    auto it = m_tiles.find(coord);
    if (it != m_tiles.end()) {
        return it->second.get();
    }
    
    // 2. If lazy loading enabled, try to load from disk
    if (m_lazyLoadEnabled && m_tileIndex.count(coord) > 0) {
        if (loadTileFromDisk(coord)) {
            // Phase 5.6.5: No sync needed - loadTileFromDisk reconstructs layers from manifest
            return m_tiles.at(coord).get();
        }
    }
    
    // 3. Create new tile
    auto tile = std::make_unique<Page>();
    tile->size = QSizeF(EDGELESS_TILE_SIZE, EDGELESS_TILE_SIZE);
    tile->backgroundType = defaultBackgroundType;
    tile->backgroundColor = defaultBackgroundColor;
    tile->gridColor = defaultGridColor;
    tile->gridSpacing = defaultGridSpacing;
    tile->lineSpacing = defaultLineSpacing;
    
    // CR-8: Removed tile coord storage in pageIndex/pdfPageNumber - it was never read.
    // Tile coordinate is already the map key, no need to duplicate in Page.
    
    // Phase 5.6.6: Initialize tile layer structure from manifest
    if (isEdgeless() && !m_edgelessLayers.empty()) {
        tile->vectorLayers.clear();  // Clear default layer from Page constructor
        for (const auto& layerDef : m_edgelessLayers) {
            auto layer = std::make_unique<VectorLayer>(layerDef.name);
            layer->id = layerDef.id;
            layer->visible = layerDef.visible;
            layer->opacity = layerDef.opacity;
            layer->locked = layerDef.locked;
            tile->vectorLayers.push_back(std::move(layer));
        }
        tile->activeLayerIndex = m_edgelessActiveLayerIndex;
    }
    
    auto [insertIt, inserted] = m_tiles.emplace(coord, std::move(tile));
    ++m_tileLoadVersion;

    // Mark new tile as dirty (needs saving)
    m_dirtyTiles.insert(coord);
    m_reachToUpdate.insert(coord);
    markModified();
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Document: Created tile at (" << tx << "," << ty << ") total tiles:" << m_tiles.size();
#endif
    
    return insertIt->second.get();
}

QVector<Document::TileCoord> Document::tilesInRect(QRectF docRect) const
{
    QVector<TileCoord> result;
    
    // Calculate tile range
    int minTx = static_cast<int>(std::floor(docRect.left() / EDGELESS_TILE_SIZE));
    int maxTx = static_cast<int>(std::floor(docRect.right() / EDGELESS_TILE_SIZE));
    int minTy = static_cast<int>(std::floor(docRect.top() / EDGELESS_TILE_SIZE));
    int maxTy = static_cast<int>(std::floor(docRect.bottom() / EDGELESS_TILE_SIZE));
    
    // Return all coordinates in range (even if tiles don't exist yet)
    for (int ty = minTy; ty <= maxTy; ++ty) {
        for (int tx = minTx; tx <= maxTx; ++tx) {
            result.append({tx, ty});
        }
    }
    
    return result;
}

QVector<Document::TileCoord> Document::allTileCoords() const
{
    QVector<TileCoord> result;
    result.reserve(static_cast<int>(m_tiles.size()));
    
    for (const auto& pair : m_tiles) {
        result.append(pair.first);
    }
    
    return result;
}

void Document::removeTileIfEmpty(int tx, int ty)
{
    TileCoord coord(tx, ty);
    auto it = m_tiles.find(coord);
    
    if (it == m_tiles.end()) {
        return;  // Tile doesn't exist in memory
    }
    
    Page* tile = it->second.get();
    
    // Use Page::hasContent() to check if tile has any strokes or objects
    if (!tile->hasContent() && !tile->hasUnknown()) {
        if (m_unread.contains(tileKey(coord))) {
            // Its file has content, which could not be read. Only what was drawn
            // here meanwhile is gone.
            m_tiles.erase(it);
            m_dirtyTiles.erase(coord);
            ++m_tileLoadVersion;
            markModified();
            return;
        }
        // Remove from memory
        m_tiles.erase(it);
        ++m_tileLoadVersion;
        m_reachToUpdate.erase(coord);
        m_reachSeen.insert(coord);
        m_reach.set(coord, {});

        // Remove from dirty tracking (don't need to save an empty tile)
        m_dirtyTiles.erase(coord);
        
        // Track for deletion from disk on next saveBundle()
        // If tile was in m_tileIndex, it exists on disk and needs deletion
        if (m_tileIndex.count(coord) > 0) {
            m_deletedTiles.insert(coord);
            m_tileIndex.erase(coord);
            noteDeleted(m_goneTiles, tileKey(coord));
            m_listChanged = true;
        }

        // Outline cache: tile no longer exists in any form.
        dropLinkOutlineFor(coord);

        markModified();
        
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "Document: Removed empty tile at (" << tx << "," << ty << ") remaining tiles:" << m_tiles.size();
#endif
    }
}

// =========================================================================
// Objects that reach into other tiles
// =========================================================================

void Document::updateReach() const
{
    for (const TileCoord& coord : m_reachToUpdate) {
        const auto tile = m_tiles.find(coord);
        if (tile == m_tiles.end()) {
            continue;
        }
        TileReach::Span span = TileReach::of(*tile->second);
        if (!m_unread.isEmpty() && m_unread.contains(tileKey(coord))) {
            // There is more in its file than was put here meanwhile
            const TileReach::Span listed = m_reach.at(coord);
            span = {std::max(span.left, listed.left), std::max(span.top, listed.top),
                    std::max(span.right, listed.right), std::max(span.bottom, listed.bottom)};
        }
        m_reachSeen.insert(coord);
        if (m_reach.set(coord, span) && m_reachKnown) {
            m_listChanged = true;
        }
    }
    m_reachToUpdate.clear();
}

QVector<Document::TileCoord> Document::tilesReachingInto(const QRectF& docRect) const
{
    updateReach();
    constexpr qreal margin = TileReach::kMargin;
    const QRectF rect = docRect.normalized().adjusted(-margin, -margin, margin, margin);
    return m_reach.into(tileCoordForPoint(rect.topLeft()), tileCoordForPoint(rect.bottomRight()));
}

Document::ReachCheck Document::reachToCheck() const
{
    ReachCheck check;
    check.bundlePath = m_bundlePath;
    check.tiles = QVector<TileCoord>(m_tileIndex.cbegin(), m_tileIndex.cend());
    if (m_reachKnown) {
        check.newerThan = QFileInfo(NotebookFile::currentPath(m_bundlePath)).lastModified();
    }
    return check;
}

void Document::ReachCheck::run(const std::atomic_bool& cancelled)
{
    complete = true;
    for (const TileCoord& coord : std::as_const(tiles)) {
        if (cancelled) {
            complete = false;
            return;
        }
        QFile file(BundleSave::currentPath(
            bundlePath, QStringLiteral("tiles/%1.json").arg(tileKey(coord))));
        if (newerThan.isValid() && QFileInfo(file).lastModified() <= newerThan) {
            continue;
        }
        if (!file.open(QIODevice::ReadOnly)) {
            complete = complete && !file.exists();  // in use: next time
            continue;
        }
        const QByteArray data = file.readAll();
        file.close();
        // Most tiles have only strokes, and nearly all the time goes into those
        TileReach::Span span;
        if (data.contains("\"objects\"")) {
            span = TileReach::of(QJsonDocument::fromJson(data).object());
        }
        found[coord] = span;
    }
}

bool Document::takeReach(const ReachCheck& check)
{
    if (check.bundlePath != m_bundlePath) {
        return false;
    }
    bool changed = false;
    for (const auto& [coord, span] : check.found) {
        if (m_tileIndex.count(coord) > 0 && m_reachSeen.count(coord) == 0
            && m_reachToUpdate.count(coord) == 0) {
            changed |= m_reach.set(coord, span);
        }
    }
    if (check.complete && !m_reachKnown) {
        m_reachKnown = true;
        m_listChanged = true;
    }
    m_listChanged |= changed;
    return changed;
}

// =========================================================================
// Bookmarks (Task 1.2.6)
// =========================================================================

QVector<Document::Bookmark> Document::getBookmarks() const
{
    QVector<Bookmark> result;
    
    int count = pageCount();
    for (int i = 0; i < count; ++i) {
        const Page* p = page(i);
        if (p && p->isBookmarked) {
            result.append({i, p->bookmarkLabel});
        }
    }
    
    return result;
}

void Document::setBookmark(int pageIndex, const QString& label)
{
    if (isReadOnly()) {
        return;
    }
    Page* p = page(pageIndex);
    if (!p) return;
    
    p->isBookmarked = true;
    
    if (label.isEmpty()) {
        // Generate default label
        p->bookmarkLabel = QStringLiteral("Bookmark %1").arg(pageIndex + 1);
    } else {
        p->bookmarkLabel = label;
    }
    
    markModified();
}

void Document::removeBookmark(int pageIndex)
{
    if (isReadOnly()) {
        return;
    }
    Page* p = page(pageIndex);
    if (!p || !p->isBookmarked) return;
    
    p->isBookmarked = false;
    p->bookmarkLabel.clear();
    markModified();
}

bool Document::hasBookmark(int pageIndex) const
{
    const Page* p = page(pageIndex);
    return p && p->isBookmarked;
}

QString Document::bookmarkLabel(int pageIndex) const
{
    const Page* p = page(pageIndex);
    if (!p || !p->isBookmarked) return QString();
    return p->bookmarkLabel;
}

int Document::nextBookmark(int fromPage) const
{
    int count = pageCount();
    if (count == 0) return -1;
    
    // Search from fromPage+1 to end
    for (int i = fromPage + 1; i < count; ++i) {
        const Page* p = page(i);
        if (p && p->isBookmarked) {
            return i;
        }
    }
    
    // Wrap around: search from 0 to fromPage
    for (int i = 0; i <= fromPage && i < count; ++i) {
        const Page* p = page(i);
        if (p && p->isBookmarked) {
            return i;
        }
    }
    
    return -1; // No bookmarks found
}

int Document::prevBookmark(int fromPage) const
{
    int count = pageCount();
    if (count == 0) return -1;
    
    // Search from fromPage-1 down to 0
    for (int i = fromPage - 1; i >= 0; --i) {
        const Page* p = page(i);
        if (p && p->isBookmarked) {
            return i;
        }
    }
    
    // Wrap around: search from end down to fromPage
    for (int i = count - 1; i >= fromPage && i >= 0; --i) {
        const Page* p = page(i);
        if (p && p->isBookmarked) {
            return i;
        }
    }
    
    return -1; // No bookmarks found
}

bool Document::toggleBookmark(int pageIndex, const QString& label)
{
    if (hasBookmark(pageIndex)) {
        removeBookmark(pageIndex);
        return false; // Removed
    } else {
        setBookmark(pageIndex, label);
        return true; // Added
    }
}

int Document::bookmarkCount() const
{
    int result = 0;
    int count = pageCount();
    for (int i = 0; i < count; ++i) {
        const Page* p = page(i);
        if (p && p->isBookmarked) {
            ++result;
        }
    }
    return result;
}

// =========================================================================
// Serialization (Task 1.2.7)
// =========================================================================

QJsonObject Document::toJson() const
{
    QJsonObject obj = m_unknown;
    
    obj["format"] = NotebookFile::kFormat;
    obj["draft"] = NotebookFile::kDraft;
    
    // Identity
    obj["id"] = id;
    obj["name"] = name;
    obj["author"] = author;
    obj["created"] = created.toString(Qt::ISODate);
    
    // Mode
    obj["mode"] = modeToString(mode);
    
    // Where the PDFs are on this device is not part of the notebook, see viewToJson()
    if (!m_pdfSources.empty()) {
        QJsonArray pdfs;
        for (const PdfSource& s : m_pdfSources) {
            QJsonObject sObj = s.unknown;
            sObj["id"] = s.id;
            if (s.primary) sObj["primary"] = true;
            if (!s.path.isEmpty()) sObj["name"] = QFileInfo(s.path).fileName();
            // Absolute if the PDF is on another drive (Windows)
            if (!s.relativePath.isEmpty() && QDir::isRelativePath(s.relativePath)) {
                sObj["relative_path"] = s.relativePath;
            }
            if (!s.hash.isEmpty()) sObj["hash"] = s.hash;
            if (s.size > 0) sObj["size"] = s.size;
            if (s.pageCount > 0) sObj["pages"] = s.pageCount;
            if (s.bundled) {
                sObj["bundled"] = true;
                if (!s.bundledFile.isEmpty()) sObj["bundled_file"] = s.bundledFile;
                if (!s.pageMap.isEmpty()) {
                    QJsonObject mapObj;
                    for (auto it = s.pageMap.constBegin(); it != s.pageMap.constEnd(); ++it) {
                        mapObj[QString::number(it.key())] = it.value();
                    }
                    sObj["page_map"] = mapObj;
                }
            }
            pdfs.append(sObj);
        }
        obj["pdfs"] = pdfs;
    }
    
    if (mode == Mode::Edgeless) {
        obj["tile_size"] = EDGELESS_TILE_SIZE;
        QJsonArray layersArray;
        for (const auto& layerDef : m_edgelessLayers) {
            layersArray.append(layerDef.toJson());
        }
        obj["layers"] = layersArray;
        if (!m_oldLayerOrder.isEmpty()) {
            obj["old_layer_order"] = QJsonArray::fromStringList(m_oldLayerOrder);
        }
        if (m_reachKnown) {
            obj["reach_margin"] = TileReach::kMargin;
        }
    }
    
    // Default background settings
    obj["default_background"] = defaultBackgroundToJson();

    // OCR settings
    if (!ocrLanguage.isEmpty())
        obj["ocr_language"] = ocrLanguage;
    if (ocrSnapToBackground)
        obj["ocr_snap_to_background"] = true;
    if (ocrAutoRecognize)
        obj["ocr_auto_recognize"] = true;
    if (m_ocrTextVisible)
        obj["ocr_show_text"] = true;
    if (ocrCjkGridModeOverride >= 0)
        obj["ocr_cjk_grid_mode"] = (ocrCjkGridModeOverride == 1);

    // PDF display overrides (written only when overridden; absent = inherit global)
    if (pdfInvertDarkOverride >= 0)
        obj["pdf_invert_dark"] = (pdfInvertDarkOverride == 1);
    if (pdfInvertIncludeImagesOverride >= 0)
        obj["pdf_invert_include_images"] = (pdfInvertIncludeImagesOverride == 1);
    
    return obj;
}

std::unique_ptr<Document> Document::fromJson(const QJsonObject& obj)
{
    auto doc = std::make_unique<Document>();
    
    // Clear the auto-generated ID, we'll load it from JSON
    doc->id = obj["id"].toString();
    if (doc->id.isEmpty()) {
        doc->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    
    // Identity
    doc->name = obj["name"].toString();
    doc->author = obj["author"].toString();
    
    // Timestamps
    QString createdStr = obj["created"].toString();
    if (!createdStr.isEmpty()) {
        doc->created = QDateTime::fromString(createdStr, Qt::ISODate);
    }
    
    // Mode
    doc->mode = stringToMode(obj["mode"].toString("paged"));
    
    // PDF reference (don't load yet, just store what identifies them)
    const QJsonArray pdfs = obj["pdfs"].toArray();
    for (const auto& v : pdfs) {
        QJsonObject sObj = v.toObject();
        PdfSource s;
        s.id = sObj["id"].toString();
        if (s.id.isEmpty()) {
            s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        s.primary = sObj["primary"].toBool(false);
        s.path = QFileInfo(sObj["name"].toString()).fileName();  // loadBundle() finds out where it is
        s.relativePath = sObj["relative_path"].toString();
        s.hash = sObj["hash"].toString();
        s.size = sObj["size"].toInteger();
        s.pageCount = sObj["pages"].toInt(0);  // absent in pre-"pages" documents
        s.bundled = sObj["bundled"].toBool(false);
        s.bundledFile = sObj["bundled_file"].toString();
        const QJsonObject mapObj = sObj["page_map"].toObject();
        for (auto it = mapObj.begin(); it != mapObj.end(); ++it) {
            s.pageMap.insert(it.key().toInt(), it.value().toInt());
        }
        static constexpr const char* kFields[] = {
            "id", "primary", "name", "relative_path", "hash", "size", "pages", "bundled",
            "bundled_file", "page_map"};
        s.unknown = UnknownFields::of(sObj, kFields);
        doc->m_pdfSources.push_back(s);
    }
    
    // Layers of an edgeless notebook
    const QJsonArray layersArray = obj["layers"].toArray();
    if (!layersArray.isEmpty()) {
        doc->m_edgelessLayers.clear();
        for (const auto& val : layersArray) {
            doc->m_edgelessLayers.push_back(LayerDefinition::fromJson(val.toObject()));
        }
    }
    const QJsonArray oldOrder = obj["old_layer_order"].toArray();
    for (const auto& layerId : oldOrder) {
        doc->m_oldLayerOrder.append(layerId.toString());
    }
    
    // Default background settings
    if (obj.contains("default_background")) {
        doc->loadDefaultBackgroundFromJson(obj["default_background"].toObject());
    }

    // OCR settings
    doc->ocrLanguage = obj["ocr_language"].toString();
    doc->ocrSnapToBackground = obj["ocr_snap_to_background"].toBool(false);
    doc->ocrAutoRecognize = obj["ocr_auto_recognize"].toBool(false);
    doc->m_ocrTextVisible = obj["ocr_show_text"].toBool(false);
    doc->ocrCjkGridModeOverride = obj.contains("ocr_cjk_grid_mode")
        ? (obj["ocr_cjk_grid_mode"].toBool() ? 1 : 0) : -1;

    // PDF display overrides (absent key = inherit global, stored as -1)
    doc->pdfInvertDarkOverride = obj.contains("pdf_invert_dark")
        ? (obj["pdf_invert_dark"].toBool() ? 1 : 0) : -1;
    doc->pdfInvertIncludeImagesOverride = obj.contains("pdf_invert_include_images")
        ? (obj["pdf_invert_include_images"].toBool() ? 1 : 0) : -1;
    
    // "needs_to_open" and "needs_to_edit" are not in here on purpose: what a newer
    // version demands stays in the notebook
    static constexpr const char* kFields[] = {
        "format", "draft", "id", "name", "author", "created", "mode", "pdfs", "default_background",
        "ocr_language", "ocr_snap_to_background", "ocr_auto_recognize", "ocr_show_text",
        "ocr_cjk_grid_mode", "pdf_invert_dark", "pdf_invert_include_images", "layers", "tile_size",
        "old_layer_order", "reach_margin",
        // Added by mainFile()
        "pages", "tiles", "deleted", Revision::kNumber, Revision::kBy, Revision::kAt};
    doc->m_unknown = UnknownFields::of(obj, kFields);
    
    // Without it, or with another one, "reach" in the list of tiles is of no use
    doc->m_reachKnown = doc->mode != Mode::Edgeless
        || obj["reach_margin"].toInt() == TileReach::kMargin;
    
    // Note: Pages are NOT loaded here - call loadPagesFromJson() separately
    // or use fromFullJson() to load everything
    
    doc->modified = false;
    return doc;
}

QJsonObject Document::toFullJson() const
{
    QJsonObject obj = toJson();
    
    // Add full page content
    obj["pages"] = pagesToJson();
    
    return obj;
}

std::unique_ptr<Document> Document::fromFullJson(const QJsonObject& obj)
{
    // First, load metadata
    auto doc = fromJson(obj);
    // Note: fromJson() always returns a valid document (uses make_unique),
    // but we keep this check for defensive programming / future changes
    if (!doc) {
        return nullptr;
    }
    
    // Load page content
    if (obj.contains("pages")) {
        doc->loadPagesFromJson(obj["pages"].toArray());
    } else {
        // No pages in JSON, ensure minimum
        doc->ensureMinimumPages();
    }
    
    return doc;
}

int Document::loadPagesFromJson(const QJsonArray& pagesArray)
{
    // Clear existing pages (lazy loading structures)
    m_pageOrder.clear();
    m_pageMetadata.clear();
    m_pagePdfIndex.clear();
    m_pagePdfSource.clear();
    m_loadedPages.clear();
    m_dirtyPages.clear();
    invalidateUuidCache();

    // Outline cache is keyed by page index; the incoming pages array
    // invalidates every key, so drop the cache and lazy-rebuild on next
    // enumerate.
    clearLinkOutlineCache();

    m_pageOrder.reserve(pagesArray.size());
    
    int loadedCount = 0;
    
    for (const auto& val : pagesArray) {
        auto page = Page::fromJson(val.toObject());
        if (page) {
            // Phase O2 (BF.3): Load image objects from assets folder.
            // Page::fromJson() only sets imagePath; it does NOT load the actual pixmap.
            // We must call loadImages() to load the image files into memory.
            if (!m_bundlePath.isEmpty()) {
                page->loadImages(m_bundlePath);
            }
            
            // Use lazy loading structures
            QString uuid = page->uuid;
            m_pageOrder.append(uuid);
            m_pageMetadata[uuid] = page->size;
            if (page->backgroundType == Page::BackgroundType::PDF) {
                m_pagePdfIndex[uuid] = page->pdfPageNumber;
                if (!page->pdfSourceId.isEmpty()) {
                    m_pagePdfSource[uuid] = page->pdfSourceId;
                }
            }
            m_loadedPages[uuid] = std::move(page);
            m_dirtyPages.insert(uuid);  // Mark as dirty since loaded from JSON
            
            ++loadedCount;
        }
    }
    
    // Ensure at least one page exists
    ensureMinimumPages();
    
    return loadedCount;
}

QJsonArray Document::pagesToJson() const
{
    QJsonArray pagesArray;
    
    // Iterate pages in order
    for (const QString& uuid : m_pageOrder) {
        auto it = m_loadedPages.find(uuid);
        if (it != m_loadedPages.end()) {
            pagesArray.append(it->second->toJson());
        }
    }
    
    return pagesArray;
}

QJsonObject Document::defaultBackgroundToJson() const
{
    QJsonObject bg = m_backgroundUnknown;
    bg["type"] = backgroundTypeToString(defaultBackgroundType);
    bg["color"] = defaultBackgroundColor.name(QColor::HexArgb);
    bg["grid_color"] = defaultGridColor.name(QColor::HexRgb);  // Use 6-char hex (#RRGGBB) for clarity
    bg["grid_spacing"] = defaultGridSpacing;
    bg["line_spacing"] = defaultLineSpacing;
    
    // Only include page size for paged documents
    // Edgeless documents use tiles (1024x1024), not pages, so these fields are unused
    if (mode == Mode::Paged) {
        bg["page_width"] = defaultPageSize.width();
        bg["page_height"] = defaultPageSize.height();
    }
    return bg;
}

void Document::loadDefaultBackgroundFromJson(const QJsonObject& obj)
{
    static constexpr const char* kFields[] = {"type", "color", "grid_color", "grid_spacing",
                                              "line_spacing", "page_width", "page_height"};
    m_backgroundUnknown = UnknownFields::of(obj, kFields);
    defaultBackgroundType = stringToBackgroundType(obj["type"].toString("None"));
    
    QString bgColor = obj["color"].toString("#ffffffff");
    defaultBackgroundColor = QColor(bgColor);
    
    QString gridColor = obj["grid_color"].toString("#c8c8c8");  // Gray (200,200,200) in 6-char hex
    defaultGridColor = QColor(gridColor);
    
    defaultGridSpacing = obj["grid_spacing"].toInt(32);
    defaultLineSpacing = obj["line_spacing"].toInt(32);
    
    if (obj.contains("page_width") && obj.contains("page_height")) {
        defaultPageSize = QSizeF(
            obj["page_width"].toDouble(816),
            obj["page_height"].toDouble(1056)
        );
    }
}

QString Document::backgroundTypeToString(Page::BackgroundType type)
{
    switch (type) {
        case Page::BackgroundType::None:   return "none";
        case Page::BackgroundType::PDF:    return "pdf";
        case Page::BackgroundType::Custom: return "custom";
        case Page::BackgroundType::Grid:   return "grid";
        case Page::BackgroundType::Lines:  return "lines";
        default: return "none";
    }
}

Page::BackgroundType Document::stringToBackgroundType(const QString& str)
{
    QString lower = str.toLower();
    if (lower == "pdf")    return Page::BackgroundType::PDF;
    if (lower == "custom") return Page::BackgroundType::Custom;
    if (lower == "grid")   return Page::BackgroundType::Grid;
    if (lower == "lines")  return Page::BackgroundType::Lines;
    return Page::BackgroundType::None;
}

QString Document::modeToString(Mode m)
{
    switch (m) {
        case Mode::Paged:    return "paged";
        case Mode::Edgeless: return "edgeless";
        default: return "paged";
    }
}

Document::Mode Document::stringToMode(const QString& str)
{
    QString lower = str.toLower();
    if (lower == "edgeless") return Mode::Edgeless;
    return Mode::Paged;
}

// =============================================================================
// Tile Persistence (Phase E5)
// =============================================================================

QVector<Document::TileCoord> Document::allLoadedTileCoords() const
{
    QVector<TileCoord> coords;
    coords.reserve(static_cast<int>(m_tiles.size()));
    for (const auto& pair : m_tiles) {
        coords.append(pair.first);
    }
    return coords;
}

QVector<Document::TileCoord> Document::allKnownTileCoords() const
{
    std::set<TileCoord> all = m_tileIndex;
    for (const auto& pair : m_tiles)
        all.insert(pair.first);
    return QVector<TileCoord>(all.begin(), all.end());
}

void Document::markTileDirty(TileCoord coord)
{
    m_dirtyTiles.insert(coord);
    m_reachToUpdate.insert(coord);
    markModified();
}

QByteArray Document::tileData(TileCoord coord, bool forOldFormat) const
{
    // Phase 5.6.3: For edgeless mode, use compact format:
    // - layers: array of {id, strokes} (layer properties stored in manifest)
    // - objects: array of InsertedObjects (Phase O2)
    // - coord_x, coord_y: tile coordinates for debugging
    Page* tile = m_tiles.at(coord).get();
    tile->noteChange();
    QJsonObject tileObj = tile->unknown;
    
    if (isEdgeless()) {
        QJsonArray layersArray;
        const auto addLayer = [&](const VectorLayer& layer) {
            if (layer.isEmpty() && layer.unknown.isEmpty()) {
                return;
            }
            QJsonObject layerObj = layer.unknown;
            layerObj["id"] = layer.id;
            
            QJsonArray strokesArray;
            for (const auto& stroke : layer.strokes()) {
                strokesArray.append(stroke.toJson());
            }
            layerObj["strokes"] = strokesArray;
            
            layersArray.append(layerObj);
        };
        for (const auto& layer : tile->vectorLayers) {
            addLayer(*layer);
        }
        for (const auto& layer : tile->unlistedLayers) {
            addLayer(*layer);
        }
        tileObj["layers"] = layersArray;
        tile->revision.write(tileObj);
        if (!tile->deleted.isEmpty()) {
            tileObj["deleted"] = tile->deleted;
        }
        
        // Phase O2: Save objects to tile (BF.5)
        // Objects are stored in tile-local coordinates
        if (!tile->objects.empty()) {
            tileObj["objects"] = tile->objectsToJson(forOldFormat);
        }
        
        // Store tile coordinate for debugging/verification
        tileObj["coord_x"] = coord.first;
        tileObj["coord_y"] = coord.second;
    } else {
        // Paged mode: use full Page serialization (legacy behavior)
        tileObj = tile->toJson();
    }
    
    return QJsonDocument(tileObj).toJson(QJsonDocument::Compact);
}

bool Document::saveTile(TileCoord coord)
{
    if (!prepareToWrite()) {
        return false;
    }
    if (!isTileLoaded(coord)) {
        qWarning() << "Cannot save tile: not loaded in memory" << coord.first << coord.second;
        return false;
    }
    if (!takeInUnreadTile(coord, m_bundlePath)
        || !writeBundleFile(QStringLiteral("tiles/%1,%2.json").arg(coord.first).arg(coord.second),
                            tileData(coord, m_oldFormat))) {
        return false;
    }
    
    // Save OCR sidecar file
    saveTileOcr(coord);
    tileWasSaved(coord);

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Saved tile" << coord.first << "," << coord.second;
#endif
    
    return true;
}

bool Document::loadTileFromDisk(TileCoord coord) const
{
    return !m_bundlePath.isEmpty() && adoptTile(coord, ContainerFile::read(tileRequest(coord)));
}

std::unique_ptr<Page> Document::tileFromFile(ContainerFile&& file) const
{
    const QJsonObject& obj = file.json;
    
    // Phase 5.6.4: For edgeless mode, reconstruct layers from manifest
    // Tile files only contain {id, strokes} per layer, not full layer properties.
    // We check for coord_x/coord_y as markers of the new compact format.
    bool isNewFormat = obj.contains("coord_x") && obj.contains("coord_y");
    
    if (mode == Mode::Edgeless && isNewFormat && !m_edgelessLayers.empty()) {
        // New compact format: reconstruct full VectorLayers from manifest
        
        // Create tile with default page settings
        auto tile = std::make_unique<Page>();
        tile->size = QSizeF(EDGELESS_TILE_SIZE, EDGELESS_TILE_SIZE);
        tile->backgroundType = defaultBackgroundType;
        tile->backgroundColor = defaultBackgroundColor;
        tile->gridColor = defaultGridColor;
        tile->gridSpacing = defaultGridSpacing;
        tile->lineSpacing = defaultLineSpacing;
        
        // Clear default layer and reconstruct from manifest
        tile->vectorLayers.clear();
        for (const auto& layerDef : m_edgelessLayers) {
            auto layer = std::make_unique<VectorLayer>(layerDef.name);
            layer->id = layerDef.id;
            layer->visible = layerDef.visible;
            layer->opacity = layerDef.opacity;
            layer->locked = layerDef.locked;
            
            // Take the strokes this tile has for this layer
            for (auto& saved : file.layers) {
                if (saved && saved->id == layerDef.id) {
                    layer->strokes() = std::move(saved->strokes());
                    layer->unknown = saved->unknown;
                    saved.reset();
                }
            }
            
            tile->vectorLayers.push_back(std::move(layer));
        }
        for (auto& saved : file.layers) {
            if (!saved) {
                continue;
            }
            const auto gone = m_goneLayers.constFind(saved->id);
            if (gone == m_goneLayers.constEnd()) {
                tile->unlistedLayers.push_back(std::move(saved));
                continue;
            }
            // Deleted while this tile could not be read, or merged into another
            const int target = edgelessLayerIndex(gone->value(QStringLiteral("into")).toString());
            if (target >= 0) {
                for (VectorStroke& stroke : saved->strokes()) {
                    tile->vectorLayers[target]->addStroke(std::move(stroke));
                }
            }
        }
        
        tile->activeLayerIndex = m_edgelessActiveLayerIndex;
        tile->unknown = Page::unknownOf(obj);
        
        // Phase O1.5: Load objects from tile file
        if (obj.contains("objects")) {
            QJsonArray objectsArray = obj["objects"].toArray();
            for (const auto& val : objectsArray) {
                const QJsonObject json = val.toObject();
                auto object = InsertedObject::fromJson(json);
                if (object) {
                    tieToEdgelessLayer(*tile, *object, json);
                    tile->objects.push_back(std::move(object));
                }
            }
            // Rebuild affinity map after loading objects
            tile->rebuildAffinityMap();
            
            // Phase O2 (BF.3): Load image objects from assets folder.
            // InsertedObject::fromJson() only sets imagePath; it does NOT load the pixmap.
            tile->loadImages(m_bundlePath, file.images);
        }
        
        tile->revision = Revision::read(obj);
        tile->deleted = obj["deleted"].toArray();
        tile->noteFileContent();
        applyOcrSidecar(tile.get(), file.ocr);
        return tile;
    } else {
        // Legacy format or paged mode: use full Page deserialization
        auto tile = Page::fromJson(obj, std::move(file.layers));
        if (!tile) {
            qWarning() << "Cannot load tile: Page::fromJson failed";
            return nullptr;
        }
        
        // Phase O2 (BF.3): Load image objects from assets folder.
        // Page::fromJson() only sets imagePath; it does NOT load the actual pixmap.
        tile->loadImages(m_bundlePath, file.images);
        
        applyOcrSidecar(tile.get(), file.ocr);
        return tile;
    }
}

int Document::edgelessLayerIndex(const QString& id) const
{
    const auto it = std::find_if(m_edgelessLayers.cbegin(), m_edgelessLayers.cend(),
                                 [&](const LayerDefinition& layer) { return layer.id == id; });
    return id.isEmpty() || it == m_edgelessLayers.cend()
        ? -1 : static_cast<int>(it - m_edgelessLayers.cbegin());
}

void Document::tieToEdgelessLayer(const Page& tile, InsertedObject& object, const QJsonObject& json) const
{
    QString id;
    if (json.contains(QStringLiteral("layer"))) {
        id = json.value(QStringLiteral("layer")).toString();
    } else {
        // Format 3 has the number that the layer had there
        id = m_oldLayerOrder.value(object.layerAffinity + 1);
    }
    // Of a deleted layer, the object goes to the one below
    for (qsizetype i = 0; i <= m_goneLayers.size() && m_goneLayers.contains(id); ++i) {
        id = m_goneLayers.value(id).value(QStringLiteral("below")).toString();
        if (id.isEmpty()) {
            object.setLayerAffinity(-1);  // it was the lowest
            return;
        }
    }
    tile.tieToLayer(object, id);
}

bool Document::adoptTile(TileCoord coord, ContainerFile&& file) const
{
    const QString key = tileKey(coord);
    std::unique_ptr<Page> tile;
    if (file.status == ContainerFile::Status::Ok) {
        tile = tileFromFile(std::move(file));
    }
    if (!tile) {
        noteUnread(key, file);
        return false;  // it stays in the index: the file may be readable later
    }
    m_unread.remove(key);

    Page* rawTilePtr = tile.get();
    m_tiles[coord] = std::move(tile);
    ++m_tileLoadVersion;
    m_reachToUpdate.insert(coord);
    materializeOcrTextObjects(rawTilePtr);

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Loaded tile" << coord.first << "," << coord.second << "from disk";
#endif

    // Outline cache: in-memory tile is now authoritative; reconcile with
    // any prior disk-peek entry.  Safe no-op if the cache hasn't been
    // built yet (refreshLinkOutlineFor gates on m_linkOutlineCacheReady).
    refreshLinkOutlineFor(coord);

    return true;
}

// ===== Files that could not be read =====

QString Document::tileKey(TileCoord coord)
{
    return QStringLiteral("%1,%2").arg(coord.first).arg(coord.second);
}

bool Document::coordOfKey(QStringView key, TileCoord& coord)
{
    const qsizetype comma = key.indexOf(QLatin1Char(','));
    bool okX = false, okY = false;
    if (comma > 0) {
        coord = {key.left(comma).toInt(&okX), key.mid(comma + 1).toInt(&okY)};
    }
    return okX && okY;
}

void Document::noteUnread(const QString& key, const ContainerFile& file) const
{
    const bool missing = file.status == ContainerFile::Status::Missing;
    if (!m_unread.contains(key)) {
        qWarning() << "Cannot load" << key << "of" << m_bundlePath
                   << (missing ? QStringLiteral("- no such file") : file.error);
    }
    m_unread.insert(key, {QDeadlineTimer(kUnreadRetryMs), missing});
}

bool Document::failedLately(const QString& key) const
{
    const auto it = m_unread.constFind(key);
    return it != m_unread.constEnd() && !it->retry.hasExpired();
}

Document::Readable Document::tileReadable(TileCoord coord) const
{
    if (m_unread.isEmpty()) {
        return Readable::Yes;  // asked for every empty tile in view, each frame
    }
    const auto it = m_unread.constFind(tileKey(coord));
    return it == m_unread.constEnd() ? Readable::Yes
                                     : it->missing ? Readable::Missing : Readable::No;
}

Document::Readable Document::pageReadable(int index) const
{
    if (index < 0 || index >= m_pageOrder.size()) {
        return Readable::Yes;
    }
    const auto it = m_unread.constFind(m_pageOrder[index]);
    return it == m_unread.constEnd() ? Readable::Yes
                                     : it->missing ? Readable::Missing : Readable::No;
}

bool Document::takeInUnreadTile(TileCoord coord, const QString& oldBundlePath)
{
    const QString key = tileKey(coord);
    if (!m_unread.contains(key)) {
        return true;
    }
    // Someone drew here while the tile's file could not be read
    ContainerRequest request = tileRequest(coord);
    request.bundlePath = oldBundlePath;
    ContainerFile file = ContainerFile::read(request);
    if (file.status == ContainerFile::Status::Ok) {
        if (std::unique_ptr<Page> earlier = tileFromFile(std::move(file))) {
            Page* tile = m_tiles.at(coord).get();
            for (int i = 0; i < tile->layerCount() && i < earlier->layerCount(); ++i) {
                QVector<VectorStroke> strokes = earlier->layer(i)->strokes();
                strokes += tile->layer(i)->strokes();  // the new ones on top
                tile->layer(i)->strokes() = std::move(strokes);
                tile->layer(i)->unknown = earlier->layer(i)->unknown;
                tile->layer(i)->invalidateStrokeCache();
            }
            for (auto& object : earlier->objects) {
                tile->addObject(std::move(object));
            }
            tile->unknown = earlier->unknown;
            tile->unlistedLayers = std::move(earlier->unlistedLayers);
            tile->revision = earlier->revision;
            tile->deleted = earlier->deleted;
            ++m_tileLoadVersion;
            m_unread.remove(key);
            m_reachToUpdate.insert(coord);
            return true;
        }
    }
    if (file.status != ContainerFile::Status::Missing) {
        // Damaged, or in use. Keep it next to the new one: it may be repairable.
        const QString path = request.pathStem() + QStringLiteral(".json");
        const QString aside = tileRequest(coord).pathStem() + QStringLiteral(".json.unreadable-")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss"));
        const bool kept = QDir().mkpath(QFileInfo(aside).absolutePath())
            && (oldBundlePath == m_bundlePath ? QFile::rename(path, aside)
                                              : BundleSave::copyFile(path, aside));
        if (!kept) {
            qWarning() << "Cannot save tile" << key << "- its file can neither be read nor moved";
            return false;
        }
    }
    return true;  // forgotten once the new file is there
}

void Document::evictTile(TileCoord coord)
{
    auto it = m_tiles.find(coord);
    if (it == m_tiles.end()) {
        return;  // Not loaded, nothing to evict
    }
    
    // Save if dirty
    if (m_dirtyTiles.count(coord) > 0) {
        if (!saveDirtyContainers()) {
            qWarning() << "Failed to save tile before eviction" << coord.first << coord.second;
            return;  // Keep the authoritative in-memory tile.
        }
    }
    
    // Remove from memory
    updateReach();
    m_tiles.erase(it);
    ++m_tileLoadVersion;

#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "Evicted tile" << coord.first << "," << coord.second << "from memory";
#endif
}

ImageObject* Document::findLoadedImageObject(const QString& objectId) const
{
    auto findInPage = [&objectId](Page* page) -> ImageObject* {
        if (!page) {
            return nullptr;
        }
        for (const auto& object : page->objects) {
            if (object && object->id == objectId) {
                return dynamic_cast<ImageObject*>(object.get());
            }
        }
        return nullptr;
    };

    for (const auto& entry : m_loadedPages) {
        if (ImageObject* image = findInPage(entry.second.get())) {
            return image;
        }
    }
    for (const auto& entry : m_tiles) {
        if (ImageObject* image = findInPage(entry.second.get())) {
            return image;
        }
    }
    return nullptr;
}

bool Document::collectFinishedImageWrites(bool waitForAll)
{
    bool allSucceeded = true;
    for (int i = m_pendingImageWrites.size() - 1; i >= 0; --i) {
        PendingImageWrite& pending = m_pendingImageWrites[i];
        if (!waitForAll && !pending.future.isFinished()) {
            continue;
        }
        if (waitForAll) {
            pending.future.waitForFinished();
        }

        const bool succeeded = pending.future.result() && QFile::exists(pending.fullPath);
        allSucceeded = allSucceeded && succeeded;
        if (succeeded) {
            if (ImageObject* image = findLoadedImageObject(pending.objectId)) {
                image->markAssetPersisted();
            }
        }
        m_pendingImageWrites.removeAt(i);
    }
    return allSucceeded;
}

void Document::confirmPersistedImageAssets()
{
    auto confirmPage = [this](Page* page) {
        if (!page) {
            return;
        }
        for (const auto& object : page->objects) {
            auto* image = dynamic_cast<ImageObject*>(object.get());
            if (image && !image->assetPersisted() && !image->imagePath.isEmpty()
                && isDecodableImageAsset(image->fullPath(m_bundlePath))) {
                image->markAssetPersisted();
            }
        }
    };

    for (const auto& entry : m_loadedPages) {
        confirmPage(entry.second.get());
    }
    for (const auto& entry : m_tiles) {
        confirmPage(entry.second.get());
    }
}

bool Document::enqueueImageAssetWrite(ImageObject* imageObject, const QImage& sourceImage)
{
    if (!imageObject || m_bundlePath.isEmpty() || imageObject->imagePath.isEmpty()
        || (sourceImage.isNull() && imageObject->encodedAssetData().isEmpty())) {
        return false;
    }

    collectFinishedImageWrites(false);

    const QString assetsDir = m_bundlePath + "/assets/images";
    if (!QDir().mkpath(assetsDir)) {
        return false;
    }
    const QString fullPath = assetsDir + "/" + imageObject->imagePath;
    const QByteArray encodedData = imageObject->encodedAssetData();
    const QImage workerImage = encodedData.isEmpty() ? sourceImage : QImage();
    const QString expectedHash = imageObject->imageHash;
    if (imageAssetMatches(fullPath, expectedHash, encodedData, sourceImage)) {
        imageObject->markAssetPersisted();
        return true;
    }
    for (const PendingImageWrite& pending : m_pendingImageWrites) {
        if (pending.fullPath == fullPath) {
            return true;
        }
    }

    constexpr int MAX_PENDING_IMAGE_WRITES = 4;
    while (m_pendingImageWrites.size() >= MAX_PENDING_IMAGE_WRITES) {
        // Bound retained full-resolution images and encoded payloads. Waiting
        // for the oldest task provides backpressure during bulk insertion.
        m_pendingImageWrites.first().future.waitForFinished();
        collectFinishedImageWrites(false);
    }
    PendingImageWrite pending;
    pending.objectId = imageObject->id;
    pending.fullPath = fullPath;
    pending.future = QtConcurrent::run(m_imageWritePool.get(),
                                       [fullPath, expectedHash, encodedData,
                                        workerImage]() -> bool {
        QByteArray bytes = encodedData;
        if (bytes.isEmpty()) {
            QBuffer buffer(&bytes);
            if (!buffer.open(QIODevice::WriteOnly)
                || !workerImage.save(&buffer, "PNG")) {
                return false;
            }
        }

        // Another deduplicated write may have won the race.
        if (imageAssetMatches(fullPath, expectedHash, encodedData, workerImage)) {
            return true;
        }

        BundleFile output(fullPath);
        output.setDirectWriteFallback(false);
        return output.open(QIODevice::WriteOnly)
            && output.write(bytes) == bytes.size()
            && output.commit();
    });
    m_pendingImageWrites.append(std::move(pending));
    return true;
}

bool Document::flushPendingImageWrites()
{
    const bool succeeded = collectFinishedImageWrites(true);
    if (!m_bundlePath.isEmpty()) {
        confirmPersistedImageAssets();
    }
    return succeeded;
}

int Document::saveUnsavedImages(const QString& bundlePath)
{
    if (bundlePath.isEmpty()) {
        return 0;
    }
    
    int savedCount = 0;
    bool hadFailure = false;
    
    for (auto it = m_waitingAssets.begin(); it != m_waitingAssets.end();) {
        const bool written = QFile::exists(bundlePath + QLatin1Char('/') + it.key())
            || writeBundleFile(it.key(), it.value());
        hadFailure = hadFailure || !written;
        it = written ? m_waitingAssets.erase(it) : std::next(it);
    }
    
    // CR-O2: Use virtual saveAssets() instead of type-specific code
    // This allows future object types with assets (audio, video, etc.) to work automatically.
    // 
    // Note: saveAssets() handles already-saved assets gracefully (deduplication check).
    // We call it for all objects with loaded assets - the virtual method no-ops for
    // objects without external assets (base class returns true immediately).
    auto processPage = [&](Page* page) {
        bool imagePathChanged = false;
        if (!page) return imagePathChanged;
        
        for (auto& obj : page->objects) {
            // Images: data-integrity guard. As long as we still hold the
            // pixels, guarantee the referenced asset actually exists on disk.
            // This (re)writes a missing asset whether imagePath is empty (never
            // saved) or set but the file is absent (lost / copied object), so a
            // page JSON is never written with a dangling reference.
            // saveAssets()/saveToAssets() deduplicates, so this is a no-op when
            // the file is already present.
            if (auto* img = dynamic_cast<ImageObject*>(obj.get())) {
                if (img->isLoaded()) {
                    const QString previousPath = img->imagePath;
                    bool needsWrite = img->imagePath.isEmpty() ||
                        !QFile::exists(img->fullPath(bundlePath));
                    if (img->saveAssets(bundlePath)) {
                        imagePathChanged = imagePathChanged
                            || img->imagePath != previousPath;
                        if (needsWrite) {
                            savedCount++;
                            if (!img->imagePath.isEmpty()) {
                                qWarning() << "saveUnsavedImages: wrote missing asset"
                                           << img->imagePath << "for object" << img->id;
                            }
                        }
                    } else {
                        hadFailure = true;
                        qWarning() << "saveUnsavedImages: Failed to save asset for"
                                   << img->type() << "object" << img->id;
                    }
                }
                continue;
            }

            // Other asset-bearing object types: existing virtual path.
            // isAssetLoaded() returns false for objects without external assets
            // (base class), so this no-ops for plain objects.
            if (obj->isAssetLoaded()) {
                // saveAssets() handles deduplication internally - safe to call even
                // if asset was previously saved (just updates imagePath if needed)
                if (!obj->saveAssets(bundlePath)) {
                    hadFailure = true;
                    qWarning() << "saveUnsavedImages: Failed to save asset for" 
                               << obj->type() << "object" << obj->id;
                    } else {
                    savedCount++;
                }
            }
        }
        return imagePathChanged;
    };
    
    if (mode == Mode::Edgeless) {
        // Process all loaded tiles
        for (auto& pair : m_tiles) {
            if (processPage(pair.second.get())) {
                markTileDirty(pair.first);
            }
        }
    } else {
        // Paged mode: process loaded pages
        for (auto& pair : m_loadedPages) {
            if (processPage(pair.second.get())) {
                const auto it = std::find(m_pageOrder.begin(), m_pageOrder.end(),
                                          pair.first);
                if (it != m_pageOrder.end()) {
                    markPageDirty(static_cast<int>(
                        std::distance(m_pageOrder.begin(), it)));
                }
            }
        }
    }
    
    if (savedCount > 0) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "saveUnsavedImages: Saved" << savedCount << "images to assets";
        #endif
    }
    
    return hadFailure ? -1 : savedCount;
}

// =========================================================================
// Asset Cleanup (Phase C.0.4)
// =========================================================================

void Document::cleanupOrphanedAssets()
{
    flushPendingImageWrites();

    if (m_bundlePath.isEmpty()) {
        return;  // Unsaved document, nothing on disk
    }
    // Without the discarded changes, the files may use other images than what is
    // in memory. And the pages of an unfinished save are not in their place.
    // A notebook of 1.x that is still one was only read.
    if (m_discarded || isReadOnly() || m_oldFormat || !BundleSave::finish(m_bundlePath)) {
        return;
    }
    
    QString assetsPath = m_bundlePath + "/assets/images";
    QDir assetsDir(assetsPath);
    if (!assetsDir.exists()) {
        return;  // No assets folder
    }
    
    // Step 1: Collect all files that are used
    QSet<QString> referencedFiles;

    // Fail-safe guard: if we cannot fully enumerate every page/tile's image
    // references (e.g. a page JSON is locked or corrupt), we must NOT delete
    // anything - an incomplete reference set previously caused in-use assets to
    // be deleted as "orphans", silently losing inserted images.
    bool incompleteScan = false;

    const auto addFiles = [&](const QStringList& files) {
        for (const QString& file : files) {
            referencedFiles.insert(file);
        }
    };
    addFiles(BundleAssets::listed(m_unknown));

    // Helper to scan a page for the files it uses
    auto collectFromPage = [&](Page* p) {
        if (p) {
            addFiles(p->assets());
        }
    };
    
    // Step 2: Scan all pages/tiles based on mode
    if (isEdgeless()) {
        // Edgeless mode: scan all loaded tiles
        for (const auto& coord : allLoadedTileCoords()) {
            Page* tile = getTile(coord.first, coord.second);
            collectFromPage(tile);
        }
        
        // Scan evicted tiles (on disk but not in memory) by reading their
        // JSON files directly.
        for (const auto& coord : m_tileIndex) {
            if (m_tiles.find(coord) != m_tiles.end())
                continue;  // already scanned above

            QString tilePath = m_bundlePath + "/tiles/" +
                QString("%1,%2.json").arg(coord.first).arg(coord.second);
            QFile file(tilePath);
            if (!file.open(QIODevice::ReadOnly)) {
                qWarning() << "cleanupOrphanedAssets: cannot open tile" << tilePath
                           << "- skipping asset cleanup to avoid data loss";
                incompleteScan = true;
                continue;
            }

            QJsonParseError parseError;
            QJsonDocument tileDoc = QJsonDocument::fromJson(file.readAll(), &parseError);
            file.close();
            if (parseError.error != QJsonParseError::NoError) {
                qWarning() << "cleanupOrphanedAssets: parse error in tile" << tilePath
                           << parseError.errorString()
                           << "- skipping asset cleanup to avoid data loss";
                incompleteScan = true;
                continue;
            }
            addFiles(BundleAssets::of(tileDoc.object()));
        }
    } else {
        // Paged mode: scan every page for image references.
        //
        // Loaded pages are scanned in memory (authoritative - may carry
        // imagePath changes not yet flushed to disk). Evicted pages are read
        // directly from their JSON file: this avoids mass-loading every page
        // into memory at close, and - critically - lets us detect a failed
        // read so we can abort deletion instead of dropping references and
        // deleting in-use assets (the cause of the silent image-loss bug).
        QString pagesDir = m_bundlePath + "/pages";
        for (const QString& uuid : m_pageOrder) {
            auto loadedIt = m_loadedPages.find(uuid);
            if (loadedIt != m_loadedPages.end()) {
                collectFromPage(loadedIt->second.get());
                continue;
            }

            QString pagePath = pagesDir + "/" + uuid + ".json";
            QFile file(pagePath);
            if (!file.exists()) {
                // Pristine PDF pages legitimately have no JSON file (they are
                // synthesized on load). Any other page has one that is missing,
                // perhaps because a sync program has yet to deliver it.
                if (m_pagePdfIndex.find(uuid) == m_pagePdfIndex.end()) {
                    incompleteScan = true;
                }
                continue;
            }
            if (!file.open(QIODevice::ReadOnly)) {
                qWarning() << "cleanupOrphanedAssets: cannot open page" << pagePath
                           << "- skipping asset cleanup to avoid data loss";
                incompleteScan = true;
                continue;
            }

            QJsonParseError parseError;
            QJsonDocument jsonDoc = QJsonDocument::fromJson(file.readAll(), &parseError);
            file.close();
            if (parseError.error != QJsonParseError::NoError) {
                qWarning() << "cleanupOrphanedAssets: parse error in page" << pagePath
                           << parseError.errorString()
                           << "- skipping asset cleanup to avoid data loss";
                incompleteScan = true;
                continue;
            }

            addFiles(BundleAssets::of(jsonDoc.object()));
        }
    }

    // Fail-safe: never delete from an incomplete reference set.
    if (incompleteScan) {
        qWarning() << "cleanupOrphanedAssets: reference scan incomplete -"
                   << "skipping orphan deletion to protect in-use assets";
        return;
    }
    
    // Damaged files that were set aside may be repaired one day, with their images
    QList<QByteArray> setAside;
    const QDir tilesDir(m_bundlePath + QStringLiteral("/tiles"));
    const QStringList asideNames = tilesDir.entryList({QStringLiteral("*.unreadable-*")}, QDir::Files);
    for (const QString& name : asideNames) {
        QFile file(tilesDir.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            return;
        }
        setAside.append(file.readAll());
    }

    // Step 3: List files on disk and delete orphans. Only images: what is in
    // other folders of a newer version is for that one to clean up.
    QStringList filesOnDisk = assetsDir.entryList(QDir::Files);
    int deletedCount = 0;
    
    for (const QString& filename : filesOnDisk) {
        const QByteArray name = filename.toUtf8();
        if (!referencedFiles.contains(QStringLiteral("assets/images/") + filename)
            && std::none_of(setAside.cbegin(), setAside.cend(),
                            [&](const QByteArray& data) { return data.contains(name); })) {
            QString fullPath = assetsPath + "/" + filename;
            if (QFile::remove(fullPath)) {
                deletedCount++;
#ifdef SPEEDYNOTE_DEBUG
                qDebug() << "Cleaned up orphaned asset:" << filename;
#endif
            }
        }
    }
    
#ifdef SPEEDYNOTE_DEBUG
    if (deletedCount > 0) {
        qDebug() << "Cleaned up" << deletedCount << "orphaned assets";
    }
#endif
}

// ===== Markdown Notes (Phase M.1) =====

QString Document::notesPath() const
{
    QString assets = assetsPath();
    if (assets.isEmpty()) {
        return QString();
    }
    
    QString notes = assets + "/notes";
    QDir().mkpath(notes);
    return notes;
}

bool Document::deleteNoteFile(const QString& noteId)
{
    QString notes = notesPath();
    if (notes.isEmpty()) {
        return false;
    }
    
    QString filePath = notes + "/" + noteId + ".md";
    if (QFile::exists(filePath)) {
        return QFile::remove(filePath);
    }
    return true;  // File didn't exist, consider it successfully "deleted"
}

// ============================================================================
// Link Outline Cache (Phase M.9)
// ============================================================================
//
// Design goals:
//   - Outline survives tile/page eviction: evicting a tile does NOT drop
//     its entries from the cache.  The sidebar view stays stable while the
//     user pans in edgeless mode.
//   - No full-document force-load on refresh: paged mode peeks page-file
//     JSON when the Page isn't already resident, instead of lazy-loading
//     it via page(i).
//   - Authoritative source: in-memory container (if loaded) is always
//     preferred over the disk copy; refreshLinkOutlineFor is called every
//     time an in-memory container becomes authoritative or is saved.
// ============================================================================

// -------- Static helper: Page* → QVector<LinkOutlineEntry> -----------------

QVector<LinkOutlineEntry>
Document::extractLinkOutlineFromPage(const Page* page,
                                      int pageIdx,
                                      int tileX,
                                      int tileY,
                                      bool edgeless,
                                      bool requireMarkdown,
                                      bool requireContent)
{
    QVector<LinkOutlineEntry> out;
    if (!page) return out;

    const QPointF tileOrigin = edgeless
        ? QPointF(tileX * static_cast<qreal>(EDGELESS_TILE_SIZE),
                  tileY * static_cast<qreal>(EDGELESS_TILE_SIZE))
        : QPointF();

    for (const auto& objPtr : page->objects) {
        const LinkObject* link = dynamic_cast<const LinkObject*>(objPtr.get());
        if (!link) continue;

        LinkOutlineEntry entry;
        entry.markdownSlots.reserve(LinkObject::SLOT_COUNT);
        for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
            const LinkSlot& s = link->linkSlots[i];
            if (s.type != LinkSlot::Type::Markdown) continue;
            if (s.markdownNoteId.isEmpty()) continue;
            entry.markdownSlots.push_back({ i, s.markdownNoteId });
        }
        if (requireMarkdown && entry.markdownSlots.isEmpty()) continue;
        // A highlight auto-describes itself from the selected text, so only a
        // description the user actually wrote counts as content.
        if (requireContent && link->filledSlotCount() == 0
            && !link->descriptionUserEdited) {
            continue;
        }

        entry.linkObjectId = link->id;
        entry.description  = link->description;
        entry.iconColor    = link->iconColor;
        entry.pageIndex    = edgeless ? -1 : pageIdx;
        entry.tileX        = tileX;
        entry.tileY        = tileY;
        entry.docPos       = edgeless ? (tileOrigin + link->position)
                                       : link->position;
        out.push_back(std::move(entry));
    }
    return out;
}

// -------- Shared JSON walker for both disk-peek helpers --------------------

QVector<LinkOutlineEntry>
Document::extractLinkOutlineFromJsonObjects(const QJsonArray& objects,
                                             int  pageIndex,
                                             int  tileX,
                                             int  tileY,
                                             const QPointF& tileOrigin,
                                             bool requireMarkdown,
                                             bool requireContent)
{
    QVector<LinkOutlineEntry> out;
    const QColor kDefaultIcon(100, 100, 100, 180);

    for (const QJsonValue& v : objects) {
        const QJsonObject o = v.toObject();
        if (o["type"].toString() != QLatin1String("link")) continue;

        LinkOutlineEntry entry;
        entry.markdownSlots.reserve(LinkObject::SLOT_COUNT);

        const QJsonArray slotArray = o["slots"].toArray();
        const int slotMax = qMin(static_cast<int>(slotArray.size()),
                                  LinkObject::SLOT_COUNT);
        int filledSlots = 0;
        for (int i = 0; i < slotMax; ++i) {
            const QJsonObject s = slotArray[i].toObject();
            const QString slotType = s["type"].toString();
            if (slotType != QLatin1String("empty")) ++filledSlots;
            if (slotType != QLatin1String("markdown")) continue;
            const QString noteId = s["noteId"].toString();
            if (noteId.isEmpty()) continue;
            entry.markdownSlots.push_back({ i, noteId });
        }
        if (requireMarkdown && entry.markdownSlots.isEmpty()) continue;
        // Mirrors the live-object predicate above: an auto-derived description
        // is not content, so the flag rather than non-emptiness is the trigger.
        if (requireContent && filledSlots == 0
            && !o["descriptionUserEdited"].toBool()) {
            continue;
        }

        entry.linkObjectId = o["id"].toString();
        entry.description  = o["description"].toString();

        // iconColor is stored by LinkObject::toJson as "#RRGGBB[AA]".
        // Fall back to LinkObject's default grey on anything unparsable.
        const QJsonValue iconVal = o.value("iconColor");
        if (iconVal.isString()) {
            const QColor c(iconVal.toString());
            entry.iconColor = c.isValid() ? c : kDefaultIcon;
        } else {
            entry.iconColor = kDefaultIcon;
        }

        entry.pageIndex = pageIndex;
        entry.tileX     = tileX;
        entry.tileY     = tileY;
        const QPointF localPos(o["x"].toDouble(), o["y"].toDouble());
        entry.docPos    = tileOrigin + localPos;  // tileOrigin == (0,0) in paged

        out.push_back(std::move(entry));
    }
    return out;
}

// -------- Disk peek: tile JSON → outline entries ---------------------------

QVector<LinkOutlineEntry>
Document::peekTileLinkOutlineFromDisk(TileCoord coord, bool requireMarkdown,
                                      bool requireContent) const
{
    if (m_bundlePath.isEmpty()) return {};

    const QString path = m_bundlePath + "/tiles/"
        + QString("%1,%2.json").arg(coord.first).arg(coord.second);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};

    QJsonParseError perr;
    const QJsonDocument jd = QJsonDocument::fromJson(f.readAll(), &perr);
    f.close();
    if (perr.error != QJsonParseError::NoError || !jd.isObject()) return {};

    const QPointF tileOrigin(coord.first  * static_cast<qreal>(EDGELESS_TILE_SIZE),
                              coord.second * static_cast<qreal>(EDGELESS_TILE_SIZE));
    return extractLinkOutlineFromJsonObjects(
        jd.object()["objects"].toArray(),
        /*pageIndex=*/ -1, coord.first, coord.second, tileOrigin, requireMarkdown,
        requireContent);
}

// -------- Disk peek: page JSON → outline entries ---------------------------

QVector<LinkOutlineEntry>
Document::peekPageLinkOutlineFromDisk(int pageIndex, bool requireMarkdown,
                                      bool requireContent) const
{
    if (m_bundlePath.isEmpty()) return {};
    if (pageIndex < 0 || pageIndex >= m_pageOrder.size()) return {};

    const QString path = m_bundlePath + "/pages/" + m_pageOrder[pageIndex] + ".json";
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};  // e.g. pristine PDF page (no file yet)

    QJsonParseError perr;
    const QJsonDocument jd = QJsonDocument::fromJson(f.readAll(), &perr);
    f.close();
    if (perr.error != QJsonParseError::NoError || !jd.isObject()) return {};

    return extractLinkOutlineFromJsonObjects(
        jd.object()["objects"].toArray(),
        pageIndex, /*tileX=*/0, /*tileY=*/0, /*tileOrigin=*/QPointF(), requireMarkdown,
        requireContent);
}

// -------- Cache maintenance -------------------------------------------------

void Document::buildLinkOutlineCache() const
{
    m_pageOutline.clear();
    m_tileOutline.clear();

    if (isEdgeless()) {
        // Union of in-memory tiles and disk-only tiles.  Deduped via the
        // m_tileOutline map (in-memory wins by iteration order).
        std::set<TileCoord> allCoords = m_tileIndex;
        for (const auto& kv : m_tiles) allCoords.insert(kv.first);

        for (const TileCoord& coord : allCoords) {
            auto it = m_tiles.find(coord);
            QVector<LinkOutlineEntry> entries;
            if (it != m_tiles.end() && it->second) {
                entries = extractLinkOutlineFromPage(
                    it->second.get(), -1, coord.first, coord.second, true);
            } else {
                entries = peekTileLinkOutlineFromDisk(coord);
            }
            // Store even empty vectors so we know the container has been
            // visited — not strictly required, but makes eviction a no-op
            // safe (see refreshLinkOutlineFor).
            m_tileOutline[coord] = std::move(entries);
        }
    } else {
        const int count = static_cast<int>(m_pageOrder.size());
        for (int i = 0; i < count; ++i) {
            const QString uuid = m_pageOrder[i];
            auto it = m_loadedPages.find(uuid);
            QVector<LinkOutlineEntry> entries;
            if (it != m_loadedPages.end() && it->second) {
                entries = extractLinkOutlineFromPage(
                    it->second.get(), i, 0, 0, false);
            } else {
                entries = peekPageLinkOutlineFromDisk(i);
            }
            m_pageOutline[i] = std::move(entries);
        }
    }

    m_linkOutlineCacheReady = true;
}

void Document::refreshLinkOutlineFor(TileCoord coord) const
{
    if (!m_linkOutlineCacheReady) {
        // No cache yet — refresh is deferred to first enumerate, which
        // will build the whole thing.
        return;
    }
    auto it = m_tiles.find(coord);
    if (it != m_tiles.end() && it->second) {
        m_tileOutline[coord] = extractLinkOutlineFromPage(
            it->second.get(), -1, coord.first, coord.second, true);
    } else if (m_tileIndex.count(coord) > 0) {
        m_tileOutline[coord] = peekTileLinkOutlineFromDisk(coord);
    } else {
        // Neither loaded nor on disk: treat as gone.
        m_tileOutline.erase(coord);
    }
}

void Document::refreshLinkOutlineFor(int pageIndex) const
{
    // Nothing to do until at least one cache has been built.  Each cache keeps
    // its own ready flag so the outline (markdown-only) and the SB2 marker
    // (all-links) caches can be populated independently.
    if (!m_linkOutlineCacheReady && !m_markerCacheReady) return;

    if (pageIndex < 0 || pageIndex >= m_pageOrder.size()) {
        if (m_linkOutlineCacheReady) m_pageOutline.erase(pageIndex);
        if (m_markerCacheReady)      m_pageMarkers.erase(pageIndex);
        return;
    }

    // Re-extract from the most authoritative source once, then filter per cache.
    const QString uuid = m_pageOrder[pageIndex];
    auto it = m_loadedPages.find(uuid);
    const bool loaded = (it != m_loadedPages.end() && it->second);

    auto compute = [&](bool requireMarkdown, bool requireContent) -> QVector<LinkOutlineEntry> {
        if (loaded) {
            return extractLinkOutlineFromPage(
                it->second.get(), pageIndex, 0, 0, false, requireMarkdown,
                requireContent);
        }
        return peekPageLinkOutlineFromDisk(pageIndex, requireMarkdown, requireContent);
    };

    if (m_linkOutlineCacheReady)
        m_pageOutline[pageIndex] = compute(/*requireMarkdown=*/true, /*requireContent=*/false);
    if (m_markerCacheReady)
        m_pageMarkers[pageIndex] = compute(/*requireMarkdown=*/false, /*requireContent=*/true);
}

void Document::dropLinkOutlineFor(TileCoord coord) const
{
    m_tileOutline.erase(coord);
}

void Document::dropLinkOutlineFor(int pageIndex) const
{
    // Erase the removed page and re-key higher pages down by 1 — removePage
    // compacts m_pageOrder so the caller's notion of "pageIndex i" shifts for
    // i > removed index.  Applied identically to both caches.
    auto dropAndRekey = [pageIndex](std::map<int, QVector<LinkOutlineEntry>>& map) {
        map.erase(pageIndex);
        std::map<int, QVector<LinkOutlineEntry>> shifted;
        for (auto& kv : map) {
            const int newKey = (kv.first > pageIndex) ? (kv.first - 1) : kv.first;
            QVector<LinkOutlineEntry> v = std::move(kv.second);
            if (newKey != kv.first) {
                for (auto& e : v) e.pageIndex = newKey;
            }
            shifted[newKey] = std::move(v);
        }
        map = std::move(shifted);
    };

    dropAndRekey(m_pageOutline);
    if (m_markerCacheReady) dropAndRekey(m_pageMarkers);
}

void Document::clearLinkOutlineCache() const
{
    m_pageOutline.clear();
    m_tileOutline.clear();
    m_linkOutlineCacheReady = false;
    m_pageMarkers.clear();
    m_markerCacheReady = false;
}

// -------- SB2 all-links marker cache ---------------------------------------

void Document::buildMarkerCache() const
{
    m_pageMarkers.clear();

    // Markers are a paged-mode concept (edgeless has no page track).
    if (!isEdgeless()) {
        const int count = static_cast<int>(m_pageOrder.size());
        for (int i = 0; i < count; ++i) {
            const QString uuid = m_pageOrder[i];
            auto it = m_loadedPages.find(uuid);
            QVector<LinkOutlineEntry> entries;
            if (it != m_loadedPages.end() && it->second) {
                entries = extractLinkOutlineFromPage(
                    it->second.get(), i, 0, 0, false, /*requireMarkdown=*/false,
                    /*requireContent=*/true);
            } else {
                entries = peekPageLinkOutlineFromDisk(i, /*requireMarkdown=*/false,
                                                      /*requireContent=*/true);
            }
            m_pageMarkers[i] = std::move(entries);
        }
    }

    m_markerCacheReady = true;
}

QVector<Document::PageLinkMarker> Document::pageLinkMarkers() const
{
    if (isEdgeless()) return {};
    if (!m_markerCacheReady) buildMarkerCache();

    // Iterate pages in order. For LOADED pages we extract live from memory so
    // markers reflect in-session edits (new links, color/description changes,
    // moves) even if a mutation path forgot to refresh the marker cache -- the
    // page the user is editing is always the loaded/visible one. UNLOADED pages
    // fall back to the disk-peek-backed cache (no force-load on scroll).
    QVector<PageLinkMarker> out;
    const int count = static_cast<int>(m_pageOrder.size());
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        QVector<LinkOutlineEntry> live;
        const QVector<LinkOutlineEntry>* entries = nullptr;

        const QString& uuid = m_pageOrder[i];
        auto lit = m_loadedPages.find(uuid);
        if (lit != m_loadedPages.end() && lit->second) {
            live = extractLinkOutlineFromPage(lit->second.get(), i, 0, 0,
                                              /*edgeless=*/false, /*requireMarkdown=*/false,
                                              /*requireContent=*/true);
            entries = &live;
        } else {
            auto cit = m_pageMarkers.find(i);
            if (cit != m_pageMarkers.end()) entries = &cit->second;
        }
        if (!entries || entries->isEmpty()) continue;

        // Reduce to the topmost link on the page (smallest local Y).
        const LinkOutlineEntry* top = &entries->first();
        for (const LinkOutlineEntry& e : *entries) {
            if (e.docPos.y() < top->docPos.y()) top = &e;
        }

        PageLinkMarker m;
        m.pageIndex   = i;
        m.localY      = top->docPos.y();
        m.color       = top->iconColor;   // raw; bar applies min-contrast substitution
        m.description = top->description;
        out.push_back(std::move(m));
    }
    return out;
}

// -------- Public query: flat snapshot --------------------------------------

QVector<LinkOutlineEntry> Document::enumerateLinkOutline() const
{
    if (!m_linkOutlineCacheReady) buildLinkOutlineCache();

    // Two passes on the same map: one to compute the total size for
    // reserve(), one to flatten.  Map traversal is O(n) and the entries
    // are small, so the reservation is worth it when the total count
    // runs into the hundreds.
    auto flatten = [](const auto& map) {
        int total = 0;
        for (const auto& kv : map) total += kv.second.size();
        QVector<LinkOutlineEntry> out;
        out.reserve(total);
        for (const auto& kv : map) out.append(kv.second);
        return out;
    };
    return isEdgeless() ? flatten(m_tileOutline) : flatten(m_pageOutline);
}

// =============================================================================
// The main file, and what stays on this device
// =============================================================================

void Document::noteDeleted(QMap<QString, QJsonObject>& gone, const QString& id)
{
    gone.insert(id, {{QStringLiteral("id"), id},
                     {QStringLiteral("deleted_by"), DeviceStore::deviceId()},
                     {QStringLiteral("deleted_at"), Revision::timeAfter({})}});
}

QJsonObject Document::mainFile(const std::set<TileCoord>& tiles)
{
    QJsonObject json = toJson();
    const QDateTime limit = QDateTime::currentDateTimeUtc().addDays(-Page::kKeepDeletedDays);
    // Undo may have brought it back
    const auto stillDeleted = [&](QMap<QString, QJsonObject>& gone, const auto& isBack) {
        QJsonArray list;
        for (auto it = gone.begin(); it != gone.end();) {
            if (isBack(it.key())
                || Revision::toDateTime(it->value(QStringLiteral("deleted_at")).toString()) < limit) {
                it = gone.erase(it);
            } else {
                list.append(*it);
                ++it;
            }
        }
        return list;
    };
    QJsonObject deleted = m_deletedUnknown;
    const auto setDeleted = [&](const char* kind, const QJsonArray& list) {
        if (!list.isEmpty()) {
            deleted[QLatin1String(kind)] = list;
        }
    };
    if (mode == Mode::Edgeless) {
        QJsonArray list;
        QSet<QString> keys;
        for (const TileCoord& coord : tiles) {
            const QString key = tileKey(coord);
            keys.insert(key);
            QJsonObject entry = m_tileUnknown.value(key);
            entry[QStringLiteral("id")] = key;
            if (const TileReach::Span span = m_reach.at(coord); m_reachKnown && !span.isNull()) {
                entry[QStringLiteral("reach")] = span.toJson();
            }
            list.append(entry);
        }
        json[QStringLiteral("tiles")] = list;
        setDeleted("tiles", stillDeleted(m_goneTiles, [&](const QString& key) { return keys.contains(key); }));
        QJsonArray layers;  // for good: a tile may be read again only after years
        for (const QJsonObject& entry : std::as_const(m_goneLayers)) {
            layers.append(entry);
        }
        setDeleted("layers", layers);
    } else {
        QJsonArray list;
        for (const QString& uuid : std::as_const(m_pageOrder)) {
            QJsonObject entry = m_pageMetadataUnknown.value(uuid);
            entry[QStringLiteral("id")] = uuid;
            if (const auto size = m_pageMetadata.find(uuid); size != m_pageMetadata.end()) {
                entry[QStringLiteral("width")] = size->second.width();
                entry[QStringLiteral("height")] = size->second.height();
            }
            // The PDF page, for pages without a file
            if (const auto page = m_pagePdfIndex.find(uuid); page != m_pagePdfIndex.end()) {
                entry[QStringLiteral("pdf_page")] = page->second;
            }
            // Only if it isn't the primary one
            if (const auto pdf = m_pagePdfSource.find(uuid);
                pdf != m_pagePdfSource.end() && !pdf->second.isEmpty()) {
                entry[QStringLiteral("pdf")] = pdf->second;
            }
            list.append(entry);
        }
        json[QStringLiteral("pages")] = list;
        setDeleted("pages", stillDeleted(m_gonePages, [&](const QString& uuid) {
            return m_pageMetadata.find(uuid) != m_pageMetadata.end();
        }));
    }
    if (!deleted.isEmpty()) {
        json[QStringLiteral("deleted")] = deleted;
    }
    m_revision.next();
    m_revision.write(json);
    return json;
}

void Document::readLists(const QJsonObject& json)
{
    m_revision = Revision::read(json);
    const QJsonObject deleted = json.value(QStringLiteral("deleted")).toObject();
    const auto readDeleted = [&](const char* kind, QMap<QString, QJsonObject>& gone) {
        const QJsonArray list = deleted.value(QLatin1String(kind)).toArray();
        for (const auto& value : list) {
            const QJsonObject entry = value.toObject();
            gone.insert(entry.value(QStringLiteral("id")).toString(), entry);
        }
    };
    readDeleted("pages", m_gonePages);
    readDeleted("tiles", m_goneTiles);
    readDeleted("layers", m_goneLayers);
    static constexpr const char* kKinds[] = {"pages", "tiles", "layers"};
    m_deletedUnknown = UnknownFields::of(deleted, kKinds);
    
    if (mode == Mode::Edgeless) {
        const QJsonArray tiles = json.value(QStringLiteral("tiles")).toArray();
        for (const auto& value : tiles) {
            const QJsonObject entry = value.toObject();
            const QString key = entry.value(QStringLiteral("id")).toString();
            TileCoord coord;
            if (!coordOfKey(key, coord)) {
                continue;
            }
            m_tileIndex.insert(coord);
            if (m_reachKnown) {
                m_reach.set(coord, TileReach::Span::fromJson(entry.value(QStringLiteral("reach")).toArray()));
            }
            static constexpr const char* kFields[] = {"id", "reach"};
            if (const QJsonObject unknown = UnknownFields::of(entry, kFields); !unknown.isEmpty()) {
                m_tileUnknown.insert(key, unknown);
            }
        }
        return;
    }
    if (!json.contains(QStringLiteral("pages"))) {
        qWarning() << "The notebook has no list of pages";
    }
    const QJsonArray pages = json.value(QStringLiteral("pages")).toArray();
    m_pageOrder.reserve(pages.size());
    for (const auto& value : pages) {
        const QJsonObject entry = value.toObject();
        const QString uuid = entry.value(QStringLiteral("id")).toString();
        if (uuid.isEmpty() || m_pageMetadata.find(uuid) != m_pageMetadata.end()) {
            continue;
        }
        m_pageOrder.append(uuid);
        // A4 for entries without a size
        m_pageMetadata[uuid] = QSizeF(entry.value(QStringLiteral("width")).toDouble(595.0),
                                      entry.value(QStringLiteral("height")).toDouble(842.0));
        if (entry.contains(QStringLiteral("pdf_page"))) {
            m_pagePdfIndex[uuid] = entry.value(QStringLiteral("pdf_page")).toInt();
        }
        if (const QString pdf = entry.value(QStringLiteral("pdf")).toString(); !pdf.isEmpty()) {
            m_pagePdfSource[uuid] = pdf;
        }
        static constexpr const char* kFields[] = {"id", "width", "height", "pdf_page", "pdf"};
        if (const QJsonObject unknown = UnknownFields::of(entry, kFields); !unknown.isEmpty()) {
            m_pageMetadataUnknown.insert(uuid, unknown);
        }
    }
    m_uuidCacheDirty = true;
}

QJsonObject Document::viewToJson() const
{
    QJsonObject view = m_viewUnknown;
    if (mode == Mode::Edgeless) {
        const auto toJson = [](const QPointF& point) {
            return QJsonObject{{QStringLiteral("x"), point.x()}, {QStringLiteral("y"), point.y()}};
        };
        view[QStringLiteral("active_layer")] = m_edgelessActiveLayerIndex;
        view[QStringLiteral("position")] = toJson(m_edgelessLastPosition);
        QJsonArray history;
        for (const QPointF& point : m_edgelessPositionHistory) {
            history.append(toJson(point));
        }
        view[QStringLiteral("position_history")] = history;
    } else {
        view[QStringLiteral("last_page")] = lastAccessedPage;
    }
    QJsonObject paths;
    for (const PdfSource& source : m_pdfSources) {
        if (!source.path.isEmpty()) {
            paths[source.id] = source.path;
        }
    }
    if (!paths.isEmpty()) {
        view[QStringLiteral("pdf_paths")] = paths;
    }
    return view;
}

void Document::readView(const QJsonObject& view)
{
    static constexpr const char* kFields[] = {"active_layer", "position", "position_history",
                                              "last_page", "pdf_paths"};
    m_viewUnknown = UnknownFields::of(view, kFields);
    const auto toPoint = [](const QJsonValue& value) {
        const QJsonObject json = value.toObject();
        return QPointF(json.value(QStringLiteral("x")).toDouble(), json.value(QStringLiteral("y")).toDouble());
    };
    lastAccessedPage = view.value(QStringLiteral("last_page")).toInt(0);
    m_edgelessActiveLayerIndex = qBound(0, view.value(QStringLiteral("active_layer")).toInt(0),
                                        qMax(0, static_cast<int>(m_edgelessLayers.size()) - 1));
    m_edgelessLastPosition = toPoint(view.value(QStringLiteral("position")));
    const QJsonArray history = view.value(QStringLiteral("position_history")).toArray();
    m_edgelessPositionHistory.clear();
    for (const auto& point : history) {
        m_edgelessPositionHistory.append(toPoint(point));
    }
    const QJsonObject paths = view.value(QStringLiteral("pdf_paths")).toObject();
    const QDir bundle(m_bundlePath);
    for (PdfSource& source : m_pdfSources) {
        const QString path = paths.value(source.id).toString();
        if (!path.isEmpty()) {
            source.path = path;
        } else if (!source.relativePath.isEmpty()) {
            source.path = QDir::cleanPath(bundle.absoluteFilePath(source.relativePath));
        } else if (!source.path.isEmpty()) {
            // Only its name is known here. Perhaps it is next to the notebook.
            source.path = QDir::cleanPath(bundle.absoluteFilePath(QStringLiteral("../") + source.path));
        }
    }
}

bool Document::saveView()
{
    if (m_bundlePath.isEmpty() || m_temporary) {
        return false;
    }
    const QJsonObject view = viewToJson();
    if (view == m_savedView) {
        return true;
    }
    if (!DeviceStore::saveView(id, m_bundlePath, view)) {
        return false;
    }
    m_savedView = view;
    return true;
}

bool Document::copyContainer(BundleSave& save, const QString& oldBundlePath, const QString& stem)
{
    for (const char* suffix : {".json", ".ocr.json"}) {
        const QString file = stem + QLatin1String(suffix);
        const QString source = oldBundlePath + QLatin1Char('/') + file;
        // PDF pages nothing was added to have no file
        if (QFile::exists(source) && !save.copy(source, file)) {
            return false;
        }
    }
    return true;
}

void Document::removeContainer(BundleSave& save, const QString& stem)
{
    save.remove(stem + QStringLiteral(".json"));
    save.remove(stem + QStringLiteral(".ocr.json"));
}

void Document::removeContainersOfOthers(BundleSave& save, const std::set<TileCoord>& tiles) const
{
    // Replacing a notebook: files it leaves behind would be taken for ours
    QSet<QString> ours;
    for (const TileCoord& coord : tiles) {
        ours.insert(QStringLiteral("tiles/") + tileKey(coord));
    }
    if (!isEdgeless()) {
        for (const QString& uuid : m_pageOrder) {
            ours.insert(QStringLiteral("pages/") + uuid);
        }
    }
    for (const QString& folder : {QStringLiteral("pages/"), QStringLiteral("tiles/")}) {
        const QStringList files = QDir(m_bundlePath + QLatin1Char('/') + folder)
                                      .entryList({QStringLiteral("*.json")}, QDir::Files);
        for (const QString& file : files) {
            const QString stem = folder + file.left(file.indexOf(QLatin1Char('.')));
            if (!ours.contains(stem)) {
                save.remove(folder + file);
            }
        }
    }
}

QStringList Document::unknownFiles(const QString& path)
{
    static constexpr const char* kFolders[] = {"assets", "pages", "tiles", "pdfs"};
    static constexpr const char* kFiles[] = {NotebookFile::kName, NotebookFile::kOldName};
    QStringList files;
    // Hidden ones belong to this app, or to sync programs and file managers
    const auto isHidden = [](const QString& name) { return name.startsWith(QLatin1Char('.')); };
    const QFileInfoList top = QDir(path).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& info : top) {
        const QString name = info.fileName();
        if (isHidden(name) || info.isSymLink()) {
            continue;
        }
        if (!info.isDir()) {
            if (!UnknownFields::contains(kFiles, name)) {
                files.append(name);
            }
            continue;
        }
        if (UnknownFields::contains(kFolders, name)) {
            continue;
        }
        QDirIterator it(info.filePath(), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = QDir(path).relativeFilePath(it.next());
            const QStringList parts = file.split(QLatin1Char('/'));
            if (std::none_of(parts.cbegin(), parts.cend(), isHidden)) {
                files.append(file);
            }
        }
    }
    return files;
}

bool Document::saveBundle(const QString& path, bool finalize)
{
    ++m_bundleWrites;  // whatever is being read may be outdated
    // Save old bundle path before overwriting - needed for copying evicted tiles/pages
    QString oldBundlePath = m_bundlePath;
    const bool newPlace = QDir::cleanPath(oldBundlePath) != QDir::cleanPath(path);
    const bool savingToNewLocation = newPlace && !oldBundlePath.isEmpty();
    if (isReadOnly() && (!newPlace || m_readOnly == ReadOnly::NewerVersion)) {
        qWarning() << "Not saved, as it is open for reading only:" << oldBundlePath;
        return false;
    }
    // Complete writes against the old bundle before Save As changes the path
    // and before any page/tile JSON is serialized.
    flushPendingImageWrites();
    if (!BundleSave::finish(path) || !BundleSave::finish(oldBundlePath)) {
        return false;
    }
    // From here on, 1.x can't open it any more. Usually the DocumentManager has made
    // the copy already, without keeping the user waiting.
    const bool upgrading = m_oldFormat && !newPlace;
    if (upgrading && !makeOldCopy()) {
        return false;
    }
    m_bundlePath = path;

#ifdef Q_OS_HARMONY
    // A regular file can be sitting where the bundle directory needs to go: the
    // system save picker creates an empty file at the chosen path before handing
    // it back, and builds before the picker was bypassed left those behind.
    // Without clearing it, every later save to that name fails on mkpath. The
    // save dialog has already confirmed the overwrite by this point, and the
    // emptiness check keeps this from touching anything that holds data.
    if (QFileInfo(path).isFile() && QFileInfo(path).size() == 0) {
        QFile::remove(path);
    }
#endif

    // From here on, nothing changes in the notebook before save.commit(). The
    // exceptions only ever add files: the marker, images, and bundled PDFs, whose
    // existing pages keep their places.
    BundleSave save(path);

    // Phase P.1.1: Write .snb_marker file to identify this as a SpeedyNote bundle
    QString markerPath = path + "/.snb_marker";
    if (!QFile::exists(markerPath)) {
        QFile markerFile(markerPath);
        if (markerFile.open(QIODevice::WriteOnly)) {
            // Empty file - existence is enough to identify the bundle
            markerFile.close();
        }
    }
    
    // Phase O1.6: Create assets directory for object files (images, etc.)
    if (!QDir().mkpath(path + "/assets/images")) {
        qWarning() << "Cannot create assets/images directory" << path;
        m_bundlePath = oldBundlePath;
        return false;
    }

    // Copy existing assets before saveUnsavedImages(). Otherwise every loaded
    // original-format image appears missing in the new bundle and is needlessly
    // re-encoded from its pixmap, while evicted pages can retain dangling paths
    // if the later best-effort copy fails.
    if (savingToNewLocation) {
        const QDir oldBundle(oldBundlePath);
        QDirIterator assets(oldBundlePath + "/assets", QDir::Files, QDirIterator::Subdirectories);
        while (assets.hasNext()) {
            const QString source = assets.next();
            const QString file = oldBundle.relativeFilePath(source);
            const QString target = path + QLatin1Char('/') + file;
            // Images are named after their content. Anything else, such as the
            // linked notes, may differ from what a replaced notebook had there.
            const bool copied = !file.startsWith(QLatin1String("assets/images/"))
                ? save.copy(source, file)
                : QFile::exists(target) || BundleSave::copyFile(source, target);
            if (!copied) {
                qWarning() << "Failed to copy asset" << source << "to" << target;
                m_bundlePath = oldBundlePath;
                return false;
            }
        }
        const QStringList others = unknownFiles(oldBundlePath);
        for (const QString& file : others) {
            if (!save.copy(oldBundle.filePath(file), file)) {
                qWarning() << "Failed to copy" << file << "of" << oldBundlePath;
                m_bundlePath = oldBundlePath;
                return false;
            }
        }
    }
    
    // Phase O2 (BF.2): Save any unsaved images to assets folder BEFORE saving page JSON.
    // 
    // This is critical for images pasted into a NEW document before first save:
    // - When paste happens, bundlePath is empty, so saveToAssets() is skipped
    // - The image exists only as cachedPixmap with imagePath = ""
    // - Here we finally have a bundle path, so we can save images and set imagePath
    // - Then the serialized page JSON will have the correct imagePath reference
    if (saveUnsavedImages(path) < 0) {
        m_bundlePath = oldBundlePath;
        return false;
    }

    // Plan A2 / Q7.2: drop any PDF source no page references anymore (e.g. after
    // deleting all pages backed by an imported source, or every primary-PDF page).
    // Done before the relative-path refresh and toJson() below so the serialized
    // pdf_sources[] and legacy pdf_path mirror reflect only live sources.
    // Only a change to the pages can make one unused; looking at all of them each
    // time would take longer the more there are.
    const QStringList unusedPdfs =
        m_listChanged || newPlace ? pruneUnreferencedSources() : QStringList();

    // Save As must carry existing bundled fallbacks to the new bundle before
    // finalization decides that every referenced page is already materialized.
    if (!oldBundlePath.isEmpty()
        && QDir::cleanPath(oldBundlePath) != QDir::cleanPath(path)) {
        for (const PdfSource& source : m_pdfSources) {
            if (!source.bundled || source.bundledFile.isEmpty()) continue;
            const QString oldFile =
                QDir(oldBundlePath).absoluteFilePath(source.bundledFile);
            const QString newFile = QDir(path).absoluteFilePath(source.bundledFile);
            if (!QFileInfo::exists(oldFile) || !QDir().mkpath(QFileInfo(newFile).absolutePath())
                || !BundleSave::copyFile(oldFile, newFile)) {
                qWarning() << "Cannot copy bundled PDF during Save As:" << oldFile;
                m_bundlePath = oldBundlePath;
                return false;
            }
        }
    }

    // Plan B2 (Q12.1 Option D): on finalize (document close / .snbx export), graft
    // each non-primary imported source's referenced pages into a bundled mini-PDF so
    // the bundle is self-contained. Done before the relative-path refresh and toJson()
    // so the serialized pdf_sources[] carry bundled/bundled_file/page_map. Ordinary
    // saves/autosaves pass finalize=false and skip this entirely.
    if (finalize) {
        QString materializeError;
        materializeSources(&materializeError);
        if (needsMaterialization()) {
            qWarning() << "Cannot finalize bundle PDF sources:" << materializeError;
            m_bundlePath = oldBundlePath;
            return false;
        }
    }
    
    // Refresh each PDF source's relative path against the bundle location so the
    // serialized pdf_sources[]/pdf_relative_path reflect the current save target.
    {
        QDir bundleDir(path);
        for (PdfSource& s : m_pdfSources) {
            // Found only because of where it is from the notebook: it doesn't move along
            if (savingToNewLocation && !s.relativePath.isEmpty() && !QFileInfo::exists(s.path)) {
                const QString found = QDir(oldBundlePath).absoluteFilePath(s.relativePath);
                if (QFileInfo::exists(found)) {
                    s.path = QDir::cleanPath(found);
                }
            }
            // The PDF may be at another place on each device. As long as the path
            // leads to it here, it isn't changed back and forth.
            const bool works = !newPlace && !s.relativePath.isEmpty()
                && QFileInfo::exists(bundleDir.absoluteFilePath(s.relativePath));
            if (!works && !s.path.isEmpty() && (newPlace || QFileInfo::exists(s.path))) {
                s.relativePath = bundleDir.relativeFilePath(s.path);
            }
        }
    }
    
    const auto fail = [&] {
        m_bundlePath = oldBundlePath;
        return false;
    };
    
    // ========== PAGES AND TILES ==========
    std::set<TileCoord> newTiles;  // not on disk yet
    std::set<TileCoord> savedTiles;
    if (mode == Mode::Edgeless) {
        for (const auto& pair : m_tiles) {
            const TileCoord coord = pair.first;
            if (m_tileIndex.count(coord) == 0) {
                newTiles.insert(coord);
                m_listChanged = true;
            }
            // When saving to new location: save ALL in-memory tiles
            // When saving to same location: only save dirty/new tiles
            if (newPlace || m_dirtyTiles.count(coord) > 0 || m_tileIndex.count(coord) == 0) {
                if (!addTileTo(save, coord, oldBundlePath)) {
                    return fail();
                }
                savedTiles.insert(coord);
            }
        }
        if (savingToNewLocation) {
            // Tiles on disk but not in memory
            for (const TileCoord& coord : m_tileIndex) {
                if (m_tiles.find(coord) == m_tiles.end()
                    && !copyContainer(save, oldBundlePath, QStringLiteral("tiles/") + tileKey(coord))) {
                    return fail();
                }
            }
        }
        for (const TileCoord& coord : m_deletedTiles) {
            if (m_tileIndex.count(coord) == 0 && newTiles.count(coord) == 0) {
                removeContainer(save, QStringLiteral("tiles/") + tileKey(coord));
            }
        }
    } else {
        for (const auto& [uuid, pagePtr] : m_loadedPages) {
            // Skip pristine PDF pages - they can be synthesized from manifest
            if (pagePtr->isPlainPdfPage()) {
                // Ensure PDF page index is tracked for synthesis
                if (m_pagePdfIndex.find(uuid) == m_pagePdfIndex.end()) {
                    m_pagePdfIndex[uuid] = pagePtr->pdfPageNumber;
                    m_listChanged = true;
                }
                // Track the page's source for synthesis (non-primary only).
                if (!pagePtr->pdfSourceId.isEmpty() && m_pagePdfSource[uuid] != pagePtr->pdfSourceId) {
                    m_pagePdfSource[uuid] = pagePtr->pdfSourceId;
                    m_listChanged = true;
                }
                // Its file is from when it had content. If nothing was changed
                // here, there was none, and one that is there now was away.
                if (newPlace || m_dirtyPages.count(uuid) > 0) {
                    save.remove(QStringLiteral("pages/%1.json").arg(uuid));
                }
                continue;
            }
            // When saving to new location: save ALL in-memory pages (with content)
            // When saving to same location: only save dirty pages
            if ((newPlace || m_dirtyPages.count(uuid) > 0) && !addPageTo(save, uuid, pagePtr.get())) {
                return fail();
            }
        }
        if (savingToNewLocation) {
            for (const QString& uuid : m_pageOrder) {
                if (m_loadedPages.find(uuid) != m_loadedPages.end()) {
                    continue;
                }
                const QString stem = QStringLiteral("pages/") + uuid;
                if (!QFile::exists(oldBundlePath + QLatin1Char('/') + stem + QStringLiteral(".json"))
                    && m_pagePdfIndex.count(uuid) > 0) {
                    // Nothing on it; an older version of this notebook may differ
                    removeContainer(save, stem);
                } else if (!copyContainer(save, oldBundlePath, stem)) {
                    return fail();
                }
            }
        }
        for (const QString& uuid : m_deletedPages) {
            removeContainer(save, QStringLiteral("pages/") + uuid);
        }
    }
    if (newPlace) {
        std::set<TileCoord> all = m_tileIndex;
        all.insert(newTiles.cbegin(), newTiles.cend());
        removeContainersOfOthers(save, all);
    }
    
    // ========== MAIN FILE ==========
    // Only if it changed: it has a line for each page, and between devices that
    // share the notebook it is the file that both would change.
    updateReach();
    const QJsonObject header = toJson();
    const bool writeMain = newPlace || m_oldFormat || m_listChanged || header != m_writtenHeader;
#ifdef SPEEDYNOTE_DEBUG
    if (!writeMain && checkMainFile && !mainFileIsCurrent(path)) {
        qFatal("The list of pages changed, but m_listChanged isn't set");
    }
#endif
    if (writeMain) {
        std::set<TileCoord> all = m_tileIndex;
        all.insert(newTiles.cbegin(), newTiles.cend());
        // Last, for programs that read the folder while it is being changed
        if (!save.write(QLatin1String(NotebookFile::kName), NotebookFile::toData(mainFile(all)))) {
            return fail();
        }
        save.remove(QLatin1String(NotebookFile::kOldName));
        // Until now, the paths of the PDFs were in the old main file only
        if (m_oldFormat && upgrading) {
            m_savedView = {};
            saveView();
        }
    }
    if (!save.commit()) {
        qWarning() << "Cannot save bundle" << path;
        return fail();
    }
    
    // ========== SAVED: only now is nothing dirty any more ==========
    if (writeMain) {
        m_writtenHeader = header;
        m_listChanged = false;
        m_oldFormat = false;
    }
    if (mode == Mode::Edgeless) {
        for (const TileCoord& coord : savedTiles) {
            tileWasSaved(coord);
        }
        m_deletedTiles.clear();
        m_dirtyTiles.clear();
    } else {
        m_deletedPages.clear();
        m_dirtyPages.clear();
    }
    
    for (const QString& file : unusedPdfs) {
        QFile::remove(path + QLatin1Char('/') + file);  // a leftover at worst
    }
    
    if (savingToNewLocation) {
        restoreSavedVersions(oldBundlePath);  // the original stays as it was saved
    } else {
        m_savedVersions.clear();
        QDir(path + QLatin1Char('/') + QLatin1String(kUnsavedFolder)).removeRecursively();
    }
    
    m_lazyLoadEnabled = true;
    clearModified();
    if (newPlace) {
        m_readOnly = ReadOnly::No;
        m_savedView = {};
    }
    saveView();
    m_listChanged = false;  // set by tileWasSaved() for what was just listed
    
    return true;
}

bool Document::makeOldCopy(NotebookUpgrade::Progress* progress)
{
    if (!needsOldCopy()) {
        return true;
    }
    QSet<QString> onlyNew;
    for (auto it = m_savedVersions.cbegin(); it != m_savedVersions.cend(); ++it) {
        if (!it.value()) {
            onlyNew.insert(it.key());
        }
    }
    m_oldCopy = NotebookUpgrade::makeOldCopy(m_bundlePath, progress, onlyNew);
    return m_oldCopy.done();
}

bool Document::saveWithoutUpgrade()
{
    // The same as when pages leave memory: after a crash, they are taken in
    return isOldFormat() && saveDirtyContainers();
}

#ifdef SPEEDYNOTE_DEBUG
bool Document::mainFileIsCurrent(const QString& path)
{
    const Revision before = m_revision;
    std::set<TileCoord> tiles = m_tileIndex;
    QJsonObject should = mainFile(tiles);
    m_revision = before;
    QJsonObject is = NotebookFile::read(path).json;
    for (const char* field : {Revision::kNumber, Revision::kBy, Revision::kAt}) {
        should.remove(QLatin1String(field));
        is.remove(QLatin1String(field));
    }
    // Through a file and back, as numbers are kept in different ways
    should = QJsonDocument::fromJson(NotebookFile::toData(should)).object();
    if (should != is) {
        qWarning().noquote() << "Should be:" << NotebookFile::toData(should).left(4000)
                             << "\nis:" << NotebookFile::toData(is).left(4000);
    }
    return should == is;
}
#endif

Document::ReadOnly Document::readOnlyReason(const QString& path, bool mayEdit)
{
    if (!mayEdit) {
        return ReadOnly::NewerVersion;
    }
    if (NotebookUpgrade::isOldCopy(path)) {
        return ReadOnly::OldCopy;
    }
#ifndef Q_OS_HARMONY  // its user folders don't say what is allowed
#ifdef Q_OS_WIN
    const QNtfsPermissionCheckGuard guard;
#endif
    for (const char* part : {"", "/pages", "/tiles", "/notebook.json", "/document.json"}) {
        const QFileInfo info(path + QLatin1String(part));
        if (info.exists() && !info.isWritable()) {
            return ReadOnly::NoPermission;
        }
    }
#endif
    return ReadOnly::No;
}

std::unique_ptr<Document> Document::loadBundle(const QString& path, QString* error)
{
    // A save that was interrupted after it was complete still counts
    const bool settled = BundleSave::finish(path);
    const NotebookFile::Contents contents = NotebookFile::read(path);
    if (!contents.ok()) {
        qWarning() << "Cannot open" << path << contents.error;
        if (error) {
            *error = contents.error;
        }
        return nullptr;
    }
    
    auto doc = Document::fromJson(contents.json);
    doc->m_bundlePath = path;
    doc->m_lazyLoadEnabled = true;
    doc->m_oldFormat = contents.old;
    doc->m_readOnly = readOnlyReason(path, contents.mayEdit);
    
    // Ensure at least one layer exists for edgeless mode
    if (doc->isEdgeless() && doc->m_edgelessLayers.empty()) {
        LayerDefinition defaultLayer;
        defaultLayer.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        defaultLayer.name = "Layer 1";
        doc->m_edgelessLayers.push_back(defaultLayer);
    }
    
    doc->readLists(contents.json);
    
    // What this device knows about it. 1.x has that in the notebook itself, and may
    // have been used since.
    QJsonObject view = DeviceStore::view(doc->id, path);
    if (view.isEmpty()
        || (contents.old && QFileInfo(NotebookFile::currentPath(path)).lastModified()
                > DeviceStore::viewTime(doc->id, path))) {
        view = contents.view;
    }
    doc->readView(view);
    doc->m_savedView = doc->viewToJson();
    doc->m_writtenHeader = doc->toJson();
    doc->m_listChanged = false;  // what is taken in below sets it again
    
    if (settled && !contents.old && !doc->isReadOnly()) {
        doc->setAsideOldMainFile();
    }
    if (settled) {
        doc->takeInUnlistedFiles();
    }
    
    // ========== RESOLVE & LOAD PDF SOURCES ==========
    // Probe all referenced sources through the same validated candidate resolver used
    // by rendering/search/export. This makes missing or corrupt non-primary sources
    // visible to the UI immediately instead of waiting for their first repaint.
    if (!doc->m_pdfSources.empty()) {
        // Preserve the established API contract: the primary provider is eager,
        // while imported sources remain path-probed and open lazily on first use.
        if (doc->primarySource()) {
            doc->providerForSource(QString());
        }
        const QVector<PdfSourceHealth> health = doc->pdfSourceHealthSnapshot();
        for (const PdfSourceHealth& item : health) {
            if (item.requiresRepair()) {
                qWarning() << "loadBundle: PDF source needs repair:"
                           << item.title << item.activePath;
            }
        }
    }
    
    return doc;
}

void Document::setAsideOldMainFile()
{
    const QString old = m_bundlePath + QLatin1Char('/') + QLatin1String(NotebookFile::kOldName);
    const QFileInfo info(old);
    if (!info.exists()) {
        return;
    }
    // 1.x had the notebook open while this version upgraded it, or a sync program
    // brought the file back. The pages it wrote are there and get taken in like
    // after a crash. What its list says is kept, but not guessed at.
    const QString name = QStringLiteral("document (SpeedyNote 1.x, %1)")
        .arg(info.lastModified().toString(QStringLiteral("yyyy-MM-dd hh-mm-ss")));
    QString target = name + QStringLiteral(".json");
    for (int i = 2; QFileInfo::exists(m_bundlePath + QLatin1Char('/') + target); ++i) {
        target = name + QStringLiteral(" %1.json").arg(i);
    }
    BundleSave save(m_bundlePath);
    if (save.copy(old, target)) {
        save.remove(QLatin1String(NotebookFile::kOldName));
        if (save.commit()) {
            m_setAsideFile = target;
        }
    }
}

bool Document::deletedSince(const QMap<QString, QJsonObject>& gone, const QString& id,
                            const QFileInfo& file, const QJsonObject& json)
{
    const auto it = gone.constFind(id);
    if (it == gone.constEnd()) {
        return false;
    }
    const QString deletedAt = it->value(QStringLiteral("deleted_at")).toString();
    const Revision revision = Revision::read(json);
    return revision.at.isEmpty() ? file.lastModified() <= Revision::toDateTime(deletedAt)
                                 : revision.at <= deletedAt;
}

QFileInfoList Document::unlistedPages(const QString& path, const QSet<QString>& listed)
{
    // Asking for the age of every file would slow down opening large notebooks
    const QDateTime manifestTime = QFileInfo(NotebookFile::currentPath(path)).lastModified();
    const QDir folder(path + QStringLiteral("/pages"));
    QFileInfoList unlisted;
    const QStringList names = folder.entryList(QDir::Files, QDir::NoSort);
    for (const QString& name : names) {
        const QString uuid = name.chopped(qMin(name.size(), 5));
        if (name.endsWith(QLatin1String(".json")) && !listed.contains(uuid)
            && !QUuid::fromString(uuid).isNull()) {
            const QFileInfo info(folder.filePath(name));
            // Older ones are leftovers, for example of pages that were discarded
            if (info.lastModified() > manifestTime) {
                unlisted.append(info);
            }
        }
    }
    std::sort(unlisted.begin(), unlisted.end(), [](const QFileInfo& a, const QFileInfo& b) {
        return a.lastModified() < b.lastModified();
    });
    return unlisted;
}

void Document::takeInUnlistedFiles()
{
    // Pages and tiles are also written when they leave memory, before the save
    // that lists them. After a crash, only their files know about them.
    if (isEdgeless()) {
        const QStringList files = QDir(m_bundlePath + QStringLiteral("/tiles"))
                                      .entryList(QDir::Files, QDir::NoSort);
        for (const QString& file : files) {
            TileCoord coord;
            if (!file.endsWith(QLatin1String(".json"))
                || !coordOfKey(QStringView(file).chopped(5), coord) || m_tileIndex.count(coord) > 0) {
                continue;
            }
            const QString key = tileKey(coord);
            if (m_goneTiles.contains(key)) {
                QFile tile(m_bundlePath + QStringLiteral("/tiles/") + file);
                if (!tile.open(QIODevice::ReadOnly)
                    || deletedSince(m_goneTiles, key, QFileInfo(tile),
                                    QJsonDocument::fromJson(tile.readAll()).object())) {
                    continue;
                }
            }
            // Whatever its age: up to 2.0.0-alpha1, a tile that could not be read
            // once was dropped from the list, but its file stayed.
            if (m_tileIndex.insert(coord).second) {
                m_listChanged = true;
                m_reachKnown = false;  // of this one
                qInfo() << "Recovered tile" << file << "of" << m_bundlePath;
            }
        }
        return;
    }

    const QFileInfoList unlisted =
        unlistedPages(m_bundlePath, QSet<QString>(m_pageOrder.cbegin(), m_pageOrder.cend()));
    for (const QFileInfo& info : unlisted) {
        const QString uuid = info.completeBaseName();
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        if (json.value(QStringLiteral("uuid")).toString() != uuid
            || deletedSince(m_gonePages, uuid, info, json)) {
            continue;
        }
        m_pageOrder.append(uuid);
        m_listChanged = true;
        m_pageMetadata[uuid] = QSizeF(json.value(QStringLiteral("width")).toDouble(816),
                                      json.value(QStringLiteral("height")).toDouble(1056));
        const int pdfPage = json.value(QStringLiteral("pdfPageNumber")).toInt(-1);
        if (pdfPage >= 0) {
            m_pagePdfIndex[uuid] = pdfPage;
            const QString source = json.value(QStringLiteral("pdfSourceId")).toString();
            if (!source.isEmpty()) {
                m_pagePdfSource[uuid] = source;
            }
        }
        ++m_recoveredPages;
        qInfo() << "Recovered page" << uuid << "of" << m_bundlePath;
    }
}

bool Document::giveNewId(const QString& path, const QString& name)
{
    const QString newId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return changeMainFile(path, [&](QJsonObject& json, bool old) {
        json[old ? QStringLiteral("notebook_id") : QStringLiteral("id")] = newId;
        if (!name.isEmpty()) {
            json[QStringLiteral("name")] = name;
        }
    });
}

bool Document::duplicate(const QString& path, const QString& copy, const QString& name)
{
    // Half of a save would be in the copy
    const QString unsaved = QLatin1String(kUnsavedFolder) + QLatin1Char('/');
    if (!BundleSave::finish(path)
        || !BundleSave::copyFolder(path, copy, [&](const QString& file) {
               return file.startsWith(unsaved) ? QString() : path + QLatin1Char('/') + file;
           })
        || !giveNewId(copy, name)) {
        return false;
    }
    if (const QJsonObject view = DeviceStore::view(peekBundleId(path), path); !view.isEmpty()) {
        DeviceStore::saveView(peekBundleId(copy), copy, view);
    }
    return true;
}

bool Document::rename(const QString& path, const QString& name)
{
    return changeMainFile(path, [&](QJsonObject& json, bool) { json[QStringLiteral("name")] = name; });
}

bool Document::changeMainFile(const QString& path,
                              const std::function<void(QJsonObject& json, bool old)>& change)
{
    // In the format it has: this is no reason to upgrade it
    if (!BundleSave::finish(path)) {
        return false;
    }
    const NotebookFile::Contents contents = NotebookFile::read(path);
    const QString name = NotebookFile::currentName(path);
    QFile in(path + QLatin1Char('/') + name);
    if (!contents.ok() || !contents.mayEdit || !in.open(QIODevice::ReadOnly)) {
        return false;
    }
    QJsonObject json = QJsonDocument::fromJson(in.readAll()).object();
    in.close();
    change(json, contents.old);
    if (!contents.old) {
        Revision revision = Revision::read(json);
        revision.next();
        revision.write(json);
    }
    QSet<QString> listed;
    const QJsonArray pages = contents.json.value(QStringLiteral("pages")).toArray();
    for (const auto& page : pages) {
        listed.insert(page.toObject().value(QStringLiteral("id")).toString());
    }
    const QFileInfoList unlisted = unlistedPages(path, listed);
    BundleSave save(path);
    if (!save.write(name, NotebookFile::toData(json)) || !save.commit()) {
        return false;
    }
    // Pages that wait to be recovered have to stay newer than the list. Some file
    // systems count in steps of two seconds.
    for (const QFileInfo& info : unlisted) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadWrite)
            || !file.setFileTime(QDateTime::currentDateTime().addSecs(3), QFileDevice::FileModificationTime)) {
            qWarning() << "Cannot mark as new:" << info.filePath();
        }
    }
    return true;
}

QString Document::peekBundleId(const QString& path)
{
    const NotebookFile::Contents contents = NotebookFile::read(path);
    return contents.ok() ? contents.id() : QString();
}

// =============================================================================
// Edgeless Layer Manifest API (Phase 5.6)
// =============================================================================

const LayerDefinition* Document::edgelessLayerDef(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return nullptr;
    }
    return &m_edgelessLayers[index];
}

QString Document::edgelessLayerId(int index) const
{
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return QString();
    }
    return m_edgelessLayers[index].id;
}

int Document::addEdgelessLayer(const QString& name)
{
    if (isReadOnly()) {
        return -1;
    }
    LayerDefinition layerDef;
    layerDef.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    layerDef.name = name.isEmpty() ? QString("Layer %1").arg(m_edgelessLayers.size() + 1) : name;
    
    m_edgelessLayers.push_back(layerDef);
    markModified();
    
    int newIndex = static_cast<int>(m_edgelessLayers.size()) - 1;
    
    // Phase 5.6.8: Add layer to all loaded tiles
    for (auto& [coord, tile] : m_tiles) {
        VectorLayer* layer = tile->addLayer(layerDef.name);
        layer->id = layerDef.id;
        layer->visible = layerDef.visible;
        layer->opacity = layerDef.opacity;
        layer->locked = layerDef.locked;
        tile->activeLayerIndex = m_edgelessActiveLayerIndex;
    }
    
    return newIndex;
}

void Document::noteLayerDeleted(int index, const QString& into)
{
    // Tiles that can't be read now may still have strokes and objects on it
    const QString id = m_edgelessLayers[index].id;
    noteDeleted(m_goneLayers, id);
    QJsonObject& entry = m_goneLayers[id];
    entry[QStringLiteral("below")] = index > 0 ? m_edgelessLayers[index - 1].id : QString();
    if (!into.isEmpty()) {
        entry[QStringLiteral("into")] = into;
    }
}

bool Document::removeEdgelessLayer(int index)
{
    if (isReadOnly()) {
        return false;
    }
    // Don't remove the last layer
    if (m_edgelessLayers.size() <= 1) {
        return false;
    }
    
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return false;
    }
    
    // CR-L13: Load all evicted tiles so we remove strokes everywhere
    loadAllEvictedTiles();
    
    noteLayerDeleted(index);
    m_edgelessLayers.erase(m_edgelessLayers.begin() + index);
    
    // CR-L12: Properly adjust active layer index
    if (index < m_edgelessActiveLayerIndex) {
        // Removed layer was below active, shift down
        m_edgelessActiveLayerIndex--;
    } else if (m_edgelessActiveLayerIndex >= static_cast<int>(m_edgelessLayers.size())) {
        // Active was the removed layer or above
        m_edgelessActiveLayerIndex = static_cast<int>(m_edgelessLayers.size()) - 1;
    }
    if (m_edgelessActiveLayerIndex < 0) {
        m_edgelessActiveLayerIndex = 0;
    }
    
    markModified();
    
    // Phase 5.6.8: Remove layer from all loaded tiles
    // Collect tile coords first since we may need to remove empty tiles
    std::vector<TileCoord> tileCoords;
    tileCoords.reserve(m_tiles.size());
    for (const auto& [coord, tile] : m_tiles) {
        tileCoords.push_back(coord);
    }
    
    for (const auto& coord : tileCoords) {
        auto it = m_tiles.find(coord);
        if (it == m_tiles.end()) continue;
        
        Page* tile = it->second.get();
        if (index < tile->layerCount()) {
            tile->removeLayer(index);
        }
        // Also adjust tile's active layer index
        if (tile->activeLayerIndex >= tile->layerCount()) {
            tile->activeLayerIndex = tile->layerCount() - 1;
        }
        m_dirtyTiles.insert(coord);
        
        // CR-L13 fix: Remove tile if it's now empty
        removeTileIfEmpty(coord.first, coord.second);
    }
    
    return true;
}

bool Document::moveEdgelessLayer(int from, int to)
{
    if (isReadOnly()) {
        return false;
    }
    int count = static_cast<int>(m_edgelessLayers.size());
    
    if (from < 0 || from >= count || to < 0 || to >= count || from == to) {
        return false;
    }
    
    // Extract the layer
    LayerDefinition layer = std::move(m_edgelessLayers[from]);
    m_edgelessLayers.erase(m_edgelessLayers.begin() + from);
    m_edgelessLayers.insert(m_edgelessLayers.begin() + to, std::move(layer));
    
    // Adjust active layer index
    if (m_edgelessActiveLayerIndex == from) {
        m_edgelessActiveLayerIndex = to;
    } else if (from < m_edgelessActiveLayerIndex && to >= m_edgelessActiveLayerIndex) {
        m_edgelessActiveLayerIndex--;
    } else if (from > m_edgelessActiveLayerIndex && to <= m_edgelessActiveLayerIndex) {
        m_edgelessActiveLayerIndex++;
    }
    
    markModified();
    
    // Phase 5.6.8: Move layer on all loaded tiles
    // Their files name the layers by id, so nothing changes in there
    for (auto& [coord, tile] : m_tiles) {
        tile->moveLayer(from, to);
    }
    
    return true;
}

bool Document::mergeEdgelessLayers(int targetIndex, const QVector<int>& sourceIndices)
{
    if (isReadOnly()) {
        return false;
    }
    // Validate target index
    if (targetIndex < 0 || targetIndex >= static_cast<int>(m_edgelessLayers.size())) {
        return false;
    }
    
    // Validate all source indices
    for (int idx : sourceIndices) {
        if (idx < 0 || idx >= static_cast<int>(m_edgelessLayers.size())) {
            return false;
        }
        if (idx == targetIndex) {
            return false;  // Can't merge layer into itself
        }
    }
    
    // Ensure we don't remove all layers
    if (sourceIndices.size() >= static_cast<int>(m_edgelessLayers.size())) {
        return false;
    }
    
    // CR-L13: Load all evicted tiles so we merge strokes everywhere
    loadAllEvictedTiles();
    
    // For each loaded tile: move strokes from source layers to target layer
    for (auto& [coord, tile] : m_tiles) {
        VectorLayer* target = tile->layer(targetIndex);
        if (!target) continue;
        
        // Collect strokes from all source layers
        for (int srcIdx : sourceIndices) {
            VectorLayer* source = tile->layer(srcIdx);
            if (source) {
                // Move all strokes to target
                for (VectorStroke& stroke : source->strokes()) {
                    target->addStroke(std::move(stroke));
                }
                source->clear();
            }
        }
        
        m_dirtyTiles.insert(coord);
    }
    
    // Remove source layers from manifest and tiles (in reverse order to preserve indices)
    QVector<int> sortedSources = sourceIndices;
    std::sort(sortedSources.begin(), sortedSources.end(), std::greater<int>());
    
    // Collect tile coords first since we may need to remove empty tiles later
    std::vector<TileCoord> tileCoords;
    tileCoords.reserve(m_tiles.size());
    for (const auto& [coord, tile] : m_tiles) {
        tileCoords.push_back(coord);
    }
    
    const QString targetId = m_edgelessLayers[targetIndex].id;
    for (int srcIdx : sortedSources) {
        // Remove from manifest
        noteLayerDeleted(srcIdx, targetId);
        m_edgelessLayers.erase(m_edgelessLayers.begin() + srcIdx);
        
        // Remove from all tiles
        for (const auto& coord : tileCoords) {
            auto it = m_tiles.find(coord);
            if (it == m_tiles.end()) continue;
            
            Page* tile = it->second.get();
            if (srcIdx < tile->layerCount()) {
                tile->removeLayer(srcIdx);
            }
        }
        
        // CR-L12: Adjust active layer index when removing layers below it
        if (srcIdx < m_edgelessActiveLayerIndex) {
            m_edgelessActiveLayerIndex--;
        }
    }
    
    // CR-L13: Check for empty tiles after all layer removals
    // (In merge, strokes are moved to target, so tiles typically won't be empty,
    // but check anyway for safety and code consistency)
    for (const auto& coord : tileCoords) {
        removeTileIfEmpty(coord.first, coord.second);
    }
    
    // Final clamp in case active was one of the removed layers
    if (m_edgelessActiveLayerIndex >= static_cast<int>(m_edgelessLayers.size())) {
        m_edgelessActiveLayerIndex = static_cast<int>(m_edgelessLayers.size()) - 1;
    }
    if (m_edgelessActiveLayerIndex < 0) {
        m_edgelessActiveLayerIndex = 0;
    }
    
    markModified();
    
    return true;
}

int Document::duplicateEdgelessLayer(int index)
{
    if (isReadOnly()) {
        return -1;
    }
    // Validate index
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return -1;
    }
    
    // Create new layer definition as a copy of the original
    LayerDefinition newDef;
    newDef.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    newDef.name = m_edgelessLayers[index].name + " Copy";
    newDef.visible = m_edgelessLayers[index].visible;
    newDef.opacity = m_edgelessLayers[index].opacity;
    newDef.locked = false;  // Unlock the copy for immediate editing
    newDef.unknown = m_edgelessLayers[index].unknown;
    
    // The strokes in the others would be missing in the copy
    loadAllEvictedTiles();
    
    // Insert at index + 1 (above the original)
    int newIndex = index + 1;
    m_edgelessLayers.insert(m_edgelessLayers.begin() + newIndex, newDef);
    
    // For each loaded tile: duplicate the layer's strokes
    for (auto& [coord, tile] : m_tiles) {
        VectorLayer* source = tile->layer(index);
        
        // Create new layer in tile at the same position
        // First, add a layer at the end, then move it to newIndex
        VectorLayer* newLayer = tile->addLayer(newDef.name);
        if (!newLayer) continue;
        
        // Copy properties
        newLayer->id = newDef.id;  // or its strokes would not be found again
        newLayer->visible = newDef.visible;
        newLayer->opacity = newDef.opacity;
        newLayer->locked = newDef.locked;
        
        // Deep copy strokes with new UUIDs
        if (source) {
            newLayer->unknown = source->unknown;
            for (const VectorStroke& stroke : source->strokes()) {
                VectorStroke copy = stroke;  // Copy all properties
                copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);  // New UUID
                newLayer->addStroke(std::move(copy));
            }
        }
        
        // Move the new layer from the end to the correct position
        int lastIndex = tile->layerCount() - 1;
        if (lastIndex != newIndex) {
            tile->moveLayer(lastIndex, newIndex);
        }
        
        if (!newLayer->isEmpty()) {
            m_dirtyTiles.insert(coord);
        }
    }
    
    // Adjust active layer index if it's at or above the insertion point
    if (m_edgelessActiveLayerIndex >= newIndex) {
        m_edgelessActiveLayerIndex++;
    }
    for (auto& [coord, tile] : m_tiles) {
        tile->activeLayerIndex = m_edgelessActiveLayerIndex;
    }
    
    markModified();
    
    return newIndex;
}

void Document::setEdgelessLayerVisible(int index, bool visible)
{
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return;
    }
    
    if (m_edgelessLayers[index].visible != visible) {
        m_edgelessLayers[index].visible = visible;
        markModified();
        
        // Phase 5.6.8: Sync visibility to all loaded tiles (not in their files)
        for (auto& [coord, tile] : m_tiles) {
            if (index < tile->layerCount()) {
                VectorLayer* layer = tile->layer(index);
                if (layer) {
                    layer->visible = visible;
                }
            }
        }
    }
}

void Document::setEdgelessLayerName(int index, const QString& name)
{
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return;
    }
    
    if (m_edgelessLayers[index].name != name) {
        m_edgelessLayers[index].name = name;
        markModified();
        
        // Phase 5.6.8: Sync name to all loaded tiles
        for (auto& [coord, tile] : m_tiles) {
            if (index < tile->layerCount()) {
                VectorLayer* layer = tile->layer(index);
                if (layer) {
                    layer->name = name;
                }
            }
        }
    }
}

void Document::setEdgelessLayerOpacity(int index, qreal opacity)
{
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return;
    }
    
    opacity = qBound(0.0, opacity, 1.0);
    
    if (!qFuzzyCompare(m_edgelessLayers[index].opacity, opacity)) {
        m_edgelessLayers[index].opacity = opacity;
        markModified();
        
        // Phase 5.6.8: Sync opacity to all loaded tiles
        for (auto& [coord, tile] : m_tiles) {
            if (index < tile->layerCount()) {
                VectorLayer* layer = tile->layer(index);
                if (layer) {
                    layer->opacity = opacity;
                }
            }
        }
    }
}

void Document::setEdgelessLayerLocked(int index, bool locked)
{
    if (index < 0 || index >= static_cast<int>(m_edgelessLayers.size())) {
        return;
    }
    
    if (m_edgelessLayers[index].locked != locked) {
        m_edgelessLayers[index].locked = locked;
        markModified();
        
        // Phase 5.6.8: Sync locked state to all loaded tiles
        for (auto& [coord, tile] : m_tiles) {
            if (index < tile->layerCount()) {
                VectorLayer* layer = tile->layer(index);
                if (layer) {
                    layer->locked = locked;
                }
            }
        }
    }
}

void Document::setEdgelessActiveLayerIndex(int index)
{
    // CR-L7: Defensive - handle empty layers case
    if (m_edgelessLayers.empty()) {
        return;
    }
    
    // Clamp index to valid range
    index = qBound(0, index, static_cast<int>(m_edgelessLayers.size()) - 1);
    
    if (m_edgelessActiveLayerIndex != index) {
        m_edgelessActiveLayerIndex = index;  // not a change to the notebook, see viewToJson()
        
        // Phase 5.6.8: Sync active layer index to all loaded tiles
        // CR-L9: Don't mark tiles dirty - activeLayerIndex is stored in manifest,
        // not per-tile. In-memory sync is for runtime use only.
        for (auto& [coord, tile] : m_tiles) {
            tile->activeLayerIndex = index;
        }
    }
}

// =========================================================================
// OCR Sidecar File I/O (Phase 1A)
// =========================================================================

QByteArray Document::ocrData(const Page* page)
{
    if (page->ocrTextBlocks.isEmpty() && page->suppressedStrokeIds.isEmpty()
        && page->dismissedOcrBlockKeys.isEmpty()) {
        return {};
    }

    QJsonObject root;
    root["version"] = 1;
    if (!page->ocrTextBlocks.isEmpty())
        root["engineId"] = page->ocrTextBlocks.first().engineId;

    QJsonArray blocks;
    for (const auto& block : page->ocrTextBlocks)
        blocks.append(block.toJson());
    root["blocks"] = blocks;

    if (!page->suppressedStrokeIds.isEmpty()) {
        QJsonArray suppressed;
        for (const auto& id : page->suppressedStrokeIds)
            suppressed.append(id);
        root["suppressedStrokeIds"] = suppressed;
    }

    if (!page->dismissedOcrBlockKeys.isEmpty()) {
        QJsonArray dismissed;
        for (const auto& key : page->dismissedOcrBlockKeys)
            dismissed.append(key);
        root["dismissedBlockKeys"] = dismissed;
    }

    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool Document::saveOcr(const QString& stem, const Page* page)
{
    ++m_bundleWrites;  // whatever is being read may be outdated
    if (m_bundlePath.isEmpty() || !page || !BundleSave::finish(m_bundlePath)) {
        return false;
    }
    const QString file = stem + QStringLiteral(".ocr.json");
    const QByteArray data = ocrData(page);
    if (data.isEmpty()) {
        QFile::remove(m_bundlePath + QLatin1Char('/') + file);
        return true;
    }
    return writeBundleFile(file, data);
}

bool Document::savePageOcr(const QString& uuid, const Page* page)
{
    return saveOcr(QStringLiteral("pages/") + uuid, page);
}

void Document::applyOcrSidecar(Page* page, const QJsonObject& root)
{
    if (!page || root.isEmpty())
        return;

    page->ocrTextBlocks.clear();
    page->suppressedStrokeIds.clear();
    page->dismissedOcrBlockKeys.clear();

    for (const auto& val : root["blocks"].toArray())
        page->ocrTextBlocks.append(OcrTextBlock::fromJson(val.toObject()));
    for (const auto& val : root["suppressedStrokeIds"].toArray())
        page->suppressedStrokeIds.insert(val.toString());
    for (const auto& val : root["dismissedBlockKeys"].toArray())
        page->dismissedOcrBlockKeys.insert(val.toString());

    page->ocrDirty = false;
}

bool Document::saveTileOcr(TileCoord coord)
{
    const auto it = m_tiles.find(coord);
    return it != m_tiles.end()
        && saveOcr(QStringLiteral("tiles/") + tileKey(coord), it->second.get());
}

bool Document::isCjkOcrLanguage(const QString& lang)
{
    // Empty or explicit "auto" = unknown. Preserve the caller's enable flag
    // (it has already decided grid mode should apply), so return true here to
    // keep the previous behaviour for system-default languages.
    if (lang.isEmpty() || lang.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
        return true;

    // BCP-47: "zh", "ja", "ko", optionally followed by script/region subtags.
    static const QRegularExpression kBcp47Cjk(
        QStringLiteral("^(zh|ja|ko)(?:[-_].*)?$"),
        QRegularExpression::CaseInsensitiveOption);
    if (kBcp47Cjk.match(lang).hasMatch())
        return true;

    // Localized InkRecognizer display names. Covers the common display-language
    // permutations; the English tokens cover EN Windows, the CJK tokens cover
    // ZH / JA / KO Windows regardless of which recognizer's name we're reading.
    static const QString kCjkMarkers[] = {
        // English tokens (EN Windows UI)
        QStringLiteral("Chinese"),
        QStringLiteral("Japanese"),
        QStringLiteral("Korean"),
        // Chinese tokens
        QStringLiteral("中文"),    // Chinese (ZH name)
        QStringLiteral("中国"),    // China / Chinese
        QStringLiteral("日语"),    // Japanese (ZH name)
        QStringLiteral("韩国"),    // Korea (ZH name, simplified)
        QStringLiteral("韓国"),    // Korea (JP / traditional)
        // Japanese / Korean tokens
        QStringLiteral("日本"),    // Japan / Japanese (JP & ZH)
        QStringLiteral("한국"),    // Korea / Korean (KO)
        QStringLiteral("한글"),    // Hangul script (KO)
        QStringLiteral("조선"),    // Korean (alt.)
    };
    for (const auto& marker : kCjkMarkers) {
        if (lang.contains(marker, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

QString Document::resolveOcrLanguage() const
{
    if (!ocrLanguage.isEmpty())
        return ocrLanguage;
    QSettings settings("SpeedyNote", "App");
    return settings.value("ocrLanguage").toString();
}

bool Document::resolveOcrCjkGridMode() const
{
    bool enabled;
    if (ocrCjkGridModeOverride >= 0) {
        enabled = (ocrCjkGridModeOverride == 1);
    } else {
        QSettings settings("SpeedyNote", "App");
        enabled = settings.value("ocrCjkGridMode", false).toBool();
    }
    // Grid-cell snapping exists only for CJK: for every other language we fall
    // back to line snapping regardless of background (see OcrWorker grouping).
    return enabled && isCjkOcrLanguage(resolveOcrLanguage());
}

void Document::materializeOcrTextObjects(Page* page) const
{
    if (!page || page->ocrTextBlocks.isEmpty())
        return;

    // Collect stroke IDs claimed by locked OCR objects already on the page
    QSet<QString> lockedStrokeIds;
    for (const auto& obj : page->objects) {
        if (obj && obj->type() == QStringLiteral("ocr_text")) {
            auto* ocr = static_cast<OcrTextObject*>(obj.get());
            if (ocr->ocrLocked) {
                for (const auto& sid : ocr->sourceStrokeIds)
                    lockedStrokeIds.insert(sid);
            }
        }
    }

    // Pre-compute snap rendering state once for all blocks on this page
    bool isGrid = (page->backgroundType == Page::BackgroundType::Grid);
    bool isLines = (page->backgroundType == Page::BackgroundType::Lines);
    bool pageSnap = ocrSnapToBackground && (isGrid || isLines);
    bool pageCjk = pageSnap && isGrid && resolveOcrCjkGridMode();
    // Grid spacing only drives the CJK grid-cell overlay; non-CJK uses line
    // spacing regardless of background (matches OcrWorker line snapping).
    int snapSpacing = pageCjk ? page->gridSpacing : page->lineSpacing;

    for (const auto& block : page->ocrTextBlocks) {
        if (block.dirty || block.text.isEmpty())
            continue;

        // A sidecar written before a block was dismissed can still hold it;
        // its strokes are suppressed, so it must not become an overlay again.
        if (isOcrBlockDismissed(block, page->suppressedStrokeIds,
                                page->dismissedOcrBlockKeys))
            continue;

        // Skip blocks whose strokes are claimed by locked objects
        bool suppressed = false;
        if (!lockedStrokeIds.isEmpty()) {
            for (const auto& sid : block.sourceStrokeIds) {
                if (lockedStrokeIds.contains(sid)) {
                    suppressed = true;
                    break;
                }
            }
        }
        if (suppressed) continue;

        QColor color = OcrTextObject::dominantStrokeColor(page, block.sourceStrokeIds);
        auto obj = OcrTextObject::createFromBlock(block, color, m_ocrDarkMode);
        obj->visible = m_ocrTextVisible;
        obj->showConfidence = m_ocrShowConfidence;
        obj->layerAffinity = OcrTextObject::resolveLayerAffinity(page, block.sourceStrokeIds);
        obj->ocrSnapEnabled = pageSnap;
        obj->ocrGridSpacing = snapSpacing;
        obj->ocrCjkGridMode = pageCjk;

        page->addObject(std::move(obj));
    }
}

QVector<OcrTextBlock> Document::loadOcrBlocksFromFile(const QString& ocrJsonPath)
{
    QVector<OcrTextBlock> result;

    QFile file(ocrJsonPath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly))
        return result;

    QJsonParseError parseError;
    QJsonDocument jsonDoc = QJsonDocument::fromJson(file.readAll(), &parseError);
    file.close();
    if (parseError.error != QJsonParseError::NoError)
        return result;

    QJsonObject root = jsonDoc.object();
    for (const auto& val : root["blocks"].toArray())
        result.append(OcrTextBlock::fromJson(val.toObject()));

    return result;
}
