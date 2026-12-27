// ============================================================================
// --bench-autosave: does the pen notice when the notebook is saved?
// ============================================================================
// Somebody writes without a pause on a page full of ink, in real time, 125 times a
// second. Parts with autosave (every 1.5 s, twenty times as often as normal) and
// without take turns. Each step is one event of the pen, the frame that shows it,
// and whatever else the event loop had to do: that is where a save would be felt.
// ============================================================================

#include "ViewportBenchmark.h"

#include "../viewport/CanvasWidget.h"
#include "../core/AutoSave.h"
#include "../core/Document.h"
#include "../core/DocumentManager.h"
#include "../core/DocumentViewport.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <cmath>

namespace {

VectorStroke handwriting(QPointF at, int seed)
{
    VectorStroke s;
    s.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    s.color = Qt::black;
    s.baseThickness = 2.5;
    for (int i = 0; i < 60; ++i) {
        StrokePoint p;
        p.pos = at + QPointF(i * 0.4 + 4 * std::sin(i * 0.3 + seed), 7 * std::cos(i * 0.45 + seed));
        p.pressure = 0.4 + 0.3 * std::sin(i * 0.2);
        p.timestamp = i * 8;
        s.points.append(p);
    }
    s.updateBoundingBox();
    return s;
}

struct Part {
    QVector<double> steps;
    int saves = 0;
    void print(QTextStream& out, const QString& name)
    {
        std::sort(steps.begin(), steps.end());
        const auto at = [&](double q) { return steps.at(std::min<int>(steps.size() - 1, int(q * steps.size()))); };
        out << QStringLiteral("%1  steps %2  saves %3  p50 %4  p95 %5  p99 %6  p99.9 %7  longest %8 ms\n")
                   .arg(name, -9).arg(steps.size()).arg(saves).arg(at(0.5), 0, 'f', 2).arg(at(0.95), 0, 'f', 2)
                   .arg(at(0.99), 0, 'f', 2).arg(at(0.999), 0, 'f', 2).arg(steps.last(), 0, 'f', 2);
        out.flush();
    }
};

} // namespace

int ViewportBenchmark::runAutoSave(const QString& outDir)
{
    QTextStream out(stdout);
    const QString dir = outDir.isEmpty() ? QStringLiteral("bench-autosave") : outDir;
    QDir().mkpath(dir);
    const auto number = [](const char* variable, int otherwise) {
        bool ok = false;
        const int value = qEnvironmentVariableIntValue(variable, &ok);
        return ok ? value : otherwise;
    };
    const int strokes = number("SPEEDYNOTE_BENCH_STROKES", 4000);
    const int pages = number("SPEEDYNOTE_BENCH_PAGES", 1000);
    constexpr int kParts = 4;       // of each kind
    constexpr int kPartMs = 6000;

    const QString path = QDir(dir).filePath(QStringLiteral("dense.snb"));
    {
        const auto doc = Document::createNew(QStringLiteral("Dense"));
        for (int i = 1; i < pages; ++i) {
            doc->addPage();
        }
        VectorLayer* layer = doc->page(0)->activeLayer();
        for (int i = 0; i < strokes; ++i) {
            layer->addStroke(handwriting(QPointF(30 + (i % 25) * 30, 30 + (i / 25) * 990.0 / (strokes / 25 + 1)), i));
        }
        doc->markPageDirty(0);
        QElapsedTimer time;
        time.start();
        if (!doc->saveBundle(path)) {
            out << "Cannot write " << path << "\n";
            return 1;
        }
        out << strokes << " strokes on a page of " << pages << ", saved in " << time.elapsed() << " ms\n";
    }

    DocumentManager manager;
    Document* doc = manager.loadDocument(path);
    CanvasWidget vpWidget;
    DocumentViewport& vp = vpWidget.viewport();
    CanvasWidget::of(vp).resize(1200, 800);
    CanvasWidget::of(vp).show();
    vp.setDocument(doc);
    vp.setCurrentTool(ToolType::Pen);
    Part with, without;
    Part* part = nullptr;
    QObject::connect(&manager, &DocumentManager::documentAutoSaved, [&] { if (part) ++part->saves; });
    AutoSave::times.most = 1500;

    const auto send = [&vp](PointerEvent::Type type, QPointF at) {
        PointerEvent pe;
        pe.type = type;
        pe.source = PointerEvent::Stylus;
        pe.viewportPos = at;
        pe.pageHit = vp.viewportToPage(at);
        pe.pressure = 0.5;
        vp.benchmarkPointer(pe);
    };
    const auto write = [&](Part* into, int ms) {
        part = into;
        QElapsedTimer clock, step;
        clock.start();
        for (int i = 0; clock.elapsed() < ms; ++i) {
            step.start();
            const int k = i % 40;
            const QPointF at(200 + (i / 40 % 20) * 40 + k, 300 + 25 * std::sin(k * 0.4));
            if (k < 32) {  // the rest is the way to the next stroke
                send(k == 0 ? PointerEvent::Press : k == 31 ? PointerEvent::Release : PointerEvent::Move, at);
            }
            CanvasWidget::of(vp).repaint();
            QCoreApplication::processEvents();
            into->steps.append(step.nsecsElapsed() / 1e6);
            const qint64 rest = (i + 1) * 8 - clock.elapsed();
            if (rest > 0) {
                QThread::msleep(rest);
            }
        }
        part = nullptr;
    };
    Part warmup;
    AutoSave::setOn(false);
    write(&warmup, 1500);
    for (int i = 0; i < kParts; ++i) {
        AutoSave::setOn(false);
        write(&without, kPartMs);
        AutoSave::setOn(true);
        write(&with, kPartMs);
        doc->finishSaving();
    }
    without.print(out, QStringLiteral("without"));
    with.print(out, QStringLiteral("autosave"));

    // How long the GUI thread is busy with it
    const auto busy = [&](const QString& what, const std::function<void()>& change) {
        QVector<double> start, finish, write;
        for (int i = 0; i < 9; ++i) {
            change();
            QElapsedTimer time;
            time.start();
            QFuture<void> done = doc->startSaving(path);
            start.append(time.nsecsElapsed() / 1e6);
            done.waitForFinished();
            write.append(time.nsecsElapsed() / 1e6);
            time.restart();
            doc->finishSaving();
            finish.append(time.nsecsElapsed() / 1e6);
        }
        for (auto* list : {&start, &finish, &write}) std::sort(list->begin(), list->end());
        out << QStringLiteral("%1  start %2 ms, finish %3 ms, on the other thread %4 ms\n")
                   .arg(what, -16).arg(start.at(4), 0, 'f', 2).arg(finish.at(4), 0, 'f', 2).arg(write.at(4), 0, 'f', 1);
    };
    AutoSave::setOn(false);
    busy(QStringLiteral("after a stroke"), [&] {
        doc->page(0)->activeLayer()->addStroke(handwriting(QPointF(300, 300), 1));
        doc->markPageDirty(0);
    });
    busy(QStringLiteral("after a new page"), [&] { doc->addPage(); });
    vp.setDocument(nullptr);
    manager.closeDocument(doc);
    IndexWork::finish();
    AutoSave::setOn(true);
    return 0;
}
