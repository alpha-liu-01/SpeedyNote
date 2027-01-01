#include "QuickInk.h"

#include "../../app/AppState.h"
#include "../../ocr/InkWords.h"

#include <algorithm>

namespace {

struct Word {
    int from = 0;
    QString text;
};

/// The words of a text, and where they are in it
QVector<Word> wordsOf(const QString& text)
{
    QVector<Word> words;
    int from = 0;
    for (const QString& part : InkWords::split(text)) {
        const QString word = part.trimmed();
        from = int(text.indexOf(word, from));
        if (from < 0) {
            break;
        }
        words.append({from, word});
        from += int(word.size());
    }
    return words;
}

} // namespace

QuickInk::QuickInk(AppState* app, QObject* parent)
    : QObject(parent)
    , m_app(app)
{
    app->follow(&DocumentViewport::useBegins, this, [this] {
        if (isOpen()) {
            emit finish();
        }
    });
    connect(app, &AppState::viewChanged, this, [this] {
        if (isOpen() && m_view != m_app->view()) {
            emit finish();
        }
    });
}

void QuickInk::setPulling(bool pulling)
{
    if (m_pulling != pulling) {
        m_pulling = pulling;
        emit endsChanged();
    }
}

void QuickInk::pull(bool last, qreal x, qreal y)
{
    if (DocumentViewport* view = m_app->view(); view && !isOpen()) {
        view->pullTextSelection(last, QPointF(x, y) - m_canvas);
    }
}

void QuickInk::look(const QPointF& canvas)
{
    m_canvas = canvas;
    QVariantList now;
    const DocumentViewport* view = m_app->view();
    if (view && !isOpen()) {
        const QVector<QPointF> places = view->textSelectionEnds();
        for (const QPointF& place : places) {
            now.append(place + canvas);
        }
    }
    if (m_ends != now) {
        m_ends = now;
        emit endsChanged();
    }
    if (m_view) {
        const QRectF place = m_view->boundsOf(m_line).translated(canvas);
        if (m_place != place) {
            m_place = place;
            emit lineMoved();
        }
    }
}

// ===== The card =====

void QuickInk::correct()
{
    DocumentViewport* view = m_app->view();
    const auto line = view && !view->isReadOnly() ? view->selectedInk() : std::nullopt;
    if (!line || isOpen()) {
        return;
    }
    m_view = view;
    m_line = *line;
    m_lifted = 0;
    view->selectInkLine(m_line);
    look(m_canvas);
    emit openChanged();
}

void QuickInk::close()
{
    lift(0);
    DocumentViewport* const view = m_view;
    m_view = nullptr;
    if (view && view->hasTextSelection()) {
        view->handleEscapeKey();
    }
    look(m_canvas);
    emit openChanged();
}

void QuickInk::done(const QString& text)
{
    if (!isOpen()) {
        return;
    }
    DocumentViewport* const view = m_view;
    const DocumentViewport::InkPlace line = m_line;
    close();
    if (view->correctInk(line, text)) {
        emit corrected();
    }
}

void QuickInk::cancel()
{
    if (isOpen()) {
        close();
    }
}

/// The word that was read where this one is, if it is still it, or something it may be
const InkWord* QuickInk::wordFor(const QString& text, int index, int count) const
{
    const QVector<InkWord>& words = m_line.line.line.words;
    // From the beginning, or from the end if words came or went before it
    for (const int i : {index, int(words.size()) - count + index}) {
        if (i >= 0 && i < words.size() && (words[i].text.trimmed() == text || words[i].others.contains(text))) {
            return &words[i];
        }
    }
    return nullptr;
}

QVariantMap QuickInk::choices(const QString& text, int cursor) const
{
    const QVector<Word> words = wordsOf(text);
    for (int i = 0; i < words.size(); ++i) {
        const Word& word = words[i];
        // At the border of two characters, it is the one before
        if (cursor < word.from || cursor > word.from + word.text.size()) {
            continue;
        }
        const InkWord* read = wordFor(word.text, i, int(words.size()));
        if (!read || read->others.isEmpty()) {
            continue;
        }
        QStringList all{read->text.trimmed()};
        for (const QString& other : read->others) {
            if (!other.trimmed().isEmpty() && !all.contains(other.trimmed())) {
                all.append(other.trimmed());
            }
        }
        if (all.size() > 1) {
            return {{QStringLiteral("from"), word.from}, {QStringLiteral("length"), int(word.text.size())},
                    {QStringLiteral("words"), all.mid(0, 5)}};
        }
    }
    return {};
}

QVariantList QuickInk::unsure(const QString& text) const
{
    QVariantList places;
    const QVector<Word> words = wordsOf(text);
    for (int i = 0; i < words.size(); ++i) {
        const InkWord* read = wordFor(words[i].text, i, int(words.size()));
        if (read && !read->typed && read->sure < kUnsure && read->text.trimmed() == words[i].text) {
            places.append(QVariantMap{{QStringLiteral("from"), words[i].from}, {QStringLiteral("length"), int(words[i].text.size())}});
        }
    }
    return places;
}

void QuickInk::lift(qreal by)
{
    if (m_view && by != m_lifted) {
        const qreal more = by - m_lifted;
        m_lifted = by;
        m_view->setPanOffset(m_view->panOffset() + QPointF(0, more / m_view->zoomLevel()));
        emit lineMoved();
    }
}
