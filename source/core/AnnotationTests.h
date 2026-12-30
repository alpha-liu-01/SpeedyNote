#pragma once

// ============================================================================
// AnnotationTests - notes, links and places, as a list instead of three slots (beta1 Phase 5)
// ============================================================================
// Run with: speedynote --test-annotations (debug-output builds)
//
// The cards themselves are tested by clicking, in NotebookPageTests.
// ============================================================================

#include "Annotations.h"
#include "Document.h"
#include "DocumentSession.h"
#include "DocumentViewport.h"
#include "MarkdownNote.h"
#include "NotebookIndex.h"
#include "Page.h"
#include "../objects/LinkObject.h"
#include "../viewport/CanvasWidget.h"

#include <QDebug>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <functional>
#include <memory>

class AnnotationTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"what 1.6.3 wrote, in every mix of its three slots", everyMix},
            {"looking at it changes no file", looking},
            {"more than three", more},
            {"away with one, and undo", less},
            {"a link between two has two ends", pairs},
            {"what others wrote above a note is kept", frontMatter},
            {"notes before the notebook has a folder", withoutFolder},
            {"pinned", pinned},
            {"5000 notes", many},
        };
        QStandardPaths::setTestModeEnabled(true);
        bool all = true;
        for (const Test& test : tests) {
            s_failures = 0;
            test.fn();
            qInfo().noquote() << (s_failures ? "  FAIL" : "  ok  ") << test.name;
            all &= s_failures == 0;
        }
        QStandardPaths::setTestModeEnabled(false);
        qInfo() << (all ? "=== Annotations: PASSED ===" : "=== Annotations: FAILED ===");
        return all;
    }

