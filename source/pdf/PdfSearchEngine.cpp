#include "PdfSearchEngine.h"
#include "PdfProvider.h"
#include "../core/BundleAssets.h"
#include "../core/ContainerFile.h"
#include "../core/Document.h"
#include "../core/MarkdownNote.h"
#include "../core/Page.h"
#include "../ocr/OcrTextBlock.h"
#include "../objects/TextBoxObject.h"
#include "../objects/LinkObject.h"
#include "../objects/OcrTextObject.h"

#include <QDebug>
#include <QSet>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QFile>
#include <QDir>
#include <QHash>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextLayout>
#include <QTextCursor>
#include <QAbstractTextDocumentLayout>
#include <QtConcurrent/QtConcurrent>

namespace {
/// A line for the list of results: from a few words before the match on
QString textAround(const QString& text, int at, int length)
{
    constexpr int kBefore = 24;
    constexpr int kAfter = 90;
    int from = qMax(0, at - kBefore);
    if (from > 0) {
        const qsizetype space = text.indexOf(QLatin1Char(' '), from);
        from = space >= 0 && space < at ? int(space) + 1 : from;
    }
    return (from > 0 ? QStringLiteral("\u2026") : QString()) + text.mid(from, at - from + length + kAfter).simplified();
}
} // namespace

// ============================================================================
// Constructor / Destructor
// ============================================================================

PdfSearchEngine::PdfSearchEngine(QObject *parent)
    : QObject(parent)
{
    // SBS2: pageScanned is emitted from a worker thread, so its arguments must
    // be registered metatypes for the queued cross-thread connection.
    qRegisterMetaType<PdfSearchMatch>("PdfSearchMatch");
    qRegisterMetaType<QVector<PdfSearchMatch>>("QVector<PdfSearchMatch>");

    connect(&m_searchWatcher, &QFutureWatcher<void>::finished,
            this, &PdfSearchEngine::onSearchFinished);
    connect(&m_precacheWatcher, &QFutureWatcher<void>::finished,
            this, &PdfSearchEngine::onPrecacheFinished);
}

PdfSearchEngine::~PdfSearchEngine()
{
    cancel();
    m_scanCancelled.store(true);
    m_searchWatcher.waitForFinished();
    m_precacheWatcher.waitForFinished();
    m_scanWatcher.waitForFinished();
}

void PdfSearchEngine::setDocument(Document *doc)
{
    if (m_document != doc) {
        // Cancel any ongoing operations before changing document
        cancel();
        m_scanCancelled.store(true);
        m_searchWatcher.waitForFinished();
        m_precacheWatcher.waitForFinished();
        m_scanWatcher.waitForFinished();
        
        m_document = doc;
        clearCache();
        
        // Clear result state
        {
            QMutexLocker lock(&m_resultMutex);
            m_hasResult = false;
            m_searchNotFound = false;
            m_foundMatch = PdfSearchMatch();
            m_foundPageMatches.clear();
        }
        
        // Reset cancellation flags
        m_searchCancelled.store(false);
        m_precacheCancelled.store(false);
        m_scanCancelled.store(false);
    }
}

void PdfSearchEngine::setLegacyLayoutZoom(qreal zoom)
{
    const qreal safeZoom = zoom > 0.0 ? zoom : 1.0;
    if (qFuzzyCompare(1.0 + m_legacyLayoutZoom.load(), 1.0 + safeZoom))
        return;

    // Legacy match rectangles were measured against the old zoom, so they no
    // longer describe where the glyphs are.
    m_legacyLayoutZoom.store(safeZoom);
    clearCache();
}

// ============================================================================
// Cache Management
// ============================================================================

void PdfSearchEngine::clearCache()
{
    {
        QMutexLocker lock(&m_cacheMutex);
        m_cache.clear();
    }
    // Workers hold their own references to both, so dropping them here is
    // safe even while a worker still runs.
    m_snapshot.reset();
    {
        QMutexLocker lock(&m_providerMutex);
        m_providers.clear();  // also releases the PDF files (Windows file locks)
    }
}

int PdfSearchEngine::cacheSize() const
{
    QMutexLocker lock(&m_cacheMutex);
    return static_cast<int>(m_cache.size());
}

bool PdfSearchEngine::isPageCached(int pageIndex) const
{
    QMutexLocker lock(&m_cacheMutex);
    return m_cache.contains(pageIndex) && m_cache[pageIndex].searched;
}

void PdfSearchEngine::addToCache(int pageIndex, const QVector<PdfSearchMatch>& matches)
{
    QMutexLocker lock(&m_cacheMutex);
    
    // Note: We don't evict anymore since we want to cache the entire document
    // Memory impact is minimal: ~50-100 bytes per page entry (mostly empty QVectors)
    // For a 2000-page document: ~100-200 KB which is acceptable
    
    PdfSearchCacheEntry entry;
    entry.pageIndex = pageIndex;
    entry.matches = matches;
    entry.searched = true;
    m_cache[pageIndex] = entry;
}

