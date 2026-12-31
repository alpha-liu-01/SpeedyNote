#pragma once

// ============================================================================
// FutureNotebookTests - what this version doesn't know has to survive it
// ============================================================================
// Run with: speedynote --test-future-notebook (debug-output builds)
//
// Takes a notebook, adds things no version has yet (an object type, fields
// everywhere, files), and then works with it: draw, save, copy, pack, close.
// All of it must still be there.
// ============================================================================

#include "BundleAssets.h"
#include "ContainerFile.h"
#include "Document.h"
#include "Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"
#include "../objects/OcrTextObject.h"
#include "../objects/TextBoxObject.h"
#include "../objects/UnknownObject.h"
#include "../sharing/NotebookExporter.h"
#include "../sharing/NotebookImporter.h"

#include <QBuffer>
#include <QDebug>
#include <QDirIterator>
#include <QPainter>
#include <QPdfWriter>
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
        struct Test { const char* name; void (*fn)(); };
        const Test tests[] = {
            {"every field is there again, unchanged", everyField},
            {"no field is known here and missing in the lists", listsAreComplete},
            {"points are only looked for in strokes", pointsInStrokes},
            {"PDF pages with nothing but unknown things", almostPlainPdfPages},
            {"PDF page whose file is still to come", pageStillToCome},
            {"the notebook's only PDF source", onlyPdfSource},
            {"pages copied to another notebook", copiedPages},
            {"names that lead out of the notebook", namesOutside},
            {"a layer copied, a tile emptied", layersAndTiles},
            {"an image in a format of the future", unreadableImage},
            {"unknown objects show a picture or a frame", shown},
        };
        for (const Test& test : tests) {
            s_failed = false;
            test.fn();
            qDebug().noquote() << (s_failed ? "FAIL:" : "PASS:") << test.name;
            all = all && !s_failed;
        }
        qDebug() << (all ? "All future notebook tests passed" : "SOME FUTURE NOTEBOOK TESTS FAILED");
        return all;
    }