private:
    static inline int s_failures = 0;
    static void check(bool ok, const QString& what)
    {
        if (!ok) {
            ++s_failures;
            qWarning().noquote() << "    FAIL:" << what;
        }
    }
    static void check(bool ok, const char* what) { check(ok, QString::fromUtf8(what)); }

    // ----- As 1.6.3 has them -----

    static constexpr const char* kKinds[] = {"empty", "url", "markdown", "position", "toObject"};

    static QJsonObject slot(int kind, const QString& note, const QString& page)
    {
        switch (kind) {
        case 1: return {{"type", "url"}, {"url", "example.org/a b"}};
        case 2: return {{"type", "markdown"}, {"noteId", note}};
        case 3: return {{"type", "position"}, {"x", 12.5}, {"y", 40.0}, {"pageUuid", page}};
        case 4: return {{"type", "position"}, {"x", 1.0}, {"y", 2.0}, {"pageUuid", page}, {"targetObjectId", "elsewhere"}, {"targetSlotIndex", 2}};
        default: return {{"type", "empty"}};
        }
    }

    /// Mix n of the 125, with a highlight or without
    static QJsonObject link(int mix, bool marked, const QString& page)
    {
        const QString id = QStringLiteral("link-%1-%2").arg(mix).arg(marked);
        QJsonArray three;
        for (int i = 0, rest = mix; i < 3; ++i, rest /= 5) {
            three.append(slot(rest % 5, id + QStringLiteral("-n%1").arg(i), page));
        }
        LinkObject base;
        base.id = id;
        base.position = {10.0 + mix, 20.0 + mix};
        QJsonObject object = base.toJson();
        object["description"] = QStringLiteral("some words %1").arg(mix);
        object["slots"] = three;
        if (marked) {
            object["region"] = QJsonObject{{"style", 1}, {"color", "#66ffff00"}, {"rects", QJsonArray{QJsonObject{{"x", 0.0}, {"y", 0.0}, {"w", 90.0}, {"h", 12.0}}}}};
        }
        return object;
    }

    static std::unique_ptr<LinkObject> made(const QJsonObject& object)
    {
        auto made = std::make_unique<LinkObject>();
        made->loadFromJson(object);
        return made;
    }

    static void everyMix()
    {
        for (int mix = 0; mix < 125; ++mix) {
            for (const bool marked : {false, true}) {
                const QJsonObject before = made(link(mix, marked, QStringLiteral("p")))->toJson();
                const QJsonObject old = link(mix, marked, QStringLiteral("p"));
                check(before["slots"] == old["slots"], QStringLiteral("mix %1: the slots are as they were").arg(mix));
                check(marked == before.contains("region") && !before.contains("pinned") && !before.contains("pinnedAt"), "nothing new in it");
                const auto object = made(old);
                int filled = 0;
                for (const QJsonValue one : old["slots"].toArray()) {
                    filled += one.toObject()["type"].toString() != QLatin1String("empty");
                }
                check(object->filledSlotCount() == filled, "all are seen");
                // One more, and gone again
                LinkSlot thing;
                thing.type = LinkSlot::Type::Url;
                thing.url = QStringLiteral("x");
                const int at = object->attach(thing);
                bool last = true;
                for (int i = at + 1; i < object->linkSlots.size(); ++i) {
                    last &= object->linkSlots.at(i).isEmpty();
                }
                check(object->filledSlotCount() == filled + 1 && last && (at == 0 || !object->linkSlots.at(at - 1).isEmpty()), "it comes after the last one");
                object->detach(at);
                check(object->toJson() == before, "and leaves nothing");
            }
        }
    }

    /// A notebook with every mix, on two pages, and the files of its notes
    static QString notebook(const QTemporaryDir& dir)
    {
        const QString path = dir.filePath(QStringLiteral("all.snb"));
        const auto doc = Document::createNew(QStringLiteral("all"));
        doc->addPage();
        const QString there = doc->pageUuidAt(0);
        for (int mix = 0; mix < 125; ++mix) {
            for (const bool marked : {false, true}) {
                auto object = made(link(mix, marked, there));
                for (const LinkSlot& one : object->linkSlots) {
                    if (one.type == LinkSlot::Type::Markdown) {
                        MarkdownNote note;
                        note.id = one.markdownNoteId;
                        note.title = QStringLiteral("Title \"%1\"").arg(mix);
                        note.content = QStringLiteral("text of **%1**\n\n- a\n- b").arg(mix);
                        check(doc->saveNote(note), "a note");
                    }
                }
                doc->page(marked)->addObject(std::move(object));
            }
        }
        doc->markPageDirty(0);
        doc->markPageDirty(1);
        check(doc->saveBundle(path), "saved");
        return path;
    }

    static QMap<QString, QByteArray> files(const QString& path)
    {
        QMap<QString, QByteArray> all;
        QDirIterator it(path, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile file(it.next());
            if (file.open(QIODevice::ReadOnly)) {
                all.insert(QDir(path).relativeFilePath(file.fileName()), file.readAll());
            }
        }
        return all;
    }

    static void looking()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const auto before = files(path);
        const auto doc = Document::loadBundle(path);
        check(doc != nullptr, "opened");
        int notes = 0, things = 0;
        for (int page = 0; page < 2; ++page) {
            for (const auto& object : doc->page(page)->objects) {
                const Annotations::Where where{doc->pageUuidAt(page), {0, 0}, object->id};
                const LinkObject* one = Annotations::find(*doc, where);
                check(one != nullptr, "there");
                for (const LinkSlot& slot : one->linkSlots) {
                    things += !slot.isEmpty();
                    if (slot.type == LinkSlot::Type::Markdown) {
                        const MarkdownNote note = doc->note(slot.markdownNoteId);
                        notes += note.isValid() && note.content.startsWith(QLatin1String("text of"));
                    } else if (slot.type == LinkSlot::Type::Position) {
                        const Annotations::Target to = Annotations::target(*doc, slot);
                        check(to.exists && to.annotation.isNull(), "a place, whatever was there");
                    }
                }
            }
        }
        check(things == 2 * 125 * 3 * 4 / 5 && notes == 2 * 75, QStringLiteral("all of them: %1 things, %2 notes").arg(things).arg(notes));
        check(!doc->hasPinnedCards() && !doc->modified, "nothing is changed");
        check(doc->saveBundle(path), "saved");
        const auto after = files(path);
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            check(after.value(it.key()) == it.value(), QStringLiteral("%1 is as it was").arg(it.key()));
        }
        for (auto it = after.cbegin(); it != after.cend(); ++it) {
            check(before.contains(it.key()), QStringLiteral("no other file: %1, %2 bytes").arg(it.key()).arg(it->size()));
        }
    }

    // ----- Changing -----

    struct Stage {
        std::unique_ptr<Document> doc;
        CanvasWidget canvas;
        DocumentViewport& view = canvas.viewport();
        QString page;
        QString id;

        Stage()
            : doc(Document::createNew(QStringLiteral("n")))
        {
            view.setDocument(doc.get());
            page = doc->pageUuidAt(0);
            auto link = std::make_unique<LinkObject>();
            id = link->id;
            doc->page(0)->addObject(std::move(link));
        }
        ~Stage() { view.setDocument(nullptr); }
        DocumentSession& session() { return *view.session(); }
        Annotations::Where where() const { return {page, {0, 0}, id}; }
        LinkObject& link() { return *Annotations::find(*doc, where()); }
        QJsonObject json() { return link().toJson(); }
        LinkSlot note(const QString& text)
        {
            MarkdownNote note = Annotations::newNote({});
            note.content = text;
            doc->saveNote(note);
            LinkSlot slot;
            slot.type = LinkSlot::Type::Markdown;
            slot.markdownNoteId = note.id;
            return slot;
        }
        void attach(const LinkSlot& slot)
        {
            Annotations::attach(session(), nullptr, where(), slot,
                                slot.type == LinkSlot::Type::Markdown
                                    ? QVector<UndoAction::ChangedNote>{{slot.markdownNoteId, {}, doc->noteData(slot.markdownNoteId)}}
                                    : QVector<UndoAction::ChangedNote>());
        }
    };

    static void more()
    {
        Stage stage;
        const QJsonObject before = stage.json();
        for (int i = 0; i < 12; ++i) {
            stage.attach(stage.note(QString::number(i)));
        }
        const QJsonObject all = stage.json();
        check(stage.link().filledSlotCount() == 12 && all["slots"].toArray().size() == 12, "twelve notes");
        check(made(all)->toJson() == all, "written and read");
        while (stage.view.canUndo()) {
            stage.view.undo();
        }
        check(stage.json() == before, "undone, one after the other");
        check(!stage.doc->note(all["slots"].toArray().at(11).toObject()["noteId"].toString()).isValid(), "with their files");
        while (stage.view.canRedo()) {
            stage.view.redo();
        }
        check(stage.json() == all, "and done again");
        for (int i = 0; i < 12; ++i) {
            check(stage.doc->note(stage.link().linkSlots.at(i).markdownNoteId).content == QString::number(i), "each with its text");
        }
    }

    static void less()
    {
        Stage stage;
        LinkSlot url;
        url.type = LinkSlot::Type::Url;
        url.url = QStringLiteral("a");
        stage.attach(stage.note(QStringLiteral("one")));
        stage.attach(url);
        stage.attach(stage.note(QStringLiteral("two")));
        const QString note = stage.link().linkSlots.at(0).markdownNoteId;
        const QByteArray data = stage.doc->noteData(note);
        const auto text = [&] { return stage.doc->note(note).content; };
        check(Annotations::detach(stage.session(), nullptr, stage.where(), 0), "one note less");
        check(stage.link().linkSlots.at(0).isEmpty() && stage.link().linkSlots.at(1).url == QLatin1String("a"), "the others keep their places");
        check(stage.doc->noteData(note).isNull(), "its file goes");
        check(!Annotations::detach(stage.session(), nullptr, stage.where(), 0) && !Annotations::detach(stage.session(), nullptr, stage.where(), 99), "there is nothing");
        stage.view.undo();
        check(stage.link().linkSlots.at(0).markdownNoteId == note && text() == QLatin1String("one"), "and comes back as it was");

        // What was written, as one step
        MarkdownNote now = stage.doc->note(note);
        now.content = QStringLiteral("changed");
        stage.doc->saveNote(now);
        Annotations::noteWritten(stage.session(), stage.where(), note, data);
        stage.view.undo();
        check(text() == QLatin1String("one"), "a note as it was");
        stage.view.redo();
        check(stage.doc->note(note).content == QLatin1String("changed"), "and as it is");
        stage.view.undo();
        stage.view.undo();
        check(stage.link().filledSlotCount() == 2, "then the step before");
    }

    static void pairs()
    {
        Stage stage;
        stage.doc->addPage();
        auto far2 = std::make_unique<LinkObject>();
        const Annotations::Where other{stage.doc->pageUuidAt(1), {0, 0}, far2->id};
        LinkSlot here, there;
        here.type = there.type = LinkSlot::Type::Position;
        here.targetPageUuid = other.page;
        here.targetObjectId = other.id;
        here.targetSlotIndex = 1;
        there.targetPageUuid = stage.page;
        there.targetObjectId = stage.id;
        there.targetSlotIndex = 0;
        far2->linkSlots[1] = there;
        far2->position = {300, 400};
        stage.doc->page(1)->addObject(std::move(far2));
        stage.link().linkSlots[0] = here;
        const Annotations::Target to = Annotations::target(*stage.doc, here);
        check(to.exists && to.annotation == other && qAbs(to.at.x() - 300) < 40, "it leads to the other one");
        Annotations::detach(stage.session(), nullptr, stage.where(), 0);
        check(stage.link().linkSlots.at(0).isEmpty() && Annotations::find(*stage.doc, other)->linkSlots.at(1).isEmpty(), "both ends go");
        stage.view.undo();
        check(stage.link().linkSlots.at(0).toJson() == here.toJson() && Annotations::find(*stage.doc, other)->linkSlots.at(1).toJson() == there.toJson(), "and come back");
    }

    static void frontMatter()
    {
        const QTemporaryDir dir;
        const auto doc = Document::createNew(QStringLiteral("n"));
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        check(doc->saveBundle(path), "saved");
        QDir().mkpath(path + QStringLiteral("/assets/notes"));
        const QString file = path + QStringLiteral("/assets/notes/a.md");
        QFile out(file);
        check(out.open(QIODevice::WriteOnly), "written by another program");
        out.write("---\ntitle: \"Mine\"\ntags: [exam, \"two\"]\n---\n\nText\n");
        out.close();
        MarkdownNote note = doc->note(QStringLiteral("a"));
        check(note.title == QLatin1String("Mine") && note.content.trimmed() == QLatin1String("Text"), "read");
        note.content = QStringLiteral("Other");
        check(doc->saveNote(note), "written");
        const QByteArray now = doc->noteData(QStringLiteral("a"));
        check(now.contains("tags: [exam, \"two\"]") && now.contains("Other") && now.contains("title: \"Mine\""), "with the tags");
    }

    static void withoutFolder()
    {
        const QTemporaryDir dir;
        Stage stage;
        stage.attach(stage.note(QStringLiteral("early")));
        const QString id = stage.link().linkSlots.at(0).markdownNoteId;
        check(stage.doc->note(id).content == QLatin1String("early"), "it is there at once");
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        stage.doc->markPageDirty(0);
        check(stage.doc->saveBundle(path) && QFile::exists(path + QStringLiteral("/assets/notes/") + id + QStringLiteral(".md")), "and saved with the notebook");
        const auto again = Document::loadBundle(path);
        check(again && again->note(id).content == QLatin1String("early"), "and read again");
    }

    static void pinned()
    {
        const QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        Stage stage;
        stage.doc->addPage();
        stage.attach(stage.note(QStringLiteral("x")));
        check(!stage.doc->hasPinnedCards(), "none");
        Annotations::change(stage.session(), nullptr, stage.where(), [](LinkObject& l) { l.pinned = true; l.pinnedAt = {5, -7}; });
        check(stage.doc->hasPinnedCards(), "one");
        const QJsonObject json = stage.json();
        check(json["pinned"].toBool() && made(json)->pinnedAt == QPointF(5, -7) && made(json)->toJson() == json, "in the notebook");
        stage.doc->markPageDirty(0);
        check(stage.doc->saveBundle(path), "saved");
        const auto again = Document::loadBundle(path);
        again ? again->readIndex() : void();
        check(again && again->hasPinnedCards(), "seen without loading its page");
        stage.view.undo();
        check(!stage.doc->hasPinnedCards() && !stage.json().contains("pinned"), "undone");
    }

    static void many()
    {
        const QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const auto doc = Document::createNew(QStringLiteral("n"));
            for (int page = 0; page < 500; ++page) {
                if (page > 0) {
                    doc->addPage();
                }
                for (int i = 0; i < 10; ++i) {
                    auto link = std::make_unique<LinkObject>();
                    link->position = {50.0 + 40 * i, 100.0};
                    MarkdownNote note = Annotations::newNote({});
                    note.content = QStringLiteral("note %1 on page %2").arg(i).arg(page);
                    doc->saveNote(note);
                    LinkSlot slot;
                    slot.type = LinkSlot::Type::Markdown;
                    slot.markdownNoteId = note.id;
                    link->attach(slot);
                    link->pinned = page == 499 && i == 9;
                    doc->page(page)->addObject(std::move(link));
                }
                doc->markPageDirty(page);
            }
            check(doc->saveBundle(path), "saved");
        }
        QElapsedTimer time;
        time.start();
        const auto doc = Document::loadBundle(path);
        const qint64 opened = time.restart();
        doc->readIndex();
        const qint64 read = time.restart();
        check(doc && doc->hasPinnedCards(), "opened");
        const qint64 first = time.nsecsElapsed();
        time.restart();
        for (int i = 0; i < 1000; ++i) {
            doc->hasPinnedCards();
        }
        const qint64 again = time.nsecsElapsed() / 1000;
        qInfo("    opened in %lld ms, index in %lld ms, looked for pinned ones in %.2f ms, and again in %.3f ms", opened, read, first / 1e6, again / 1e6);
        check(again < 2'000'000, "looking again takes no time");
    }
};