QVector<PdfSearchMatch> PdfSearchEngine::getCachedOrSearch(const SearchSnapshot& snap,
                                                           int index)
{
    {
        QMutexLocker lock(&m_cacheMutex);
        if (m_cache.contains(index) && m_cache[index].searched) {
            return m_cache[index].matches;
        }
    }
    const QVector<PdfSearchMatch> matches =
        searchItem(snap, index, m_searchText, m_caseSensitive, m_wholeWord);
    addToCache(index, matches);
    return matches;
}

// ============================================================================
// Single Page Search
// ============================================================================

QVector<PdfSearchMatch> PdfSearchEngine::searchItem(const SearchSnapshot& snap, int index,
                                                    const QString& text, bool caseSensitive,
                                                    bool wholeWord)
{
    QVector<PdfSearchMatch> matches;
    if (text.isEmpty() || index < 0 || index >= snap.items.size()) {
        return matches;
    }
    const SnapshotItem& item = snap.items[index];
    const int pageIndex = index;  // the match's pageIndex (a virtual tile ID when edgeless)

    // --- PDF text (paged) ---
    // pdfPath/providerPage were resolved on the GUI thread (bundled sources
    // remap into a compact mini-PDF); this worker reads its own provider.
    if (!item.pdfPath.isEmpty() && item.providerPage >= 0) {
        const std::shared_ptr<PdfProvider> pdf = providerFor(item.pdfPath);
        QVector<PdfTextBox> textBoxes = (pdf && pdf->supportsTextExtraction())
            ? pdf->textBoxes(item.providerPage) : QVector<PdfTextBox>();
        if (!textBoxes.isEmpty()) {
            QString pageText;
            QVector<QPair<int, int>> boxMapping;
            
            for (int i = 0; i < textBoxes.size(); ++i) {
                pageText += textBoxes[i].text;
                
                for (int j = 0; j < textBoxes[i].text.length(); ++j) {
                    boxMapping.append({i, j});
                }
                
                // CJK-aware synthetic separator: MuPdfProvider emits one
                // PdfTextBox per CJK glyph, so blindly inserting a space
                // between every adjacent box pair would break multi-char
                // CJK searches (e.g. searching "中文" against a pageText
                // that became "中 文"). Mirrors the same predicate used by
                // searchOcrBlocks() below.
                if (i < textBoxes.size() - 1 && !pageText.endsWith(' ')) {
                    QChar prevTrailing = textBoxes[i].text.isEmpty()
                        ? QChar() : textBoxes[i].text.back();
                    QChar nextLeading  = textBoxes[i + 1].text.isEmpty()
                        ? QChar() : textBoxes[i + 1].text.front();
                    bool needsSpace = !isCjkLikeChar(prevTrailing)
                                   && !isCjkLikeChar(nextLeading);
                    if (needsSpace) {
                        pageText += ' ';
                        boxMapping.append({-1, -1});
                    }
                }
            }
            
            Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
            
            int searchPos = 0;
            int matchIndex = 0;
            
            while (searchPos < pageText.length()) {
                int foundPos = static_cast<int>(pageText.indexOf(text, searchPos, cs));
                if (foundPos < 0) {
                    break;
                }
                
                if (wholeWord) {
                    if (foundPos > 0) {
                        QChar before = pageText[foundPos - 1];
                        if (before.isLetterOrNumber() || before == '_') {
                            searchPos = foundPos + 1;
                            continue;
                        }
                    }
                    int endPos = foundPos + static_cast<int>(text.length());
                    if (endPos < pageText.length()) {
                        QChar after = pageText[endPos];
                        if (after.isLetterOrNumber() || after == '_') {
                            searchPos = foundPos + 1;
                            continue;
                        }
                    }
                }
                
                QRectF matchRect;
                for (int i = foundPos; i < foundPos + text.length(); ++i) {
                    if (i >= boxMapping.size()) break;
                    
                    int boxIdx = boxMapping[i].first;
                    int charIdx = boxMapping[i].second;
                    
                    if (boxIdx < 0) continue;
                    
                    const PdfTextBox& box = textBoxes[boxIdx];
                    
                    if (charIdx >= 0 && charIdx < box.charBoundingBoxes.size()) {
                        if (matchRect.isNull()) {
                            matchRect = box.charBoundingBoxes[charIdx];
                        } else {
                            matchRect = matchRect.united(box.charBoundingBoxes[charIdx]);
                        }
                    } else {
                        if (matchRect.isNull()) {
                            matchRect = box.boundingBox;
                        } else {
                            matchRect = matchRect.united(box.boundingBox);
                        }
                    }
                }
                
                if (!matchRect.isNull()) {
                    PdfSearchMatch match;
                    match.source = PdfSearchMatch::PdfText;
                    match.pageIndex = pageIndex;
                    match.matchIndex = matchIndex++;
                    match.boundingRect = matchRect;
                    if (matches.isEmpty()) {
                        match.around = textAround(pageText, foundPos, int(text.length()));
                    }
                    matches.append(match);
                }
                
                searchPos = foundPos + 1;
            }
        }
    }
    
    // --- OCR text + TextBox / locked OCR object search ---
    const SearchInputs inputs = inputsFor(item, snap.legacyLayoutZoom);
    const PdfSearchMatch::Source ocrSource =
        snap.edgeless ? PdfSearchMatch::OcrTextTile : PdfSearchMatch::OcrText;
    const PdfSearchMatch::Source objSource =
        snap.edgeless ? PdfSearchMatch::TextBoxObjTile : PdfSearchMatch::TextBoxObj;
    if (!inputs.ocrBlocks.isEmpty()) {
        matches.append(searchOcrBlocks(pageIndex, inputs.ocrBlocks, text, caseSensitive,
                                       wholeWord, ocrSource, item.tileX, item.tileY,
                                       matches.size()));
    }
    matches.append(searchTextInputs(pageIndex, inputs.texts, text, caseSensitive, wholeWord,
                                    objSource, item.tileX, item.tileY, matches.size()));
    matches.append(searchNotes(snap, index, inputs.notes, text, caseSensitive, wholeWord, matches.size()));
    return matches;
}