private:
    using DocPtr = std::unique_ptr<Document>;
    static inline bool s_failed = false;

    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            s_failed = true;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return ok;
    }

    static QJsonObject json(const char* text)
    {
        QJsonParseError error;
        const QJsonObject object = QJsonDocument::fromJson(text, &error).object();
        check(error.error == QJsonParseError::NoError, error.errorString());
        return object;
    }

    static QJsonObject readJson(const QString& file)
    {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    }

    static void writeFile(const QString& file, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(file).absolutePath());
        QFile f(file);
        check(f.open(QIODevice::WriteOnly) && f.write(data) == data.size(), QStringLiteral("wrote ") + file);
    }

    static QByteArray png(const QColor& color)
    {
        QImage image(20, 10, QImage::Format_RGB32);
        image.fill(color);
        QByteArray data;
        QBuffer buffer(&data);
        image.save(&buffer, "PNG");
        return data;
    }

    /// Where two values differ, as a path.
    static QStringList differences(const QJsonValue& was, const QJsonValue& is, const QString& at = {})
    {
        if (was == is) {
            return {};
        }
        QStringList out;
        if (was.isObject() && is.isObject()) {
            QStringList names = was.toObject().keys() + is.toObject().keys();
            names.removeDuplicates();
            for (const QString& name : std::as_const(names)) {
                out += differences(was.toObject().value(name), is.toObject().value(name),
                                   at + QLatin1Char('/') + name);
            }
        } else if (was.isArray() && is.isArray() && was.toArray().size() == is.toArray().size()) {
            for (int i = 0; i < was.toArray().size(); ++i) {
                out += differences(was.toArray().at(i), is.toArray().at(i),
                                   QStringLiteral("%1/%2").arg(at).arg(i));
            }
        } else {
            out.append(at);
        }
        return out;
    }

    /// Objects as this version writes them, with something new everywhere.
    static QJsonArray futureObjects(const QString& layer)
    {
        QJsonArray objects = json(R"({"objects": [
          {"type":"textbox","id":"b1","x":1.5,"y":2,"width":80,"height":30,"zOrder":0,"locked":false,
           "visible":true,"rotation":0,"layer":"LAYER","text":"t","fontSize":12,"textLayoutVersion":1,
           "fontColor":"#ff000000","backgroundColor":"#00000000",
           "runs":[{"from":0,"to":1,"bold":true}],"assets":["assets/fonts/new.ttf"]},
          {"type":"image","id":"i1","x":1,"y":2,"width":80,"height":30,"zOrder":1,"locked":false,
           "visible":true,"rotation":0,"layer":"LAYER","imagePath":"known.png","imageHash":"known",
           "maintainAspectRatio":true,"originalAspectRatio":2,"crop":[0.5,0,1,1],
           "assets":["assets/images/known.png","assets/images/original.png"]},
          {"type":"link","id":"l1","x":10,"y":20,"width":100,"height":14,"zOrder":2,"locked":false,
           "visible":true,"rotation":0,"layer":"LAYER","description":"d","iconColor":"#b4646464",
           "assets":["assets/notes/n1.md"],"folded":true,
           "slots":[{"type":"markdown","noteId":"n1","shownAt":7},
                    {"type":"file","file":"assets/files/a.zip","points":[{"x":1,"y":2,"p":1}]},
                    {"type":"empty"},
                    {"type":"url","url":"https://example.org/4"}],
           "region":{"style":1,"color":"#80ffee00","shape":"round",
                     "rects":[{"x":0,"y":0,"w":100,"h":14}],
                     "sourceRange":{"source":0,"startBox":1,"startChar":2,"endBox":3,"endChar":4,
                                    "pageUuid":"p","quote":"around it"}}},
          {"type":"ocr_text","id":"o1","x":1,"y":2,"width":80,"height":30,"zOrder":3,"locked":false,
           "visible":true,"rotation":0,"layer":"LAYER","text":"t","fontColor":"#ff000000",
           "backgroundColor":"#00000000","sourceStrokeIds":["s"],"confidence":0.5,"engineId":"e",
           "ocrDirty":false,"ocrLocked":true,"alternatives":["a","b"]},
          {"type":"shape","id":"u1","x":5,"y":6,"width":80,"height":30,"zOrder":4,"locked":true,
           "visible":true,"rotation":12.5,"layer":"","preview":"assets/images/preview.png",
           "assets":["assets/images/preview.png","assets/sounds/a.ogg"],"big":9007199254740993,
           "nested":{"layers":[{"strokes":[{"points":[{"x":1,"y":2,"p":1},{"x":3,"y":4,"p":1}]}]}],
                     "null":null,"escaped \"points\":[":["\\",{}]}}
        ]})").value(QStringLiteral("objects")).toArray();
        check(objects.size() == 5, "the objects are there");
        for (auto object : objects) {
            QJsonObject tied = object.toObject();
            if (!tied.value(QStringLiteral("layer")).toString().isEmpty()) {
                tied[QStringLiteral("layer")] = layer;
                object = tied;
            }
        }
        return objects;
    }

    static QJsonArray futureStrokes()
    {
        return json(R"({"strokes": [
          {"id":"s1","color":"#ff102030","thickness":2.5,"points":[{"x":1,"y":2,"p":0.5},{"x":30,"y":40,"p":1}]},
          {"id":"s2","color":"#ff102030","thickness":2.5,"joint_end":"j",
           "points":[{"x":1,"y":2,"p":0.5,"t":5},{"x":30,"y":40,"p":1}],"brush":{"points":[{"x":1,"y":2}]}}
        ]})").value(QStringLiteral("strokes")).toArray();
    }

    /// A notebook with something new in every place that keeps it.
    static void makeFull(const QString& path, bool edgeless)
    {
        make(path, edgeless);
        const auto fill = [&](QJsonObject& container) {
            container[QStringLiteral("group")] = json(R"({"layers":[{"strokes":[{"points":[{"x":1,"y":2,"p":1}]}]}]})");
            container[QStringLiteral("links")] = json(R"({"points":[{"x":1,"y":2,"p":1}]})");
            container[QStringLiteral("assets")] = QJsonArray{QStringLiteral("assets/images/paper.png")};
            QJsonArray layers = container[QStringLiteral("layers")].toArray();
            QJsonObject layer = layers.at(0).toObject();
            layer[QStringLiteral("strokes")] = futureStrokes();
            layer[QStringLiteral("points")] = json(R"({"points":[{"x":1,"y":2,"p":1}]})");
            layers[0] = layer;
            container[QStringLiteral("layers")] = layers;
            container[QStringLiteral("objects")] = futureObjects(layer.value(QStringLiteral("id")).toString());
        };
        const QString folder = path + (edgeless ? QStringLiteral("/tiles/") : QStringLiteral("/pages/"));
        const QStringList files = QDir(folder).entryList({QStringLiteral("*.json")}, QDir::Files);
        for (const QString& file : files) {
            change(folder + file, fill);
        }
        for (const char* image : {"known", "original", "preview", "paper", "cover"}) {
            writeFile(path + QStringLiteral("/assets/images/%1.png").arg(QLatin1String(image)),
                      png(QColor(0, 0, 200)));
        }
        // (That of the object which was replaced)
        QFile::rename(path + QStringLiteral("/assets/images/invented.png"),
                      path + QStringLiteral("/assets/images/unused.png"));
        writeFile(path + QStringLiteral("/assets/sounds/a.ogg"), "sound");
        writeFile(path + QStringLiteral("/assets/fonts/new.ttf"), "font");
        writeFile(path + QStringLiteral("/assets/notes/n1.md"), "note");
        writeFile(path + QStringLiteral("/assets/files/a.zip"), "zip");
        writeFile(path + QStringLiteral("/extra/deep/file.bin"), "bin");
        writeFile(path + QStringLiteral("/.stversions/old.json"), "of a sync program");
        change(path + QStringLiteral("/notebook.json"), [&](QJsonObject& manifest) {
            manifest[QStringLiteral("assets")] = QJsonArray{QStringLiteral("assets/images/cover.png")};
            manifest[QStringLiteral("places")] = json(R"({"list":[{"name":"n","x":1}]})");
            QJsonObject background = manifest[QStringLiteral("default_background")].toObject();
            background[QStringLiteral("template")] = QStringLiteral("dots");
            manifest[QStringLiteral("default_background")] = background;
            manifest[QStringLiteral("pdfs")] = json(R"({"l":[{"id":"p1","name":"gone.pdf",
                "hash":"h","size":5,"pages":3,"title":"Paper","relative_path":"../gone.pdf"}]})")
                .value(QStringLiteral("l"));
            manifest[QStringLiteral("needs_to_open")] = QJsonArray();
            manifest[QStringLiteral("deleted")] = json(R"({"sheets":[{"id":"x"}]})");
            const QString list = edgeless ? QStringLiteral("tiles") : QStringLiteral("pages");
            QJsonArray entries = manifest.value(list).toArray();
            check(!entries.isEmpty(), "a list");
            for (auto value : entries) {
                QJsonObject entry = value.toObject();
                entry[QStringLiteral("outlook")] = 5;
                if (!edgeless) {
                    entry[QStringLiteral("pdf_page")] = 1;  // so that the source is in use
                    entry[QStringLiteral("pdf")] = QStringLiteral("p1");
                }
                value = entry;
            }
            manifest[list] = entries;
        });
    }

    static void touchAll(Document& doc)
    {
        for (int i = 0; i < doc.pageCount(); ++i) {
            check(doc.page(i), "the page opens");
            doc.markPageDirty(i);
        }
        for (const auto& tile : doc.allKnownTileCoords()) {
            check(doc.getTile(tile.first, tile.second), "the tile opens");
            doc.markTileDirty(tile);
        }
    }

    static void everyField()
    {
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("n.snb"));
            makeFull(path, edgeless);
            const auto compare = [&](const QString& what, const QString& now, const QString& then) {
                QDirIterator it(then, QDir::Files, QDirIterator::Subdirectories);
                int files = 0;
                while (it.hasNext()) {
                    const QString file = it.next().mid(then.size() + 1);
                    if (file.startsWith(QLatin1Char('.')) || file.contains(QLatin1String("unused"))) {
                        continue;
                    }
                    ++files;
                    if (!check(QFile::exists(now + QLatin1Char('/') + file), what + QStringLiteral(": lost ") + file)
                        || !file.endsWith(QLatin1String(".json"))) {
                        continue;
                    }
                    QJsonObject was = readJson(then + QLatin1Char('/') + file);
                    QJsonObject is = readJson(now + QLatin1Char('/') + file);
                    // Of the save itself, or the time and place of it. An edgeless
                    // notebook has no PDF, so that source goes.
                    for (const char* name : {"rev", "modified_by", "modified_at", "known", edgeless ? "pdfs" : ""}) {
                        was.remove(QLatin1String(name));
                        is.remove(QLatin1String(name));
                    }
                    QStringList changed = differences(was, is, file);
                    changed.removeIf([](const QString& at) {
                        return at.endsWith(QLatin1String("/relative_path")) || at.endsWith(QLatin1String("/has_file"));
                    });
                    check(changed.isEmpty(), what + QStringLiteral(": ") + changed.join(QStringLiteral(", ")));
                }
                check(files > 10, QStringLiteral("%1 files compared").arg(files));
            };
            // As this version writes it, before anything unknown is lost or not
            const QString original = dir.filePath(QStringLiteral("original"));
            check(Document::duplicate(path, original, QStringLiteral("Future")), "copied");
            change(original + QStringLiteral("/notebook.json"), [&](QJsonObject& manifest) {
                manifest[QStringLiteral("id")] = Document::peekBundleId(path);
            });

            DocPtr doc = Document::loadBundle(path);
            touchAll(*doc);
            check(doc->saveBundle(path), "saved");
            doc->cleanupOrphanedAssets();
            compare(edgeless ? QStringLiteral("canvas") : QStringLiteral("pages"), path, original);
            check(!QFile::exists(path + QStringLiteral("/assets/images/unused.png")), "unused images still go");

            const QString elsewhere = dir.filePath(QStringLiteral("elsewhere.snb"));
            check(doc->saveBundle(elsewhere), "saved elsewhere");
            doc->cleanupOrphanedAssets();
            compare(QStringLiteral("elsewhere"), elsewhere, original);
            check(!QFile::exists(elsewhere + QStringLiteral("/.stversions")), "nothing of sync programs is copied");
            doc.reset();

            // Cleaning up without having read any page
            Document::loadBundle(elsewhere)->cleanupOrphanedAssets();
            compare(QStringLiteral("only opened"), elsewhere, original);
        }
    }

    /// A field that is written but not listed would be kept as unknown, and come
    /// back after it was taken away.
    static void listsAreComplete()
    {
        std::vector<std::unique_ptr<InsertedObject>> objects;
        auto image = std::make_unique<ImageObject>();
        image->setPixmap(QPixmap::fromImage(QImage(4, 4, QImage::Format_RGB32)));
        objects.push_back(std::move(image));
        auto link = std::make_unique<LinkObject>();
        link->description = QStringLiteral("d");
        link->descriptionUserEdited = true;
        link->setRegionFromPageRects({QRectF(0, 0, 10, 10)});
        link->region.sourceRange.pageUuid = QStringLiteral("p");
        link->region.sourceRange.startBoxIndex = link->region.sourceRange.endBoxIndex = 1;
        link->region.sourceRange.stale = true;
        link->linkSlots[0].type = LinkSlot::Type::Position;
        link->linkSlots[0].targetPageUuid = link->linkSlots[0].targetObjectId = QStringLiteral("x");
        link->linkSlots[0].targetSlotIndex = 1;
        link->linkSlots[1].type = LinkSlot::Type::Position;
        link->linkSlots[1].isEdgelessTarget = true;
        link->linkSlots[2].type = LinkSlot::Type::Markdown;
        link->linkSlots[2].markdownNoteId = QStringLiteral("n");
        objects.push_back(std::move(link));
        auto text = std::make_unique<OcrTextObject>();
        text->text = text->fontFamily = QStringLiteral("t");
        text->fontSize = 5;
        text->textLayoutVersion = 1;
        text->alignment = TextAlignment::Right;
        text->showBorder = false;
        text->ocrLocked = true;
        text->wordSegments.append(OcrTextBlock::WordSegment());
        objects.push_back(std::move(text));
        Page page;
        for (auto& object : objects) {
            const QJsonObject written = object->toJson();
            const auto read = InsertedObject::fromJson(written);
            check(read->unknownFields().isEmpty(),
                  object->type() + QStringLiteral(": ") + read->unknownFields().keys().join(QLatin1Char(' ')));
            if (const auto* l = dynamic_cast<const LinkObject*>(read.get())) {
                check(l->region.unknown.isEmpty() && l->region.sourceRange.unknown.isEmpty(), "the region");
                for (const LinkSlot& slot : l->linkSlots) {
                    check(slot.unknown.isEmpty(), "a slot");
                }
            }
            page.addObject(std::move(object));
        }
        VectorStroke stroke;
        stroke.points = {StrokePoint(), StrokePoint()};
        page.activeLayer()->addStroke(stroke);
        page.pdfSourceId = page.bookmarkLabel = QStringLiteral("x");
        const auto read = Page::fromJson(page.toJson());
        check(!read->hasUnknown() && read->activeLayer()->strokes().first().unknown.isEmpty(), "a page");

        QTemporaryDir dir;
        for (const bool edgeless : {false, true}) {
            const QString path = dir.filePath(edgeless ? QStringLiteral("e.snb") : QStringLiteral("p.snb"));
            const DocPtr doc = Document::createNew(QStringLiteral("n"), edgeless ? Document::Mode::Edgeless
                                                                              : Document::Mode::Paged);
            PdfSource source;
            source.id = source.path = source.relativePath = source.hash = QStringLiteral("x");
            source.size = source.pageCount = 1;
            source.bundled = source.primary = true;
            source.bundledFile = QStringLiteral("pdfs/x");
            source.pageMap.insert(1, 1);
            doc->m_pdfSources.push_back(source);
            source.id = QStringLiteral("y");
            source.primary = false;
            doc->m_pdfSources.push_back(source);
            if (!edgeless) {
                doc->m_pagePdfIndex[doc->pageUuidAt(0)] = 0;
                doc->m_pagePdfSource[doc->pageUuidAt(0)] = QStringLiteral("y");
                doc->page(0)->backgroundType = Page::BackgroundType::PDF;
                doc->page(0)->pdfPageNumber = 0;
                doc->page(0)->pdfSourceId = QStringLiteral("y");
            } else {
                doc->getOrCreateTile(0, 0)->activeLayer()->addStroke(stroke);
            }
            doc->ocrLanguage = QStringLiteral("de");
            doc->ocrSnapToBackground = doc->ocrAutoRecognize = doc->m_ocrTextVisible = true;
            doc->ocrCjkGridModeOverride = doc->pdfInvertDarkOverride = doc->pdfInvertIncludeImagesOverride = 1;
            check(doc->saveBundle(path), "saved");
            const DocPtr loaded = Document::loadBundle(path);
            QStringList unknown = loaded->m_unknown.keys() + loaded->m_backgroundUnknown.keys();
            for (const PdfSource& s : loaded->m_pdfSources) {
                unknown += s.unknown.keys();
            }
            for (const LayerDefinition& layer : loaded->m_edgelessLayers) {
                unknown += layer.unknown.keys();
            }
            for (const QJsonObject& entry : std::as_const(loaded->m_pageMetadataUnknown)) {
                unknown += entry.keys();
            }
            const Page* page = edgeless ? loaded->getTile(0, 0) : loaded->page(0);
            check(unknown.isEmpty() && !page->hasUnknown(),
                  QStringLiteral("the notebook: ") + (unknown + page->unknown.keys()).join(QLatin1Char(' ')));
        }
    }

    static void pointsInStrokes()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath(QStringLiteral("pages")));
        const ContainerRequest request{dir.path(), QStringLiteral("p"), {}, 0};
        const auto same = [&](const QByteArray& data, const QString& what) {
            writeFile(dir.filePath(QStringLiteral("pages/p.json")), data);
            QJsonParseError error;
            const QJsonObject plain = QJsonDocument::fromJson(data, &error).object();
            ContainerFile file = ContainerFile::read(request);
            if (error.error != QJsonParseError::NoError) {
                check(file.status == ContainerFile::Status::Broken, what + QStringLiteral(" is broken"));
                return;
            }
            const QJsonObject wanted = Page::fromJson(plain)->toJson();
            const QJsonObject got = Page::fromJson(file.json, std::move(file.layers))->toJson();
            QStringList changed = differences(wanted, got);
            if (!plain.contains(QStringLiteral("uuid"))) {  // ids that are missing are made up
                changed.removeIf([](const QString& at) {
                    return at.endsWith(QLatin1String("id"));
                });
            }
            check(file.status == ContainerFile::Status::Ok && changed.isEmpty(),
                  what + QStringLiteral(": ") + changed.join(QLatin1Char(' ')));
        };
        QJsonObject page = json(R"({"a":{"layers":[{"strokes":[{"points":[{"x":1,"y":2,"p":1}]}]}]},
            "b":"\\\"layers\":[","uuid":"p","points":[{"x":1,"y":2,"p":1}],
            "layers":[{"id":"l","name":"\"strokes\":[{\"points\":[]}]","points":[{"x":1,"y":2}]},
                      {"id":"m","extra":[[{"points":[{"x":9,"y":9,"p":9}]}]]}, {"id":"n"}]})");
        QJsonArray layers = page[QStringLiteral("layers")].toArray();
        for (int i = 0; i < 2; ++i) {
            QJsonObject layer = layers[i].toObject();
            layer[QStringLiteral("strokes")] = futureStrokes();
            layers[i] = layer;
        }
        page[QStringLiteral("layers")] = layers;
        page[QStringLiteral("objects")] = futureObjects(QStringLiteral("l"));
        const QByteArray compact = QJsonDocument(page).toJson(QJsonDocument::Compact);
        same(compact, QStringLiteral("compact"));
        same(QJsonDocument(page).toJson(QJsonDocument::Indented), QStringLiteral("indented"));
        for (const char* odd : {"{}", "[]", "", "{\"layers\":7}", "{\"layers\":[7,[],{}]}",
                                "{\"layers\":[{\"id\":\"l\",\"strokes\":[1,{\"id\":\"s\",\"points\":[]},{\"id\":\"t\",\"points\":{}}]}]}",
                                "{\"layers\":[{\"id\":\"l\",\"strokes\":[{\"id\":\"s\",\"points\":[{\"x\":1,\"y\":2,\"tilt\":3}]}]}]}"}) {
            same(odd, QLatin1String(odd));
        }
        // Cut off anywhere it is broken, never something else
        for (qsizetype size = 1; size < compact.size(); size += 7) {
            same(compact.left(size), QStringLiteral("cut at %1").arg(size));
        }
    }

    static DocPtr pdfNotebook(const QString& path)
    {
        const QString pdf = QFileInfo(path).absolutePath() + QStringLiteral("/paper.pdf");
        {
            QPdfWriter writer(pdf);
            QPainter painter(&writer);
            for (int i = 0; i < 6; ++i) {
                painter.drawText(500, 500, QStringLiteral("page %1").arg(i));
                if (i < 5) {
                    writer.newPage();
                }
            }
        }
        DocPtr doc = Document::createForPdf(QStringLiteral("pdf"), pdf);
        for (int i = 0; i < doc->pageCount(); ++i) {
            doc->page(i)->isBookmarked = true;  // so that each has a file
            doc->markPageDirty(i);
        }
        check(doc->saveBundle(path), "saved");
        return doc;
    }

    /// The main file has arrived from another device, the page not yet. It must not look
    /// like a page without notes, or somebody writes on it and there are two versions.
    static void pageStillToCome()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const DocPtr written = pdfNotebook(path);
        const QString file = path + QStringLiteral("/pages/%1.json").arg(written->pageUuidAt(2));
        const QString elsewhere = dir.filePath(QStringLiteral("late.json"));
        check(QFile::rename(file, elsewhere), "one is missing");
        DocPtr doc = Document::loadBundle(path);
        check(doc && doc->pageCount() == 6 && doc->page(1), "the notebook opens, with all pages listed");
        check(!doc->page(2), "it isn't taken for an empty page");
        doc->page(1)->isBookmarked = false;
        doc->markPageDirty(1);
        check(doc->saveBundle(path) && !QFile::exists(file), "saving doesn't make one up");
        check(QFile::rename(elsewhere, file), "it arrives");
        doc = Document::loadBundle(path);
        check(doc && doc->pageCount() == 6 && doc->page(2) && doc->page(2)->isBookmarked, "and is there as it was");
    }

    static void almostPlainPdfPages()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const auto file = [&](const Document& doc, int i) {
            return path + QStringLiteral("/pages/%1.json").arg(doc.pageUuidAt(i));
        };
        DocPtr doc = pdfNotebook(path);
        for (int i = 0; i < 6; ++i) {
            change(file(*doc, i), [&](QJsonObject& page) {
                page[QStringLiteral("isBookmarked")] = false;
                QJsonArray layers = page[QStringLiteral("layers")].toArray();
                QJsonObject layer = layers.at(0).toObject();
                switch (i) {
                case 1: add(page, "a page"); break;
                case 2: add(layer, "a layer"); break;
                case 3: page[QStringLiteral("objects")] = QJsonArray{futureObjects(QStringLiteral("l")).at(4)}; break;
                case 4: layer[QStringLiteral("name")] = QStringLiteral("Notes"); break;
                case 5: layers.append(json(R"({"id":"2","name":"Second"})")); break;
                default: break;
                }
                layers[0] = layer;
                page[QStringLiteral("layers")] = layers;
            });
        }
        doc = Document::loadBundle(path);
        touchAll(*doc);
        check(doc->saveBundle(path), "saved again");
        // Page 0 is plain, but its file knows which versions there were. Without it another
        // device could not tell an emptied page from one that was never written on.
        for (int i = 0; i < 6; ++i) {
            check(QFile::exists(file(*doc, i)), QStringLiteral("page %1 keeps its file").arg(i));
        }
        const DocPtr again = Document::loadBundle(path);
        check(again->page(3)->objectCount() == 1 && again->page(5)->layerCount() == 2
                  && again->page(4)->layer(0)->name == QLatin1String("Notes"),
              "with what is in it");
    }

    /// Written in the old, shorter way, it would lose what is new.
    static void onlyPdfSource()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const QString pdf = pdfNotebook(path)->pdfPath();
        const QString manifest = path + QStringLiteral("/notebook.json");
        change(manifest, [&](QJsonObject& json) {
            QJsonArray pdfs = json.value(QStringLiteral("pdfs")).toArray();
            check(pdfs.size() == 1, "one PDF");
            QJsonObject source = pdfs.at(0).toObject();
            source[QStringLiteral("title")] = QStringLiteral("Paper");
            json[QStringLiteral("pdfs")] = QJsonArray{source};
        });
        const DocPtr doc = Document::loadBundle(path);
        check(doc->saveBundle(path) && doc->pdfPath() == pdf, "saved, with the PDF");
        const QJsonObject source = readJson(manifest).value(QStringLiteral("pdfs")).toArray().at(0).toObject();
        check(source.value(QStringLiteral("title")).toString() == QLatin1String("Paper"), "its title is kept");
    }

    static void copiedPages()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const QStringList files = {QStringLiteral("images/known.png"), QStringLiteral("images/original.png"),
                                   QStringLiteral("images/preview.png"), QStringLiteral("images/paper.png"),
                                   QStringLiteral("sounds/a.ogg"), QStringLiteral("fonts/new.ttf"),
                                   QStringLiteral("notes/n1.md")};
        makeFull(path, false);
        for (const bool saved : {true, false}) {
            const DocPtr source = Document::loadBundle(path);
            const QString target = dir.filePath(saved ? QStringLiteral("a.snb") : QStringLiteral("b.snb"));
            const DocPtr copy = Document::createNew(QStringLiteral("copy"));
            if (saved) {
                check(copy->saveBundle(target), "saved first");
            }
            const auto result = copy->importPagesFrom(source.get(), {source->pageUuidAt(0)}, 1);
            check(result.insertedPageJson.size() == 1 && copy->saveBundle(target), "copied and saved");
            copy->cleanupOrphanedAssets();
            for (const QString& file : files) {
                check(QFile::exists(target + QStringLiteral("/assets/") + file),
                      file + (saved ? QStringLiteral(" is there") : QStringLiteral(" is there, saved later")));
            }
            check(!QFile::exists(target + QStringLiteral("/assets/images/cover.png")), "but no others");
            const DocPtr loaded = Document::loadBundle(target);
            const Page* page = loaded->page(1);
            check(page->objects.size() == 5 && page->unknown.contains(QStringLiteral("group"))
                      && page->activeLayer()->strokes().at(1).unknown.contains(QStringLiteral("brush")),
                  "with all that is on it");
        }
    }

    static void namesOutside()
    {
        for (const char* name : {"assets/images/a.png", "assets/x", "assets/a/b/c d.ogg"}) {
            check(BundleAssets::isInside(QLatin1String(name)), QLatin1String(name));
        }
        for (const char* name : {"", "assets", "assets/", "/etc/passwd", "../a.png", "assets/../notebook.json",
                                 "assets/images/../../x", "assets//x", "assets\\..\\x", "assets/./x",
                                 "notebook.json", "assets/x/"}) {
            check(!BundleAssets::isInside(QLatin1String(name)), QLatin1String(name));
        }
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        make(path, false);
        writeFile(dir.filePath(QStringLiteral("secret.txt")), "secret");
        const QString folder = path + QStringLiteral("/pages/");
        change(folder + QDir(folder).entryList(QDir::Files).value(0), [](QJsonObject& page) {
            page[QStringLiteral("assets")] = QJsonArray{QStringLiteral("assets/../../secret.txt")};
            page[QStringLiteral("objects")] = json(R"({"l":[
                {"type":"image","id":"i","imagePath":"../../../secret.txt","width":9,"height":9},
                {"type":"new","id":"n","preview":"../secret.txt","assets":["../secret.txt"]}]})")
                .value(QStringLiteral("l"));
        });
        const DocPtr source = Document::loadBundle(path);
        QDir().mkpath(dir.filePath(QStringLiteral("deep/er")));
        const QString target = dir.filePath(QStringLiteral("deep/er/t.snb"));
        const DocPtr copy = Document::createNew(QStringLiteral("copy"));
        copy->saveBundle(target);
        copy->importPagesFrom(source.get(), {source->pageUuidAt(0)}, 1);
        copy->saveBundle(target);
        QDirIterator it(dir.filePath(QStringLiteral("deep")), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            check(!it.next().endsWith(QLatin1String("secret.txt")), "nothing from outside is copied");
        }
    }

    static void layersAndTiles()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        makeFull(path, true);
        DocPtr doc = Document::loadBundle(path);
        doc->getTile(0, 0);
        const int copy = doc->duplicateEdgelessLayer(0);
        check(!doc->m_edgelessLayers.at(copy).unknown.isEmpty()
                  && doc->getTile(0, 0)->layer(copy)->unknown == doc->getTile(0, 0)->layer(0)->unknown
                  && !doc->getTile(0, 0)->layer(copy)->unknown.isEmpty(),
              "a copied layer has it too");
        doc->getTile(0, 0)->clearContent();
        doc->markTileDirty({0, 0});
        doc->removeTileIfEmpty(0, 0);
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        check(doc->getTile(0, 0) && doc->getTile(0, 0)->hasUnknown(), "an emptied tile stays for what is left");

        // A tile that was away while someone drew on it
        QFile tile(path + QStringLiteral("/tiles/0,0.json"));
        const QString aside = dir.filePath(QStringLiteral("aside.json"));
        doc = Document::loadBundle(path);
        check(tile.rename(aside), "away");
        check(!doc->getTile(0, 0), "it can't be read");
        VectorStroke stroke;
        stroke.id = QStringLiteral("on top");
        stroke.points = {StrokePoint(), StrokePoint()};
        doc->getOrCreateTile(0, 0)->activeLayer()->addStroke(stroke);
        doc->markTileDirty({0, 0});
        check(tile.rename(path + QStringLiteral("/tiles/0,0.json")), "back");
        check(doc->saveBundle(path), "saved with both");
        doc = Document::loadBundle(path);
        check(doc->getTile(0, 0)->hasContent() && !doc->getTile(0, 0)->unknown.isEmpty()
                  && !doc->getTile(0, 0)->layer(0)->unknown.isEmpty(),
              "nothing of either is lost");
    }

    static void unreadableImage()
    {
        const QJsonObject was = json(R"({"type":"image","id":"i","x":0,"y":0,"width":9,"height":9,
            "imagePath":"","embeddedImageData":"bm90IGFuIGltYWdl","embeddedImageFormat":"new"})");
        const auto object = InsertedObject::fromJson(was);
        const QJsonObject is = object->toJson();
        check(is[QStringLiteral("embeddedImageData")] == was[QStringLiteral("embeddedImageData")]
                  && is[QStringLiteral("embeddedImageFormat")] == was[QStringLiteral("embeddedImageFormat")],
              "its data is kept");
        auto* image = static_cast<ImageObject*>(object.get());
        image->setPixmap(QPixmap::fromImage(QImage(4, 4, QImage::Format_RGB32)));
        image->markAssetPersisted();
        image->imagePath = QStringLiteral("a.png");
        check(!image->toJson().contains(QStringLiteral("embeddedImageData")), "until it gets another picture");
    }

    static QImage painted(const InsertedObject& object)
    {
        QImage image(120, 80, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        object.render(painter, 1.0);
        return image;
    }

    static void shown()
    {
        QTemporaryDir dir;
        writeFile(dir.filePath(QStringLiteral("assets/images/p.png")), png(Qt::red));
        QJsonObject data = json(R"({"type":"shape","id":"u","x":10,"y":10,"width":100,"height":60})");
        auto object = InsertedObject::fromJson(data);
        check(object && object->type() == QLatin1String("shape") && !object->hasHandles()
                  && object->loadAssets(dir.path()), "it is an object");
        QImage image = painted(*object);
        check(image.pixelColor(20, 20) == QColor(235, 235, 235) && image.pixelColor(5, 5) == QColor(Qt::white),
              "a grey frame");
        check(!object->exportCopy(false), "which isn't exported");

        data[QStringLiteral("preview")] = QStringLiteral("assets/images/p.png");
        object = InsertedObject::fromJson(data);
        check(!object->isAssetLoaded() && object->loadAssets(dir.path()), "its picture is loaded");
        image = painted(*object);
        check(image.pixelColor(20, 20) == QColor(Qt::red) && image.pixelColor(100, 60) == QColor(Qt::red)
                  && image.pixelColor(5, 5) == QColor(Qt::white), "in its place");
        check(object->exportCopy(false) && painted(*object->exportCopy(false)) == image, "and exported");
        check(object->assets() == QStringList{QStringLiteral("assets/images/p.png")},
              "and in use, listed or not");

        check(!InsertedObject::fromJson({}) && !InsertedObject::fromJson(json(R"({"id":"x"})")),
              "what has no type is no object");
    }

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
        change(path + QStringLiteral("/notebook.json"), [&](QJsonObject& json) {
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
