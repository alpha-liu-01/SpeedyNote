// ============================================================================
// AutoSave - Implementation
// ============================================================================

#include "AutoSave.h"
#include "../app/Settings.h"

#include "DocumentManager.h"


#include <algorithm>
#include <optional>

namespace {

std::optional<bool> s_on;  // asked with every change

} // namespace

AutoSave::Times AutoSave::times;

AutoSave::AutoSave(DocumentManager* manager)
    : QObject(manager)
    , m_manager(manager)
{
    m_clock.start();
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &AutoSave::run);
}

AutoSave::~AutoSave() = default;

bool AutoSave::isOn()
{
    if (!s_on) {
        s_on = Settings::get(Option::autoSave);
        static const auto follow = Settings::instance().onChange(
            Option::autoSave, &Settings::instance(), [] { s_on = Settings::get(Option::autoSave); });
        Q_UNUSED(follow)
    }
    return *s_on;
}

void AutoSave::setOn(bool on)
{
    s_on = on;
    Settings::set(Option::autoSave, on);
}

// ===== When =====

void AutoSave::changed(Document* doc)
{
    if (doc->isReadOnly()) {
        return;
    }
    std::shared_ptr<Entry>& entry = m_entries[doc];
    if (!entry) {
        entry = std::make_shared<Entry>();
    }
    const qint64 now = m_clock.elapsed();
    if (entry->firstChange < 0) {
        entry->firstChange = now;
    }
    if (entry->problem != Document::SaveProblem::None) {
        return;  // it is tried again anyway
    }
    // Between two strokes rather than in the middle of one: that is why the longest
    // time is looked at here and has no timer.
    plan(*entry, now - entry->firstChange >= times.most ? now : now + times.idle);
}

void AutoSave::plan(Entry& entry, qint64 due)
{
    entry.due = due;
    next();
}

void AutoSave::next()
{
    qint64 first = -1;
    for (const auto& entry : std::as_const(m_entries)) {
        if (entry->due >= 0 && (first < 0 || entry->due < first)) {
            first = entry->due;
        }
    }
    if (first < 0) {
        m_timer.stop();
    } else {
        m_timer.start(static_cast<int>(std::max<qint64>(0, first - m_clock.elapsed())));
    }
}

void AutoSave::run()
{
    const qint64 now = m_clock.elapsed();
    const QList<Document*> all = m_entries.keys();
    for (Document* doc : all) {
        const std::shared_ptr<Entry> entry = m_entries.value(doc);
        if (entry && entry->due >= 0 && entry->due <= now) {
            entry->due = -1;
            start(doc);
        }
    }
    next();
}

void AutoSave::saveNow(Document* doc)
{
    if (const std::shared_ptr<Entry> entry = m_entries.value(doc);
        entry && m_manager->hasUnsavedChanges(doc)) {
        entry->due = -1;
        start(doc);
        next();
    }
}

bool AutoSave::saveSoon(Document* doc)
{
    const std::shared_ptr<Entry> entry = m_entries.value(doc);
    if (!entry || !isOn() || doc->isReadOnly() || entry->problem != Document::SaveProblem::None) {
        return false;
    }
    plan(*entry, m_clock.elapsed());
    return true;
}

// ===== Saving =====

void AutoSave::start(Document* doc)
{
    const std::shared_ptr<Entry> entry = m_entries.value(doc);
    if (!entry || !isOn() || doc->isReadOnly() || !m_manager->hasUnsavedChanges(doc)) {
        return;
    }
    if (!doc->canStartSaving() || m_manager->isAskingAboutUpgrade()) {
        plan(*entry, m_clock.elapsed() + times.busy);
        return;
    }
    if (!m_manager->holdsLock(doc) && entry->firstChange >= 0
        && m_clock.elapsed() - entry->firstChange < times.most) {
        plan(*entry, m_clock.elapsed() + times.busy);  // sync is at it
        return;
    }
    entry->oldFormat = doc->isOldFormat();
    const QFuture<void> done = doc->startSaving(m_manager->placeFor(doc));
    entry->firstChange = -1;
    if (!done.isValid()) {
        failed(doc);
        return;
    }
    entry->due = -1;  // what preparing it changed is part of it
    entry->watcher = std::make_unique<QFutureWatcher<void>>();
    connect(entry->watcher.get(), &QFutureWatcher<void>::finished, this, [this, doc] { finished(doc); });
    entry->watcher->setFuture(done);
}

void AutoSave::finished(Document* doc)
{
    const std::shared_ptr<Entry> entry = m_entries.value(doc);
    if (!entry) {
        return;
    }
    entry->watcher.release()->deleteLater();  // it is just calling this
    if (!doc->finishSaving()) {
        failed(doc);
        return;
    }
    entry->retry = 0;
    setProblem(doc, Document::SaveProblem::None);
    m_manager->noteAutoSaved(doc, entry->oldFormat);
    doc->evictWaiting();
}

void AutoSave::failed(Document* doc)
{
    const std::shared_ptr<Entry> entry = m_entries.value(doc);
    if (doc->madeRoom()) {
        plan(*entry, m_clock.elapsed());
        return;
    }
    entry->retry = entry->retry == 0 ? times.retry : std::min(2 * entry->retry, times.retryMost);
    if (entry->firstChange < 0) {
        entry->firstChange = m_clock.elapsed();
    }
    plan(*entry, m_clock.elapsed() + entry->retry);
    setProblem(doc, doc->saveProblem());
}

void AutoSave::saved(Document* doc)
{
    const std::shared_ptr<Entry> entry = m_entries.value(doc);
    if (!entry) {
        return;
    }
    entry->firstChange = -1;
    entry->due = -1;
    entry->retry = 0;
    next();
    setProblem(doc, Document::SaveProblem::None);
}

void AutoSave::forget(Document* doc)
{
    m_entries.remove(doc);
    next();
}

Document::SaveProblem AutoSave::problem(Document* doc) const
{
    const std::shared_ptr<Entry> entry = m_entries.value(doc);
    return entry ? entry->problem : Document::SaveProblem::None;
}

void AutoSave::setProblem(Document* doc, Document::SaveProblem problem)
{
    Entry& entry = *m_entries.value(doc);
    if (entry.problem != problem) {
        entry.problem = problem;
        emit problemChanged(doc);
    }
}