// ============================================================================
// OCR Block Search
// ============================================================================

QVector<PdfSearchMatch> PdfSearchEngine::searchOcrBlocks(
    int pageIndex,
    const QVector<OcrTextBlock>& blocks,
    const QString& text,
    bool caseSensitive,
    bool wholeWord,
    PdfSearchMatch::Source source,
    int tileX, int tileY,
    int matchIndexOffset) const
{
    QVector<PdfSearchMatch> matches;
    if (blocks.isEmpty() || text.isEmpty()) {
        return matches;
    }

    const Qt::CaseSensitivity cs =
        caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    int matchIndex = matchIndexOffset;

    // Build concatenated text with character-to-block mapping.
    // CJK scripts don't use inter-word spaces, so we only insert a space
    // separator when the trailing char of the previous block AND the leading
    // char of the current block are both non-CJK. Range definitions are
    // shared via isCjkLikeChar() in OcrTextBlock.h.

    QString fullText;
    QVector<int> charToBlockIndex;
    QVector<int> charToBlockOffset;   // position of each char within its block's text
    QChar prevTrailingChar;
    bool hasPrev = false;

    for (int b = 0; b < blocks.size(); ++b) {
        const OcrTextBlock& block = blocks[b];
        if (block.dirty || block.text.isEmpty()) continue;

        if (hasPrev) {
            QChar leadChar = block.text.at(0);
            bool needsSpace = !isCjkLikeChar(prevTrailingChar) && !isCjkLikeChar(leadChar);
            if (needsSpace) {
                fullText += ' ';
                charToBlockIndex.append(-1);
                charToBlockOffset.append(-1);
            }
        }

        fullText += block.text;
        for (int c = 0; c < block.text.length(); ++c) {
            charToBlockIndex.append(b);
            charToBlockOffset.append(c);
        }
        prevTrailingChar = block.text.at(block.text.length() - 1);
        hasPrev = true;
    }

    // Lazily-built per-block flattened char-rect cache (block index -> rects of
    // size block.text.length(), or empty when the block lacks per-char geometry).
    QHash<int, QVector<QRectF>> flatCharRectsCache;

    int searchPos = 0;
    while (searchPos < fullText.length()) {
        int foundPos = static_cast<int>(fullText.indexOf(text, searchPos, cs));
        if (foundPos < 0) break;

        if (wholeWord) {
            if (foundPos > 0) {
                QChar before = fullText[foundPos - 1];
                if (before.isLetterOrNumber() || before == '_') {
                    searchPos = foundPos + 1;
                    continue;
                }
            }
            int endPos = foundPos + static_cast<int>(text.length());
            if (endPos < fullText.length()) {
                QChar after = fullText[endPos];
                if (after.isLetterOrNumber() || after == '_') {
                    searchPos = foundPos + 1;
                    continue;
                }
            }
        }

        // Compute a tight highlight rect. Prefer the engine's real per-character
        // boxes (flattened from wordSegments); fall back to proportional sub-rects
        // of the block bounding rect when char geometry is unavailable. This
        // mirrors the PDF text path (box.charBoundingBoxes -> boundingBox).
        QRectF matchRect;
        int matchEnd = foundPos + static_cast<int>(text.length());
        int prevBlockIdx = -1;
        int blockCharStart = -1;
        int blockCharEnd = -1;

        auto flushBlock = [&]() {
            if (prevBlockIdx < 0 || prevBlockIdx >= blocks.size()) return;
            const OcrTextBlock& b = blocks[prevBlockIdx];

            auto it = flatCharRectsCache.find(prevBlockIdx);
            if (it == flatCharRectsCache.end())
                it = flatCharRectsCache.insert(prevBlockIdx, flattenOcrBlockCharRects(b));
            const QVector<QRectF>& flat = it.value();

            QRectF subRect;
            if (!flat.isEmpty()) {
                for (int c = blockCharStart; c <= blockCharEnd && c < flat.size(); ++c) {
                    const QRectF& cr = flat[c];
                    if (cr.isNull()) continue;  // whitespace edge with no span
                    subRect = subRect.isNull() ? cr : subRect.united(cr);
                }
            }
            if (subRect.isNull()) {
                // Fallback: proportional split of the block bounding rect.
                int blockLen = b.text.length();
                subRect = b.boundingRect;
                if (blockLen > 1) {
                    qreal charW = subRect.width() / blockLen;
                    subRect.setLeft(subRect.left() + charW * blockCharStart);
                    subRect.setWidth(charW * (blockCharEnd - blockCharStart + 1));
                }
            }
            if (matchRect.isNull())
                matchRect = subRect;
            else
                matchRect = matchRect.united(subRect);
        };

        for (int i = foundPos; i < matchEnd; ++i) {
            if (i >= charToBlockIndex.size()) break;
            int bIdx = charToBlockIndex[i];
            int bOff = charToBlockOffset[i];
            if (bIdx < 0) continue;

            if (bIdx != prevBlockIdx) {
                flushBlock();
                prevBlockIdx = bIdx;
                blockCharStart = bOff;
                blockCharEnd = bOff;
            } else {
                if (bOff > blockCharEnd) blockCharEnd = bOff;
                if (bOff < blockCharStart) blockCharStart = bOff;
            }
        }
        flushBlock();

        if (!matchRect.isNull()) {
            PdfSearchMatch match;
            match.source = source;
            match.pageIndex = pageIndex;
            match.matchIndex = matchIndex++;
            match.boundingRect = matchRect;
            match.tileX = tileX;
            match.tileY = tileY;
            if (matches.isEmpty()) {
                match.around = textAround(fullText, foundPos, int(text.length()));
            }
            matches.append(match);
        }

        searchPos = foundPos + 1;
    }

    return matches;
}

