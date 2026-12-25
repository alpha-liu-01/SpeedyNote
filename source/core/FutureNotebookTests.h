#pragma once

// ============================================================================
// FutureNotebookTests - what this version doesn't know has to survive it
// ============================================================================
// Run with: speedynote --test-future-notebook (debug-output builds)
//
// Takes a notebook, adds things no version has yet (an object type, fields
// everywhere, files), and then works with it: draw, save, copy, pack, close.
// All of it must still be there. Until alpha2's Phase 3 is done
// (docs/private/ALPHA2_NOTEBOOKS_SUBPLAN.md), THIS TEST FAILS.
// ============================================================================

#include "Document.h"
#include "Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/TextBoxObject.h"
#include "../sharing/NotebookExporter.h"
#include "../sharing/NotebookImporter.h"

#include <QDebug>
#include <QDirIterator>
#include <QTemporaryDir>

#include <functional>
#include <memory>

class FutureNotebookTests {
public:
    static bool runAllTests()
    {
        bool all = true;
        for (const bool edgeless : {false, true}) {
            const QString kind = edgeless ? QStringLiteral("canvas") : QStringLiteral("pages");
            struct Step { const char* name; std::function<QString(const QString&)> fn; };
            const Step steps[] = {
                {"opened and saved", [](const QString& path) { return edit(path, false); }},
                {"drawn on and saved", [](const QString& path) { return edit(path, true); }},
                {"drawn on, and out of memory", evict},
                {"saved elsewhere", saveAs},
                {"packed and unpacked", pack},
                {"closed", close},
            };
            for (const Step& step : steps) {
                QTemporaryDir dir;
                const QString path = dir.filePath(QStringLiteral("n.snb"));
                make(path, edgeless);
                const QStringList before = invented(path);
                const QString result = step.fn(path);
                const QStringList after = invented(result);
                QStringList lost;
                for (const QString& item : before) {
                    if (!after.contains(item)) {
                        lost.append(item);
                    }
                }
                const bool ok = !before.isEmpty() && !result.isEmpty() && lost.isEmpty();
                qDebug().noquote() << (ok ? "PASS:" : "FAIL:") << kind << step.name
                                   << (lost.isEmpty() ? QString() : QStringLiteral("- lost: ") + lost.join(QStringLiteral(", ")));
                all = all && ok;
            }
        }
        qDebug() << (all ? "All future notebook tests passed" : "SOME FUTURE NOTEBOOK TESTS FAILED");
        return all;
    }

private:
    using DocPtr = std::unique_ptr<Document>;

