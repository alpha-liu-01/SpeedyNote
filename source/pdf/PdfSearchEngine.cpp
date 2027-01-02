#include "PdfSearchEngine.h"
#include "PdfProvider.h"
#include "../core/BundleAssets.h"
#include "../core/ContainerFile.h"
#include "../core/Document.h"
#include "../core/MarkdownNote.h"
#include "../core/Page.h"
#include "../ocr/CjkText.h"
#include "../ocr/InkOnCanvas.h"
#include "../ocr/ThoroughText.h"
#include "../objects/TextBoxObject.h"
#include "../objects/LinkObject.h"
#include "../text/PlainLetters.h"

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

void PdfSearchEngine::forgetPage(int pageIndex)
{
    m_snapshot.reset();
    QMutexLocker lock(&m_cacheMutex);
    if (m_document && m_document->isEdgeless()) {
        m_cache.clear();
    } else {
        m_cache.remove(pageIndex);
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
                // InkText::isApart().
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
            
            const QString plainPage = plainLetters(pageText), plainText = plainLetters(text);
            int searchPos = 0;
            int matchIndex = 0;
            
            while (searchPos < pageText.length()) {
                int foundPos = static_cast<int>(plainPage.indexOf(plainText, searchPos, cs));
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
    
    // --- Handwriting, text boxes, notes ---
    const SearchInputs inputs = inputsFor(item, snap.legacyLayoutZoom);
    const PdfSearchMatch::Source objSource =
        snap.edgeless ? PdfSearchMatch::TextBoxObjTile : PdfSearchMatch::TextBoxObj;
    matches.append(searchInk(pageIndex, inputs.ink, text, caseSensitive, wholeWord,
                             snap.edgeless ? PdfSearchMatch::InkTile : PdfSearchMatch::Ink,
                             item.tileX, item.tileY, int(matches.size())));
    matches.append(searchTextInputs(pageIndex, inputs.texts, text, caseSensitive, wholeWord,
                                    objSource, item.tileX, item.tileY, matches.size()));
    matches.append(searchNotes(snap, index, inputs.notes, text, caseSensitive, wholeWord, matches.size()));
    return matches;
}

// ============================================================================
// Handwriting
// ============================================================================

QVector<PdfSearchMatch> PdfSearchEngine::searchInk(
    int pageIndex,
    const QVector<InkLine>& lines,
    const QString& text,
    bool caseSensitive,
    bool wholeWord,
    PdfSearchMatch::Source source,
    int tileX, int tileY,
    int matchIndexOffset)
{
    QVector<PdfSearchMatch> matches;
    if (lines.isEmpty() || text.isEmpty()) {
        return matches;
    }
    // Formulas as one sees them, not as LaTeX. What is found in one is all of it
    struct Formula {
        int line, from, to;   ///< In all
        int first, last;      ///< In the text of the line
        QString says;
    };
    QString all;
    QVector<int> starts, ends;  // of each line
    QVector<int> places;        // of each character in the text of its line
    QVector<Formula> formulas;
    for (int i = 0; i < lines.size(); ++i) {
        const QString says = lines.at(i).text();
        if (!all.isEmpty() && InkText::isApart(all, says)) {
            all += QLatin1Char(' ');
            places.append(0);
        }
        starts.append(int(all.size()));
        qsizetype done = 0;
        const auto take = [&](qsizetype to) {
            for (; done < to; ++done) {
                all += says.at(done);
                places.append(int(done));
            }
        };
        for (const InkWord& word : lines.at(i).words) {
            const QString bare = word.text.trimmed();
            const qsizetype at = ThoroughText::isFormula(bare) ? says.indexOf(bare, done) : -1;
            if (at < 0) {
                continue;
            }
            take(at);
            const QString seen = ThoroughText::seen(bare);
            formulas.append({i, int(all.size()), int(all.size() + seen.size()), int(at), int(at + bare.size()) - 1, ThoroughText::plain(bare)});
            all += seen;
            places.resize(all.size(), int(at));
            done = at + bare.size();
        }
        take(says.size());
        ends.append(int(all.size()));
    }
    // From which to which character of its line a part of a line goes
    const auto within = [&](int from, int last) {
        std::pair<int, int> in(places.at(from), places.at(last));
        for (const Formula& formula : std::as_const(formulas)) {
            if (from >= formula.from && from < formula.to) {
                in.first = formula.first;
            }
            if (last >= formula.from && last < formula.to) {
                in.second = formula.last;
            }
        }
        return in;
    };

    const auto isLetter = [&](qsizetype at) {
        return at >= 0 && at < all.size() && (all.at(at).isLetterOrNumber() || all.at(at) == QLatin1Char('_'));
    };
    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const QString plainAll = plainLetters(all), plainText = plainLetters(text);
    QSet<int> found;  // the formulas
    int line = 0;
    for (qsizetype at = plainAll.indexOf(plainText, 0, cs); at >= 0; at = plainAll.indexOf(plainText, at + 1, cs)) {
        const qsizetype end = at + text.size();
        if (wholeWord && (isLetter(at - 1) || isLetter(end))) {
            continue;
        }
        while (line + 1 < lines.size() && starts.at(line + 1) <= at) {
            ++line;
        }
        PdfSearchMatch match;
        for (int i = line; i < lines.size() && starts.at(i) < end; ++i) {
            const int begins = int(qMax<qsizetype>(starts.at(i), at)), finishes = int(qMin<qsizetype>(end, ends.at(i))) - 1;
            if (finishes < begins) {
                continue;  // only the space between two lines
            }
            const auto [first, last] = within(begins, finishes);
            const auto from = lines.at(i).reach(first);
            const auto to = lines.at(i).reach(last);
            if (to.second > from.first) {
                match.bands.append(lines.at(i).band(from.first, to.second));
                match.boundingRect |= match.bands.last().boundingRect();
            }
        }
        if (match.bands.isEmpty()) {
            continue;
        }
        match.source = source;
        match.pageIndex = pageIndex;
        match.matchIndex = matchIndexOffset + int(matches.size());
        match.tileX = tileX;
        match.tileY = tileY;
        if (matches.isEmpty()) {
            match.around = textAround(all, int(at), int(text.size()));
        }
        matches.append(match);
        for (const Formula& formula : std::as_const(formulas)) {
            if (at < formula.to && end > formula.from) {
                found.insert(formula.from);
            }
        }
    }

    // Who types x^2 - 5x or \frac12 means the same
    const QString wanted = wholeWord ? QString() : ThoroughText::plain(text);
    for (const Formula& formula : std::as_const(formulas)) {
        const qsizetype at = wanted.isEmpty() || found.contains(formula.from) ? -1 : formula.says.indexOf(wanted);
        if (at < 0) {
            continue;
        }
        const auto from = lines.at(formula.line).reach(formula.first);
        const auto to = lines.at(formula.line).reach(formula.last);
        if (to.second <= from.first) {
            continue;
        }
        PdfSearchMatch match;
        match.bands.append(lines.at(formula.line).band(from.first, to.second));
        match.boundingRect = match.bands.last().boundingRect();
        match.source = source;
        match.pageIndex = pageIndex;
        match.matchIndex = matchIndexOffset + int(matches.size());
        match.tileX = tileX;
        match.tileY = tileY;
        if (matches.isEmpty()) {
            match.around = textAround(all, formula.from, formula.to - formula.from);
        }
        matches.append(match);
    }
    return matches;
}

// ============================================================================
// Text boxes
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
                const int at = int(plainLetters(all).indexOf(plainLetters(text), 0, caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive));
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
    const QString plainText = plainLetters(text);
    const auto find = [&](const QString& in) {
        const QString plain = plainLetters(in);
        const auto isPart = [&in](qsizetype at) {
            return at >= 0 && at < in.size() && (in[at].isLetterOrNumber() || in[at] == QLatin1Char('_'));
        };
        qsizetype at = plain.indexOf(plainText, 0, cs);
        while (at >= 0 && wholeWord && (isPart(at - 1) || isPart(at + text.size()))) {
            at = plain.indexOf(plainText, at + 1, cs);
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
    inputs.ink = page->inkText.linesOn(*page);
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
        return item.inputs;
    }

    // Not in memory when captured: read the saved files directly. Only the
    // objects array matters (text boxes); nothing here
    // touches the Document or creates pixmaps.
    SearchInputs inputs;
    if (QFile beside(item.ocrPath); !item.ocrPath.isEmpty() && beside.open(QIODevice::ReadOnly)) {
        inputs.ink = InkText::fromJson(QJsonDocument::fromJson(beside.readAll()).object()).lines;
    }
    if (item.objectsPath.isEmpty()) {
        return inputs;
    }
    QFile file(item.objectsPath);
    if (!file.open(QIODevice::ReadOnly)) {
        inputs.ink.clear();  // there is no ink
        return inputs;       // e.g. a pristine PDF page that was never saved
    }
    const QByteArray data = file.readAll();
    // Without lines that have lost some of their ink, if it was saved before it was read again
    inputs.ink.removeIf([&](const InkLine& line) {
        return std::any_of(line.strokes.cbegin(), line.strokes.cend(), [&](const QString& id) {
            return !data.contains("\"id\":\"" + id.toUtf8() + '"') && !data.contains("\"id\": \"" + id.toUtf8() + '"');
        });
    });
    bool good = true;
    const QJsonArray objects = ContainerFile::withoutStrokes(data, good)
                                   .value(QStringLiteral("objects")).toArray();
    for (const QJsonValue& value : objects) {
        const QJsonObject o = value.toObject();
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type != QLatin1String("textbox") && type != QLatin1String("link")) {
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
        // Lines may go on in other tiles
        QHash<Document::TileCoord, QVector<InkLine>> ink;
        for (const InkOnCanvas::Line& line : InkOnCanvas::linesOf(*m_document, m_document->allLoadedTileCoords())) {
            InkLine inTile = line.line;
            inTile.translate({-line.tile.first * double(Document::EDGELESS_TILE_SIZE), -line.tile.second * double(Document::EDGELESS_TILE_SIZE)});
            ink[line.tile].append(inTile);
        }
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
                item.inputs = captureInputs(m_document->getTile(c.first, c.second),
                                            snap->legacyLayoutZoom);
                item.inputs.ink = ink.value(c);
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