// ============================================================================
// TextBox / Locked OCR Object Search
// ============================================================================

QVector<PdfSearchMatch> PdfSearchEngine::searchTextInputs(
    int pageIndex,
    const QVector<TextInput>& texts,
    const QString& text,
    bool caseSensitive,
    bool wholeWord,
    PdfSearchMatch::Source source,
    int tileX, int tileY,
    int matchIndexOffset) const
{
    QVector<PdfSearchMatch> matches;
    if (texts.isEmpty() || text.isEmpty()) return matches;

    int matchIndex = matchIndexOffset;
    for (const TextInput& t : texts) {
        // A local layout built from copied scalar inputs (never the GUI's
        // cached layout). Legacy layout was measured at the snapshot's zoom.
        const std::unique_ptr<TextBoxLayoutResult> layout =
            TextBoxObject::buildLayout(t.input);
        if (!layout)
            continue;
        const QPointF& objPos = t.position;

        const QVector<QRectF> localRects =
            layout->findTextRects(text, caseSensitive, wholeWord);
        for (const QRectF& localRect : localRects) {
            PdfSearchMatch match;
            match.source = source;
            match.pageIndex = pageIndex;
            match.matchIndex = matchIndex++;
            match.boundingRect = localRect.translated(objPos);
            match.tileX = tileX;
            match.tileY = tileY;
            if (matches.isEmpty()) {
                const QString all = StyledText::words(*layout->document);
                const int at = int(all.indexOf(text, 0, caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive));
                match.around = textAround(all, qMax(0, at), int(text.length()));
            }
            matches.append(match);
        }
    }

    return matches;
}

// ============================================================================
// Annotations and their notes
// ============================================================================

QVector<PdfSearchMatch> PdfSearchEngine::searchNotes(const SearchSnapshot& snap, int index,
                                                     const QVector<NoteInput>& notes, const QString& text,
                                                     bool caseSensitive, bool wholeWord, int matchIndexOffset)
{
    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const auto find = [&](const QString& in) {
        const auto isPart = [&in](qsizetype at) {
            return at >= 0 && at < in.size() && (in[at].isLetterOrNumber() || in[at] == QLatin1Char('_'));
        };
        qsizetype at = in.indexOf(text, 0, cs);
        while (at >= 0 && wholeWord && (isPart(at - 1) || isPart(at + text.size()))) {
            at = in.indexOf(text, at + 1, cs);
        }
        return int(at);
    };
    QVector<PdfSearchMatch> matches;
    for (const NoteInput& note : notes) {
        const auto look = [&](const QString& in) {
            const int at = find(in);
            if (at < 0) {
                return;
            }
            PdfSearchMatch match;
            match.source = snap.edgeless ? PdfSearchMatch::NoteTile : PdfSearchMatch::Note;
            match.pageIndex = index;
            match.matchIndex = matchIndexOffset + int(matches.size());
            match.boundingRect = note.place;
            match.tileX = snap.items[index].tileX;
            match.tileY = snap.items[index].tileY;
            if (matches.isEmpty()) {
                match.around = textAround(in, at, int(text.size()));
            }
            matches.append(match);
        };
        look(note.name);
        for (const QString& file : note.files) {
            const MarkdownNote content = MarkdownNote::loadFromFile(snap.bundle + QLatin1Char('/') + file);
            // A note is often called like its annotation
            look(content.title == note.name ? content.content : content.title + QLatin1Char('\n') + content.content);
        }
    }
    return matches;
}