    static void change(const QString& file, const std::function<void(QJsonObject&)>& fn)
    {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly)) {
            return;
        }
        QJsonObject json = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        fn(json);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QJsonDocument(json).toJson(QJsonDocument::Compact));
        }
    }

    static void add(QJsonObject& json, const char* what)
    {
        json[QStringLiteral("invented")] = QStringLiteral("invented field of ") + QLatin1String(what);
    }

    static void inventIn(QJsonObject& container)
    {
        add(container, "a page");
        QJsonArray layers = container[QStringLiteral("layers")].toArray();
        QJsonObject layer = layers.at(0).toObject();
        add(layer, "a layer");
        QJsonArray strokes = layer[QStringLiteral("strokes")].toArray();
        QJsonObject stroke = strokes.at(0).toObject();
        add(stroke, "a stroke");
        strokes[0] = stroke;
        layer[QStringLiteral("strokes")] = strokes;
        layers[0] = layer;
        container[QStringLiteral("layers")] = layers;
        QJsonArray objects = container[QStringLiteral("objects")].toArray();
        QJsonObject box = objects.at(0).toObject();
        add(box, "a text box");
        objects[0] = box;
        QJsonObject object{{QStringLiteral("type"), QStringLiteral("invented object")},
                           {QStringLiteral("id"), QStringLiteral("f")},
                           {QStringLiteral("x"), 50}, {QStringLiteral("y"), 60},
                           {QStringLiteral("width"), 80}, {QStringLiteral("height"), 40},
                           {QStringLiteral("assets"), QJsonArray{QStringLiteral("assets/images/invented.png"),
                                                                 QStringLiteral("assets/sounds/invented.ogg")}}};
        objects.append(object);
        container[QStringLiteral("objects")] = objects;
    }

    static void make(const QString& path, bool edgeless)
    {
        DocPtr doc = Document::createNew(QStringLiteral("Future"),
                                         edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
        const auto fill = [](Page* page) {
            VectorStroke s;
            s.id = QStringLiteral("s");
            StrokePoint point;
            point.pos = QPointF(10, 10);
            s.points = {point, point};
            s.updateBoundingBox();
            page->activeLayer()->addStroke(s);
            auto box = std::make_unique<TextBoxObject>();
            box->id = QStringLiteral("b");
            box->size = QSizeF(50, 20);
            page->addObject(std::move(box));
        };
        QString container;
        if (edgeless) {
            fill(doc->getOrCreateTile(0, 0));
            doc->markTileDirty({0, 0});
            container = path + QStringLiteral("/tiles/0,0.json");
        } else {
            fill(doc->page(0));
            doc->markPageDirty(0);
            container = path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(0));
        }
        doc->saveBundle(path);
        doc.reset();
        change(container, &inventIn);
        change(path + QStringLiteral("/document.json"), [&](QJsonObject& json) {
            add(json, "the notebook");
            if (edgeless) {
                QJsonArray layers = json[QStringLiteral("layers")].toArray();
                QJsonObject layer = layers.at(0).toObject();
                add(layer, "a canvas layer");
                layers[0] = layer;
                json[QStringLiteral("layers")] = layers;
            }
        });
        for (const char* file : {"assets/images/invented.png", "assets/sounds/invented.ogg", "invented.dat"}) {
            const QString name = path + QLatin1Char('/') + QLatin1String(file);
            QDir().mkpath(QFileInfo(name).absolutePath());
            QFile f(name);
            if (f.open(QIODevice::WriteOnly)) {
                f.write("invented");
            }
        }
    }

    /// Everything invented that is in the notebook.
    static QStringList invented(const QString& path)
    {
        QStringList found;
        QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
        static const QRegularExpression value(QStringLiteral("\"(invented (?:field of|object)[^\"]*)\""));
        while (it.hasNext()) {
            const QString file = it.next();
            if (QFileInfo(file).completeBaseName() == QLatin1String("invented")) {
                found.append(file.mid(path.size() + 1));
                continue;
            }
            QFile f(file);
            if (file.endsWith(QLatin1String(".json")) && f.open(QIODevice::ReadOnly)) {
                auto matches = value.globalMatch(QString::fromUtf8(f.readAll()));
                while (matches.hasNext()) {
                    found.append(matches.next().captured(1));
                }
            }
        }
        return found;
    }

    static void touch(Document& doc)
    {
        VectorStroke s;
        s.id = QStringLiteral("new");
        StrokePoint point;
        s.points = {point, point};
        s.updateBoundingBox();
        if (doc.isEdgeless()) {
            doc.getTile(0, 0)->activeLayer()->addStroke(s);
            doc.markTileDirty({0, 0});
        } else {
            doc.page(0)->activeLayer()->addStroke(s);
            doc.markPageDirty(0);
        }
    }

    static QString edit(const QString& path, bool draw)
    {
        const DocPtr doc = Document::loadBundle(path);
        if (draw) {
            touch(*doc);
        }
        return doc->saveBundle(path) ? path : QString();
    }

    static QString evict(const QString& path)
    {
        const DocPtr doc = Document::loadBundle(path);
        touch(*doc);
        doc->isEdgeless() ? doc->evictTile({0, 0}) : doc->evictPage(0);
        return path;
    }

    static QString saveAs(const QString& path)
    {
        const QString target = path + QStringLiteral("-2.snb");
        const DocPtr doc = Document::loadBundle(path);
        return doc->saveBundle(target) ? target : QString();
    }

    static QString pack(const QString& path)
    {
        const DocPtr doc = Document::loadBundle(path);
        NotebookExporter::ExportOptions options;
        options.destPath = path + QStringLiteral(".snbx");
        return NotebookExporter::exportPackage(doc.get(), options).success
            ? NotebookImporter::importPackage(options.destPath, path + QStringLiteral("-unpacked")).extractedSnbPath
            : QString();
    }

    static QString close(const QString& path)
    {
        Document::loadBundle(path)->cleanupOrphanedAssets();
        return path;
    }
};
