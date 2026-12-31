#pragma once

// ============================================================================
// RandomEditsTests - notebooks changed at random stay sound (alpha3, Phase 1)
// ============================================================================
// Run with: speedynote --test-random-edits (debug-output builds)
//
// SPEEDYNOTE_RANDOM_FROM=4711 SPEEDYNOTE_RANDOM_COUNT=1: only number 4711, with
// all that was done and what is in the notebooks then. SPEEDYNOTE_RANDOM_KEEP=
// <folder> keeps the notebooks, to look at them.
// ============================================================================

#include "RandomEdits.h"

#include <QDir>
#include <QFileInfo>

#include <QDebug>
#include <QHashSeed>
#include <QTemporaryDir>

#include <functional>

class RandomEditsTests {
public:
    static bool runAllTests()
    {
        // The order in a QHash is another one in each run otherwise
        QHashSeed::setDeterministicGlobalSeed();
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"the same number gives the same notebooks", testRepeatable},
            {"two devices change a notebook, and what they save is sound", testSound},
            {"through two views it becomes the same as through one", testTwoViews},
        };
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            t.fn();
            qInfo().noquote() << (s_failures == 0 ? "  PASS" : "  FAIL") << t.name;
            failed += s_failures > 0;
        }
        qInfo().noquote() << QStringLiteral("=== Results: %1 failed ===").arg(failed);
        return failed == 0;
    }