// ============================================================================
// Background Search Thread
// ============================================================================

void PdfSearchEngine::doSearch(std::shared_ptr<const SearchSnapshot> snap, int startPage,
                               int startMatchIndex, int direction)
{
    // Notebook pages (paged) or tiles in reading order (edgeless).
    const int totalPages = snap ? static_cast<int>(snap->items.size()) : 0;
    if (totalPages == 0) {
        QMutexLocker lock(&m_resultMutex);
        m_searchNotFound = true;
        m_hasResult = true;
        return;
    }
    
    if (startPage < 0 || startPage >= totalPages) {
        startPage = (direction > 0) ? 0 : totalPages - 1;
    }
    
    int pagesSearched = 0;
    int currentPage = startPage;
    bool wrapped = false;
    
    while (pagesSearched < totalPages) {
        if (m_searchCancelled.load()) {
            return;
        }
        
        // Emit progress on main thread would require queued connection
        // For simplicity, we skip progress updates in background mode
        
        QVector<PdfSearchMatch> pageMatches = getCachedOrSearch(*snap, currentPage);
        
        if (!pageMatches.isEmpty()) {
            int foundIdx = -1;
            
            if (currentPage == startPage && pagesSearched == 0) {
                if (direction > 0) {
                    // Forward: find match after startMatchIndex
                    for (int i = 0; i < pageMatches.size(); ++i) {
                        if (pageMatches[i].matchIndex > startMatchIndex) {
                            foundIdx = i;
                            break;
                        }
                    }
                } else {
                    // Backward: find match before startMatchIndex
                    for (int i = static_cast<int>(pageMatches.size()) - 1; i >= 0; --i) {
                        if (startMatchIndex < 0 || pageMatches[i].matchIndex < startMatchIndex) {
                            foundIdx = i;
                            break;
                        }
                    }
                }
            } else {
                foundIdx = (direction > 0) ? 0 : static_cast<int>(pageMatches.size()) - 1;
            }
            
            if (foundIdx >= 0) {
                QMutexLocker lock(&m_resultMutex);
                m_foundMatch = pageMatches[foundIdx];
                m_foundPageMatches = pageMatches;
                m_searchWrapped = wrapped;
                m_hasResult = true;
                return;
            }
        }
        
        // Move to next/prev page
        currentPage += direction;
        pagesSearched++;
        
        if (direction > 0 && currentPage >= totalPages) {
            currentPage = 0;
            wrapped = true;
        } else if (direction < 0 && currentPage < 0) {
            currentPage = totalPages - 1;
            wrapped = true;
        }
        
        // Check if we've wrapped all the way around
        if (currentPage == startPage && pagesSearched > 0) {
            QVector<PdfSearchMatch> startPageMatches = getCachedOrSearch(*snap, startPage);
            if (!startPageMatches.isEmpty()) {
                int foundIdx = (direction > 0) ? 0 : static_cast<int>(startPageMatches.size()) - 1;
                QMutexLocker lock(&m_resultMutex);
                m_foundMatch = startPageMatches[foundIdx];
                m_foundPageMatches = startPageMatches;
                m_searchWrapped = true;
                m_hasResult = true;
                return;
            }
            break;
        }
    }
    
    QMutexLocker lock(&m_resultMutex);
    m_searchNotFound = true;
    m_searchWrapped = wrapped;
    m_hasResult = true;
}

void PdfSearchEngine::onSearchFinished()
{
    QMutexLocker lock(&m_resultMutex);
    
    if (!m_hasResult) {
        return;  // Search was cancelled
    }
    
    if (m_searchNotFound) {
        m_hasResult = false;
        m_searchNotFound = false;
        emit notFound(m_searchWrapped);
    } else {
        PdfSearchMatch match = m_foundMatch;
        QVector<PdfSearchMatch> pageMatches = m_foundPageMatches;
        m_hasResult = false;
        
        emit matchFound(match, pageMatches);
        
        // Start pre-caching nearby pages in background
        startPrecaching(match.pageIndex, 1);  // Pre-cache forward
    }
}

// ============================================================================
// Pre-caching
// ============================================================================

void PdfSearchEngine::startPrecaching(int centerPage, int direction)
{
    Q_UNUSED(centerPage)
    Q_UNUSED(direction)
    if (m_precaching.load()) {
        return;  // Already pre-caching
    }
    
    if (!m_document || m_document->isEdgeless()) {
        return;  // No precache for edgeless (tiles are searched on-demand)
    }

    const std::shared_ptr<const SearchSnapshot> snap = snapshot();
    const int totalPages = static_cast<int>(snap->items.size());
    if (totalPages == 0 || cacheSize() >= totalPages) {
        return;  // Already fully cached or empty document
    }

    m_precaching.store(true);
    
    QFuture<void> future = QtConcurrent::run([this, snap]() {
        doPrecache(snap);
    });
    m_precacheWatcher.setFuture(future);
}

void PdfSearchEngine::doPrecache(std::shared_ptr<const SearchSnapshot> snap)
{
    // Cache the ENTIRE document for instant subsequent navigation.
    // This runs in background, so it won't block UI.
    for (int page = 0; page < snap->items.size(); ++page) {
        if (m_precacheCancelled.load()) {
            return;
        }
        getCachedOrSearch(*snap, page);
    }
}

void PdfSearchEngine::onPrecacheFinished()
{
    m_precaching.store(false);
    
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "[PdfSearchEngine] Pre-cache complete, cache size:" << cacheSize();
#endif
}


// ============================================================================
// Find Next / Find Previous
// ============================================================================

void PdfSearchEngine::findNext(const QString& text, bool caseSensitive, bool wholeWord,
                                int startPage, int startMatchIndex)
{
    // Cancel any ongoing search (but NOT pre-cache - let it continue)
    m_searchCancelled.store(true);
    m_searchWatcher.waitForFinished();
    m_searchCancelled.store(false);
    
    // Check if search parameters changed - clear cache and cancel pre-cache
    if (text != m_searchText || caseSensitive != m_caseSensitive || wholeWord != m_wholeWord) {
        // Cancel pre-cache since parameters changed
        m_precacheCancelled.store(true);
        m_precacheWatcher.waitForFinished();
        m_precacheCancelled.store(false);

        // SBS2: also stop any in-flight whole-document scan so it cannot read
        // m_searchText / the cache while we mutate them below.
        m_scanCancelled.store(true);
        m_scanWatcher.waitForFinished();
        m_scanCancelled.store(false);
        
        clearCache();
        m_searchText = text;
        m_caseSensitive = caseSensitive;
        m_wholeWord = wholeWord;
    }
    
    if (!m_document || text.isEmpty()) {
        emit notFound(false);
        return;
    }

    // Captured here, on the GUI thread; the worker never touches the Document.
    const std::shared_ptr<const SearchSnapshot> snap = snapshot();

    // Reset result state
    {
        QMutexLocker lock(&m_resultMutex);
        m_hasResult = false;
        m_searchNotFound = false;
    }
    
    QFuture<void> future = QtConcurrent::run([this, snap, startPage, startMatchIndex]() {
        doSearch(snap, startPage, startMatchIndex, 1);
    });
    m_searchWatcher.setFuture(future);
}

void PdfSearchEngine::findPrev(const QString& text, bool caseSensitive, bool wholeWord,
                                int startPage, int startMatchIndex)
{
    // Cancel any ongoing search (but NOT pre-cache - let it continue)
    m_searchCancelled.store(true);
    m_searchWatcher.waitForFinished();
    m_searchCancelled.store(false);
    
    // Check if search parameters changed - clear cache and cancel pre-cache
    if (text != m_searchText || caseSensitive != m_caseSensitive || wholeWord != m_wholeWord) {
        // Cancel pre-cache since parameters changed
        m_precacheCancelled.store(true);
        m_precacheWatcher.waitForFinished();
        m_precacheCancelled.store(false);

        // SBS2: also stop any in-flight whole-document scan so it cannot read
        // m_searchText / the cache while we mutate them below.
        m_scanCancelled.store(true);
        m_scanWatcher.waitForFinished();
        m_scanCancelled.store(false);
        
        clearCache();
        m_searchText = text;
        m_caseSensitive = caseSensitive;
        m_wholeWord = wholeWord;
    }
    
    if (!m_document || text.isEmpty()) {
        emit notFound(false);
        return;
    }

    // Captured here, on the GUI thread; the worker never touches the Document.
    const std::shared_ptr<const SearchSnapshot> snap = snapshot();

    // Reset result state
    {
        QMutexLocker lock(&m_resultMutex);
        m_hasResult = false;
        m_searchNotFound = false;
    }
    
    QFuture<void> future = QtConcurrent::run([this, snap, startPage, startMatchIndex]() {
        doSearch(snap, startPage, startMatchIndex, -1);
    });
    m_searchWatcher.setFuture(future);
}

// ============================================================================
// Whole-document streaming scan (SBS2)
// ============================================================================