private:
    static inline int s_failures = 0;
    static inline int s_emptied = 0;

    static bool check(bool condition, const QString& what)
    {
        if (!condition && ++s_failures <= 20) {
            qWarning().noquote() << "    check failed:" << what;
        }
        return condition;
    }

    static int fromEnvironment(const char* name, int otherwise)
    {
        bool ok = false;
        const int value = qEnvironmentVariableIntValue(name, &ok);
        return ok ? value : otherwise;
    }

    static void testRepeatable()
    {
        for (const bool canvas : {false, true}) {
            QByteArray digests[2];
            QStringList logs[2];
            QStringList lines[2];
            for (int run = 0; run < 2; ++run) {
                QTemporaryDir dir;
                NotebookCopies copies(dir.path(), 7, canvas);
                check(copies.edit(0, 40) && copies.edit(1, 40), "both can be changed");
                digests[run] = NotebookContents::read(copies.path(0)).digest()
                               + NotebookContents::read(copies.path(1)).digest();
                logs[run] = copies.log();
                    logs[run].replaceInStrings(QRegularExpression(QStringLiteral("(stroke|object|text of) [0-9a-f]{8}")), QStringLiteral("\\1"));
                lines[run] = NotebookContents::read(copies.path(0)).lines() + NotebookContents::read(copies.path(1)).lines();
            }
            check(digests[0] == digests[1] && logs[0] == logs[1], canvas ? "canvas" : "pages");
            for (const auto* text : {&logs, &lines}) {
                for (int i = 0; i < (*text)[0].size(); ++i) {
                    if ((*text)[0][i] != (*text)[1].value(i)) {
                        qInfo().noquote() << "    first:" << (*text)[0][i] << "\n    then: " << (*text)[1].value(i);
                        break;
                    }
                }
            }
            // To compare with other computers
            qInfo().noquote() << "    number 7," << (canvas ? "canvas:" : "pages:") << digests[0];
        }
    }

    /// (beta1 6.3) With undo, which is one history for both
    static void testTwoViews()
    {
        const int from = fromEnvironment("SPEEDYNOTE_RANDOM_FROM", 1);
        const int count = qMax(1, fromEnvironment("SPEEDYNOTE_RANDOM_COUNT", 30) / 2);
        for (int number = from; number < from + count; ++number) {
            for (const bool canvas : {false, true}) {
                QStringList logs[2], lines[2];
                for (int run = 0; run < 2; ++run) {
                    QTemporaryDir dir;
                    NotebookCopies copies(dir.path(), quint64(number), canvas);
                    copies.twoViews = run == 1;
                    check(copies.edit(0, 60), QStringLiteral("it can be changed"));
                    logs[run] = copies.log();
                    logs[run].replaceInStrings(QRegularExpression(QStringLiteral("(stroke|object|text of) [0-9a-f]{8}")), QStringLiteral("\\1"));
                    lines[run] = NotebookContents::linesWithoutIds(copies.path(0));
                }
                if (check(lines[0] == lines[1], QStringLiteral("number %1, %2").arg(number).arg(QLatin1String(canvas ? "canvas" : "pages")))) {
                    continue;
                }
                for (const auto* text : {&logs, &lines}) {
                    for (int i = 0; i < (*text)[0].size(); ++i) {
                        if ((*text)[0][i] != (*text)[1].value(i)) {
                            qInfo().noquote() << "    one view: " << (*text)[0][i] << "\n    two views:" << (*text)[1].value(i);
                            break;
                        }
                    }
                }
            }
        }
    }

    static void testSound()
    {
        const int from = fromEnvironment("SPEEDYNOTE_RANDOM_FROM", 1);
        const int count = fromEnvironment("SPEEDYNOTE_RANDOM_COUNT", 30);
        std::array<int, RandomEdits::Kinds> done{};
        for (int number = from; number < from + count; ++number) {
            for (const bool canvas : {false, true}) {
                QTemporaryDir dir;
                QString folder = dir.path();
                if (const QString keep = qEnvironmentVariable("SPEEDYNOTE_RANDOM_KEEP"); !keep.isEmpty()) {
                    folder = QStringLiteral("%1/%2-%3").arg(keep).arg(number).arg(QLatin1String(canvas ? "canvas" : "pages"));
                    check(!QFileInfo::exists(folder) && QDir().mkpath(folder), folder + QStringLiteral(" can't be made, or is there"));
                }
                NotebookCopies copies(folder, quint64(number), canvas);
                const NotebookContents before = NotebookContents::read(copies.path(-1));
                const int already = s_failures;
                const QString which = QStringLiteral("number %1, %2").arg(number)
                                          .arg(QLatin1String(canvas ? "canvas" : "pages"));
                sound(before, before, which + QStringLiteral(", before"));
                for (int i = 0; i < 2; ++i) {
                    check(copies.edit(i, 40), which);
                    // Closed and opened again: what is noted as deleted has to last
                    check(copies.edit(i, 15), which);
                    sound(before, NotebookContents::read(copies.path(i)),
                          which + QStringLiteral(", device %1").arg(i), copies.emptied(i));
                    // What is on the disk is what the app reads
                    const std::unique_ptr<Document> doc = Document::loadBundle(copies.path(i));
                    check(doc && idsIn(*doc) == NotebookContents::read(copies.path(i)).items.keys(),
                          which + QStringLiteral(": the app reads something else"));
                }
                check(before.digest() == NotebookContents::read(copies.path(-1)).digest(),
                      which + QStringLiteral(": the original stays as it was"));
                if (s_failures > already || count == 1) {
                    qInfo().noquote() << copies.log().join(QLatin1Char('\n'));
                    for (int i = 0; count == 1 && i < 2; ++i) {
                        qInfo().noquote() << which << "device" << i << '\n' + NotebookContents::read(copies.path(i)).lines().join(QLatin1Char('\n'));
                    }
                }
                for (size_t k = 0; k < done.size(); ++k) done[k] += copies.done()[k];
            }
        }
        QStringList counts;
        for (int k = 0; k < RandomEdits::Kinds; ++k) {
            counts << QStringLiteral("%1 %2").arg(QLatin1String(RandomEdits::name(k))).arg(done[size_t(k)]);
            check(count < 10 || done[size_t(k)] > 0, QStringLiteral("never done: ") + QLatin1String(RandomEdits::name(k)));
        }
        qInfo().noquote() << "   " << counts.join(QStringLiteral(", "));
        qInfo().noquote() << QStringLiteral("    %1 deletions on tiles that were empty for a while").arg(s_emptied);
    }

    static QStringList idsIn(Document& doc)
    {
        QStringList ids;
        const auto add = [&ids](const Page* page) {
            for (int l = 0; page && l < page->layerCount(); ++l) {
                for (const VectorStroke& s : page->layer(l)->strokes()) ids << s.id;
            }
            if (page) for (const auto& object : page->objects) ids << object->id;
        };
        if (doc.isEdgeless()) {
            for (const auto& tile : doc.allKnownTileCoords()) add(doc.getTile(tile.first, tile.second));
        } else {
            for (int i = 0; i < doc.pageCount(); ++i) add(doc.page(i));
        }
        ids.sort();
        return ids;
    }

    /// What a merge relies on: whatever was there @p before and is gone, is noted.
    static void sound(const NotebookContents& before, const NotebookContents& after, const QString& which,
                      const QSet<QString>& emptied = {})
    {
        for (const QString& problem : after.problems) check(false, which + QStringLiteral(": ") + problem);
        for (const QString& place : before.places) {
            if (after.places.contains(place)) {
                check(!after.deletedPlaces.contains(place), which + QStringLiteral(": %1 is there and noted as deleted").arg(place));
            } else {
                check(after.deletedPlaces.contains(place), which + QStringLiteral(": %1 is gone, but not noted").arg(place));
            }
        }
        for (auto it = before.items.cbegin(); it != before.items.cend(); ++it) {
            const auto now = after.items.constFind(it.key());
            if ((now != after.items.cend() && now->place == it->place) || !after.places.contains(it->place)) {
                continue;
            }
            s_emptied += emptied.contains(it->place);
            check(after.deleted.value(it->place).contains(it.key()),
                  which + QStringLiteral(": %1 %2 left %3, but that isn't noted").arg(it->kind, it.key(), it->place));
        }
        for (auto it = before.layers.cbegin(); it != before.layers.cend(); ++it) {
            if (!it.key().isEmpty() && !after.places.contains(it.key())) continue;
            for (const QString& layer : *it) {
                if (after.layers.value(it.key()).contains(layer)) continue;
                check(it.key().isEmpty() ? after.deletedPlaces.contains(layer) : after.deleted.value(it.key()).contains(layer),
                      which + QStringLiteral(": layer %1 of %2 is gone, but not noted").arg(layer, it.key()));
            }
        }
    }
};