void PdfSearchEngine::scanAllPages(const QString& text, bool caseSensitive, bool wholeWord, int from)
{
    // Cancel any in-flight scan first.
    ++m_scan;
    m_scanCancelled.store(true);
    m_scanWatcher.waitForFinished();
    m_scanCancelled.store(false);

    // If the query changed, stop every worker before mutating the shared
    // parameters / cache (workers read m_searchText and m_cache lock-free-ish).
    if (text != m_searchText || caseSensitive != m_caseSensitive || wholeWord != m_wholeWord) {
        m_searchCancelled.store(true);
        m_searchWatcher.waitForFinished();
        m_searchCancelled.store(false);

        m_precacheCancelled.store(true);
        m_precacheWatcher.waitForFinished();
        m_precacheCancelled.store(false);

        clearCache();
        m_searchText = text;
        m_caseSensitive = caseSensitive;
        m_wholeWord = wholeWord;
    }

    if (!m_document || text.isEmpty()) {
        emit scanComplete(0);
        return;
    }

    // Pages, or (edgeless) tiles: for tiles this feeds the match count only.
    // The scroll-bar ticks stay absent either way (Q13.30): SplitViewManager
    // drops search markers for edgeless, and edgeless panes hide the bars.
    const std::shared_ptr<const SearchSnapshot> snap = snapshot();
    QFuture<void> future = QtConcurrent::run([this, snap, from, scan = m_scan]() {
        doScanAll(snap, from, scan);
    });
    m_scanWatcher.setFuture(future);
}

void PdfSearchEngine::doScanAll(std::shared_ptr<const SearchSnapshot> snap, int from, int scan)
{
    int total = 0;
    const int pages = int(snap->items.size());
    for (int i = 0; i < pages; ++i) {
        const int page = (qBound(0, from, pages - 1) + i) % pages;
        if (m_scanCancelled.load()) {
            return;  // superseded/cancelled: do not emit scanComplete
        }
        const QVector<PdfSearchMatch> matches = getCachedOrSearch(*snap, page);
        total += matches.size();
        if (!matches.isEmpty()) {
            // For an edgeless document the index is the virtual tile ID.
            tellScan(scan, [this, page, matches] { emit pageScanned(page, matches); });
        }
    }
    if (!m_scanCancelled.load()) {
        tellScan(scan, [this, total] { emit scanComplete(total); });
    }
}

/// In the main thread, unless another scan has begun by then or this one was cancelled:
/// its matches are not for that.
void PdfSearchEngine::tellScan(int scan, std::function<void()> tell)
{
    QMetaObject::invokeMethod(this, [this, scan, tell = std::move(tell)] {
        if (scan == m_scan) {
            tell();
        }
    }, Qt::QueuedConnection);
}


// ============================================================================
// Worker inputs (snapshot, standalone file reads, own providers)
// ============================================================================

PdfSearchEngine::SearchInputs PdfSearchEngine::captureInputs(const Page* page, qreal legacyZoom)
{
    SearchInputs inputs;
    if (!page) {
        return inputs;
    }
    if (!page->ocrTextBlocks.isEmpty()) {
        inputs.ocrBlocks = page->ocrBlocksForSearch();
    }
    for (const auto& objPtr : page->objects) {
        appendInput(objPtr.get(), legacyZoom, inputs);
    }
    return inputs;
}

void PdfSearchEngine::appendInput(const InsertedObject* obj, qreal legacyZoom, SearchInputs& out)
{
    if (!obj) {
        return;
    }
    const TextBoxObject* textBox = nullptr;
    if (obj->type() == QLatin1String("textbox")) {
        textBox = static_cast<const TextBoxObject*>(obj);
    } else if (obj->type() == QLatin1String("ocr_text")) {
        auto* ocrObj = static_cast<const OcrTextObject*>(obj);
        if (ocrObj->ocrLocked)
            textBox = ocrObj;
    }
    if (const auto* link = dynamic_cast<const LinkObject*>(obj)) {
        NoteInput note;
        note.place = QRectF(link->position, link->size);
        note.name = link->description;
        for (const LinkSlot& slot : link->linkSlots) {
            if (const QString file = BundleAssets::note(slot.markdownNoteId);
                slot.type == LinkSlot::Type::Markdown && !file.isEmpty()) {
                note.files.append(file);
            }
        }
        if (!note.name.isEmpty() || !note.files.isEmpty()) {
            out.notes.append(note);
        }
    }
    if (textBox && !textBox->text.isEmpty()) {
        out.texts.append({textBox->position, textBox->layoutInput(legacyZoom)});
    }
}

PdfSearchEngine::SearchInputs PdfSearchEngine::inputsFor(const SnapshotItem& item,
                                                         qreal legacyZoom)
{
    if (item.inMemory) {
        SearchInputs inputs = item.inputs;
        if (inputs.ocrBlocks.isEmpty() && item.ocrFromDiskIfEmpty) {
            inputs.ocrBlocks = Document::loadOcrBlocksFromFile(item.ocrPath);
        }
        return inputs;
    }

    // Not in memory when captured: read the saved files directly. Only the
    // objects array matters (text boxes, locked OCR objects); nothing here
    // touches the Document or creates pixmaps.
    SearchInputs inputs;
    if (!item.ocrPath.isEmpty()) {
        inputs.ocrBlocks = Document::loadOcrBlocksFromFile(item.ocrPath);
    }
    if (item.objectsPath.isEmpty()) {
        return inputs;
    }
    QFile file(item.objectsPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return inputs;  // e.g. a pristine PDF page that was never saved
    }
    bool good = true;
    const QJsonArray objects = ContainerFile::withoutStrokes(file.readAll(), good)
                                   .value(QStringLiteral("objects")).toArray();
    for (const QJsonValue& value : objects) {
        const QJsonObject o = value.toObject();
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type != QLatin1String("textbox") && type != QLatin1String("ocr_text") && type != QLatin1String("link")) {
            continue;  // images are never searched (and may hold pixmaps)
        }
        if (const std::unique_ptr<InsertedObject> object = InsertedObject::fromJson(o)) {
            appendInput(object.get(), legacyZoom, inputs);
        }
    }
    return inputs;
}

std::shared_ptr<PdfProvider> PdfSearchEngine::providerFor(const QString& path)
{
    QMutexLocker lock(&m_providerMutex);
    auto it = m_providers.find(path);
    if (it != m_providers.end()) {
        return it.value();
    }
    std::shared_ptr<PdfProvider> provider(PdfProvider::create(path).release());
    if (provider && !provider->isValid()) {
        provider.reset();
    }
    m_providers.insert(path, provider);  // a failed open is remembered too
    return provider;
}

std::shared_ptr<const PdfSearchEngine::SearchSnapshot> PdfSearchEngine::snapshot()
{
    if (m_snapshot) {
        return m_snapshot;
    }
    auto snap = std::make_shared<SearchSnapshot>();
    snap->legacyLayoutZoom = m_legacyLayoutZoom.load();
    if (!m_document) {
        m_snapshot = snap;
        return m_snapshot;
    }
    const QString bundle = m_document->bundlePath();
    snap->bundle = bundle;

    if (m_document->isEdgeless()) {
        snap->edgeless = true;
        const QVector<Document::TileCoord> known = m_document->allKnownTileCoords();
        const QSet<Document::TileCoord> coords(known.cbegin(), known.cend());
        QVector<Document::TileCoord> order(coords.cbegin(), coords.cend());
        // Top-to-bottom, left-to-right
        std::sort(order.begin(), order.end(),
                  [](const Document::TileCoord& a, const Document::TileCoord& b) {
                      return a.second != b.second ? a.second < b.second : a.first < b.first;
                  });
        snap->items.reserve(order.size());
        for (const auto& c : order) {
            SnapshotItem item;
            item.tileX = c.first;
            item.tileY = c.second;
            if (!bundle.isEmpty()) {
                const QString base = bundle + QStringLiteral("/tiles/%1,%2").arg(c.first).arg(c.second);
                item.objectsPath = base + QStringLiteral(".json");
                item.ocrPath = base + QStringLiteral(".ocr.json");
            }
            if (m_document->isTileLoaded(c)) {
                item.inMemory = true;
                item.ocrFromDiskIfEmpty = true;
                item.inputs = captureInputs(m_document->getTile(c.first, c.second),
                                            snap->legacyLayoutZoom);
            }
            snap->items.append(std::move(item));
        }
    } else {
        const int pages = m_document->pageCount();
        snap->items.reserve(pages);
        QHash<QString, QString> pathOfSource;
        for (int i = 0; i < pages; ++i) {
            SnapshotItem item;
            QString srcId;
            int pdfPageIdx = -1;
            // Never load pages here: a large notebook would load every page
            // (and its images) on the GUI thread.
            if (m_document->pdfBindingWithoutLoading(i, srcId, pdfPageIdx)) {
                auto it = pathOfSource.find(srcId);
                if (it == pathOfSource.end()) {
                    // First the path: that may drop a provider whose PDF changed on disk
                    it = pathOfSource.insert(srcId, m_document->pdfPathForSource(srcId));
                }
                item.pdfPath = it.value();
                item.providerPage = m_document->sourcePageIndexInFile(srcId, pdfPageIdx);
            }
            const QString uuid = m_document->pageUuidAt(i);
            if (!bundle.isEmpty() && !uuid.isEmpty()) {
                item.objectsPath = bundle + QStringLiteral("/pages/") + uuid + QStringLiteral(".json");
                item.ocrPath = bundle + QStringLiteral("/pages/") + uuid + QStringLiteral(".ocr.json");
            }
            if (m_document->isPageLoaded(i)) {
                item.inMemory = true;  // may hold unsaved edits
                item.inputs = captureInputs(m_document->page(i), snap->legacyLayoutZoom);
            }
            snap->items.append(std::move(item));
        }
    }
    m_snapshot = snap;
    return m_snapshot;
}

void PdfSearchEngine::cancelScan()
{
    ++m_scan;
    m_scanCancelled.store(true);
}

// ============================================================================
// Cancel
// ============================================================================

void PdfSearchEngine::cancel()
{
    m_searchCancelled.store(true);
    m_precacheCancelled.store(true);
}

void PdfSearchEngine::cancelAndWait()
{
    ++m_scan;
    m_searchCancelled.store(true);
    m_precacheCancelled.store(true);
    m_scanCancelled.store(true);
    m_searchWatcher.waitForFinished();
    m_precacheWatcher.waitForFinished();
    m_scanWatcher.waitForFinished();
    m_searchCancelled.store(false);
    m_precacheCancelled.store(false);
    m_scanCancelled.store(false);
}

