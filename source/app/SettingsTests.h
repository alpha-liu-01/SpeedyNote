#pragma once

// ============================================================================
// SettingsTests, ToolStateTests - what the app keeps (alpha3, Phase 2)
// ============================================================================
// Run with: speedynote --test-settings, --test-tool-state (debug-output builds)
//
// They use files of their own, never the user's settings.
// ============================================================================

#include "../viewport/TestCanvas.h"
#include "Settings.h"
#include "ToolState.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <memory>

/// Settings in a file of their own, as long as it lives
class SettingsFile
{
public:
    explicit SettingsFile(const QByteArray& content = {})
    {
        QFile file(path());
        if (file.open(QIODevice::WriteOnly)) {
            file.write(content);
        }
        file.close();
        m_before = Settings::useFile(path());
        ToolState::instance().load();
    }
    ~SettingsFile()
    {
        Settings::useFile(m_before);
        ToolState::instance().load();
    }

    QString path() const { return m_folder.filePath(QStringLiteral("App.conf")); }
    QByteArray content() const
    {
        Settings::sync();
        QFile file(path());
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    /// As another program would read it
    QVariant stored(const char* key) const
    {
        return QSettings(path(), QSettings::IniFormat).value(QLatin1String(key));
    }

    // As these versions write them on Linux
    static QByteArray from163()
    {
        return R"([General]
RecentDocuments=/tmp/a.snb, /tmp/b.snb
customAccentColor=#aa5500
languageOverride=de
ocrCjkGridMode=true
ocrLanguage=ja-JP
touchGestureMode=1
useCustomAccentColor=true
useSystemLanguage=false

[FileDialogs]
lastOpenDirectory=/tmp

[background]
color=#fffff0
gridColor=#c0c0ff
gridSpacing=24
lineSpacing=40
type=4

[display]
pdfDarkMode=false
skipImageMasking=true

[eraser]
eraserMode=1
selectedSize=2
size1=6.5
size2=20
size3=500

[highlighter]
autoHighlight=0
selectedColor=1
selectionSource=1

[marker]
color1=@Variant(\0\0\0\x43\x1\xff\xff\x11\x11\x22\x22\x33\x33\0\0)
selectedColor=2
selectedThickness=1
thickness1=9.5

[page]
height=1123
width=794

[palmRejection]
delayMs=250
enabled=true

[pen]
color2=@Variant(\0\0\0\x43\x1\xff\xff\xaa\xaa\xbb\xbb\xcc\xcc\0\0)
selectedColor=1
selectedThickness=2
thickness1=0.2
thickness3=12.5

[scrollbar]
horizontalEdge=Bottom
pinned=false
verticalEdge=Right

[tools]
minStrokeWidth=0.8
panOutsidePages=false
wheelScrollSpeed=65

[ui]
leftSidebarWidth=310
)";
    }
    static QByteArray fromAlpha1()
    {
        return R"([autosave]
on=false

[canvas]
gpuCrashed=true

[display]
canvasFrameRate=twice
canvasRenderer=cpu

[eraser]
eraserMode=1
eraserModeVersion=3
partial\selectedSize=0
partial\size1=9
partial\size2=15
partial\size3=25
selectedSize=2
size1=6.5
whole\selectedSize=1
whole\size1=5
whole\size2=17
whole\size3=40

[highlighter]
autoHighlight=2
highlightOnRelease=false

[pen]
minWidth1=0.1
minWidth2=99
minWidth3=1

[tools]
eraserUndoGrouping=1
minStrokeWidth=0.8
)";
    }

private:
    QTemporaryDir m_folder;
    QString m_before;
};

/// What these tests share
class AppTests
{
protected:
    struct Test { const char* name; std::function<void()> fn; };
    static inline bool s_ok = true;

    static void check(bool ok, const char* what)
    {
        if (!ok) {
            qDebug() << "  FAILED:" << what;
            s_ok = false;
        }
    }
    static bool run(const std::initializer_list<Test>& tests)
    {
        bool all = true;
        for (const Test& test : tests) {
            s_ok = true;
            test.fn();
            qDebug() << (s_ok ? "PASS:" : "FAIL:") << test.name;
            all = all && s_ok;
        }
        qDebug() << (all ? "All tests passed" : "SOME TESTS FAILED");
        return all;
    }
};

// ============================================================================

class SettingsTests : private AppTests
{
public:
    static bool runAllTests()
    {
        return run({
            {"the settings of 1.6.3", old163},
            {"the settings of alpha1", oldAlpha1},
            {"defaults", defaults},
            {"stored the way 1.x reads them", sameKinds},
            {"changes are told once, and only real ones", changes},
            {"changes made together", together},
            {"by name", byName},
            {"read from another thread", otherThread},
        });
    }

private:
    static void old163()
    {
        const SettingsFile file(SettingsFile::from163());
        check(Settings::get(Option::recentDocuments).size() == 2, "recent notebooks");
        check(Settings::get(Option::customAccentColor) == QLatin1String("#aa5500")
                  && Settings::get(Option::useCustomAccentColor), "accent color");
        check(Settings::get(Option::language) == QLatin1String("de") && !Settings::get(Option::useSystemLanguage),
              "language");
        check(Settings::get(Option::ocrLanguage) == QLatin1String("ja-JP") && Settings::get(Option::ocrCjkGridMode),
              "handwriting recognition");
        check(Settings::get(Option::touchGestureMode) == int(TouchGestureMode::YAxisOnly), "touch");
        check(Settings::get(Option::palmRejection) && Settings::get(Option::palmRejectionDelayMs) == 250, "palm");
        check(!Settings::get(Option::pdfDarkMode) && Settings::get(Option::skipImageMasking), "PDF colors");
        check(Settings::get(Option::wheelScrollSpeed) == 65 && !Settings::get(Option::panOutsidePages), "scrolling");
        check(!Settings::get(Option::scrollBarPinned, true), "scroll bars");
        const Settings::Paper paper = Settings::paper();
        check(paper.size == QSizeF(794, 1123) && paper.type == int(Page::BackgroundType::Lines)
                  && paper.color == QColor(0xff, 0xff, 0xf0) && paper.gridColor == QColor(0xc0, 0xc0, 0xff)
                  && paper.gridSpacing == 24 && paper.lineSpacing == 40, "paper, whatever the theme");
        check(Settings::folder(Option::lastSaveFolder, QStringLiteral("/x")) == QLatin1String("/x"), "no folder yet");
    }

    static void oldAlpha1()
    {
        const SettingsFile file(SettingsFile::fromAlpha1());
        check(!Settings::get(Option::autoSave), "autosave");
        check(Settings::get(Option::canvasRenderer) == QLatin1String("cpu"), "canvas");
        check(Settings::get(Option::canvasFrameRate) == QLatin1String("twice"), "frame rate");
        check(Settings::get(Option::gpuCrashed), "a crash noted before");
        check(Settings::get(Option::eraserUndoGrouping) == 1, "undo of the eraser");
    }

    static void defaults()
    {
        const SettingsFile file;
        check(Option::paperType.fallback == int(Page::BackgroundType::Grid), "grid paper");
        check(Option::touchGestureMode.fallback == int(TouchGestureMode::Full), "full touch gestures");
        check(Settings::paper().color == QColor(Qt::white), "light paper");
        Settings::set(Option::paperColor, QStringLiteral("#2b2b2b"));
        check(Settings::paper().color == QColor(0x2b, 0x2b, 0x2b), "dark paper that somebody chose");
        Settings::set(Option::paperGridColor, QStringLiteral("#404040"));
        check(Settings::paper().color == QColor(Qt::white), "dark paper that nobody chose");
        Settings::remove(Option::paperColor);
        Settings::remove(Option::paperGridColor);
        check(!Settings::has(Option::pageWidth) && Settings::paper().size == QSizeF(816, 1056), "letter");
        check(Settings::get(Option::scrollBarPinned, true) && !Settings::get(Option::scrollBarPinned, false),
              "a default that depends on the device");
    }

    static void sameKinds()
    {
        const SettingsFile file;
        Settings::setPaper({QSizeF(794, 1123), 4, Qt::white, Qt::black, 24, 40});
        Settings::set(Option::pdfDarkMode, false);
        Settings::set(Option::wheelScrollSpeed, 62.5);
        Settings::set(Option::lastOpenTabs, {QStringLiteral("/a, b.snb"), QStringLiteral("/c.snb")});
        const QByteArray content = file.content();
        for (const char* line : {"width=794\n", "color=#ffffff\n", "type=4\n", "pdfDarkMode=false\n",
                                 "wheelScrollSpeed=62.5\n", "lastOpenTabs=\"/a, b.snb\", /c.snb\n"}) {
            check(QByteArray(content).replace("\r\n", "\n").contains(line), line);
        }
    }

    static void changes()
    {
        const SettingsFile file;
        QStringList told;
        QObject here;
        connectChanges(&here, told);
        int dark = 0;
        Settings::instance().onChange(Option::pdfDarkMode, &here, [&] { ++dark; });
        Settings::set(Option::pdfDarkMode, true);  // the default, but now chosen
        Settings::set(Option::pdfDarkMode, true);
        Settings::set(Option::pdfDarkMode, false);
        Settings::set(Option::ocrCjkGridMode, true);
        check(dark == 2 && told.size() == 3, "told of each change once");
        Settings::remove(Option::ocrCjkGridMode);
        Settings::remove(Option::ocrCjkGridMode);
        check(told.size() == 4 && !Settings::get(Option::ocrCjkGridMode), "and of a removal");
    }

    static void together()
    {
        const SettingsFile file;
        {
            const Settings::Together together;
            Settings::set(Option::language, QStringLiteral("fr"));
            check(Settings::get(Option::language) == QLatin1String("fr"), "read back before it is written");
            {
                const Settings::Together again;
                Settings::set(Option::ocrLanguage, QStringLiteral("fr-FR"));
            }
            Settings::set(Option::pdfDarkMode, false);
        }
        check(file.stored("languageOverride") == QLatin1String("fr")
                  && file.stored("ocrLanguage") == QLatin1String("fr-FR")
                  && !file.stored("display/pdfDarkMode").toBool(), "all stored");
    }

    static void byName()
    {
        const SettingsFile file(SettingsFile::from163());
        const QStringList known = Settings::known();
        check(known.contains(QLatin1String("autosave/on")) && known.contains(QLatin1String("page/width")), "known");
        check(!known.contains(QLatin1String("canvas/gpuCrashed")), "not what the app keeps for itself");
        const QVariant spacing = Settings::value(QStringLiteral("background/gridSpacing"));
        check(spacing.typeId() == QMetaType::Int && spacing.toInt() == 24, "with its type");
        check(Settings::value(QStringLiteral("autosave/on")) == QVariant(true), "or its default");
        check(Settings::setValue(QStringLiteral("background/gridSpacing"), 16.0)
                  && Settings::get(Option::paperGridSpacing) == 16, "stored as its own type");
        check(!Settings::setValue(QStringLiteral("no/such"), 1) && !Settings::value(QStringLiteral("no/such")).isValid(),
              "an unknown name");
    }

    static void otherThread()
    {
        const SettingsFile file(SettingsFile::from163());
        bool right = true;
        const std::unique_ptr<QThread> thread(QThread::create([&right] {
            for (int i = 0; i < 300; ++i) {
                right = right && Settings::get(Option::ocrLanguage) == QLatin1String("ja-JP");
            }
        }));
        thread->start();
        for (int i = 0; i < 300; ++i) {
            Settings::set(Option::paperGridSpacing, i);
        }
        thread->wait();
        check(right, "while others are written");
    }

    static void connectChanges(QObject* context, QStringList& told)
    {
        QObject::connect(&Settings::instance(), &Settings::changed, context,
                         [&told](const QString& key) { told.append(key); });
    }
};

// ============================================================================

class ToolStateTests : private AppTests
{
public:
    static bool runAllTests()
    {
        return run({
            {"the pens of 1.6.3", old163},
            {"the pens of alpha1", oldAlpha1},
            {"pens nobody has changed", defaults},
            {"pens for the paper one has", forPaper},
            {"older ways to store the highlighter", oldHighlighter},
            {"1.x can read them", for1x},
            {"lists of any length", anyLength},
            {"favorites", favorites},
            {"two views with different pens", twoViews},
            {"new views start with the last one's", newViews},
            {"what can't be", nonsense},
        });
    }

private:
    static ToolState& tools() { return ToolState::instance(); }

    static void old163()
    {
        const SettingsFile file(SettingsFile::from163());
        const ToolChoice choice;
        check(tools().colors(Kit::Pen)[1] == QColor(0xaa, 0xbb, 0xcc) && choice.colorIndex(Kit::Pen) == 1, "pen color");
        check(choice.width(Kit::Pen) == ToolState::Width{12.5, 0.8}, "pen width, with the one minimum of old");
        check(tools().widths(Kit::Pen)[0] == ToolState::Width{0.2, 0.2}, "the minimum is no more than the width");
        check(tools().colors(Kit::Marker)[0] == QColor(0x11, 0x22, 0x33)
                  && tools().colors(Kit::Highlighter)[0] == QColor(0x11, 0x22, 0x33), "shared by marker and highlighter");
        check(choice.colorIndex(Kit::Marker) == 2 && choice.colorIndex(Kit::Highlighter) == 1, "but picked apart");
        check(tools().widths(Kit::Marker)[0].width == 9.5 && choice.width(Kit::Marker).width == 16, "marker width");
        check(tools().widths(Kit::WholeEraser)[0].width == 6.5 && tools().widths(Kit::WholeEraser)[2].width == 100,
              "eraser sizes, none too large");
        check(choice.widthIndex(Kit::WholeEraser) == 2 && choice.width(Kit::PartialEraser).width == 15, "eraser picked");
        check(tools().eraserMode() == EraserMode::Lasso, "1 was the lasso");
        check(tools().highlightStyle() == HighlightStyle::Cover && !tools().highlightOnRelease(), "0 was off");
        check(tools().highlighterMode() == HighlighterMode::Ocr, "text from OCR");

        tools().load();
        check(tools().eraserMode() == EraserMode::Lasso && tools().widths(Kit::WholeEraser)[0].width == 6.5,
              "the same the next time");
        check(file.stored("eraser/size1").toDouble() == 6.5, "and 1.6.3 finds its sizes where they were");
    }

    static void oldAlpha1()
    {
        const SettingsFile file(SettingsFile::fromAlpha1());
        const ToolChoice choice;
        check(tools().eraserMode() == EraserMode::Partial, "1 is the partial eraser now");
        check(choice.width(Kit::PartialEraser).width == 9 && choice.width(Kit::WholeEraser).width == 17,
              "each eraser has its sizes");
        check(tools().widths(Kit::Pen)[0] == ToolState::Width{2, 0.1} && tools().widths(Kit::Pen)[1].min == 5
                  && tools().widths(Kit::Pen)[2].min == 1, "a minimum for each pen");
        check(tools().highlightStyle() == HighlightStyle::Underline && !tools().highlightOnRelease(), "highlighter");
    }

    static void defaults()
    {
        const SettingsFile file;
        const ToolChoice choice;
        check(choice.colorIndex(Kit::Pen) == 2 && choice.width(Kit::Pen) == ToolState::Width{2, 0.3}, "pen");
        check(choice.color(Kit::Marker).alpha() == 128 && choice.color(Kit::Highlighter).alpha() == 128
                  && choice.color(Kit::Pen).alpha() == 255, "see-through marker and highlighter");
        check(choice.width(Kit::WholeEraser).width == 15 && tools().eraserMode() == EraserMode::Normal, "eraser");
        check(tools().highlightOnRelease() && tools().highlightStyle() == HighlightStyle::Cover, "highlighter");
        check(!file.content().replace("colorsFor", "").contains("color"), "nothing stored that nobody chose");
    }

    /// Whoever had chosen white paper in a dark app has pens for white paper
    static void forPaper()
    {
        const Setting<QString> kept{QStringLiteral("tools/colorsFor")};
        {
            const SettingsFile file("[background]\ncolor=#ffffff\n");
            check(Settings::get(kept) == QLatin1String("light"), "white");
        }
        const SettingsFile file("[background]\ncolor=#202020\n");
        check(Settings::get(kept) == QLatin1String("dark"), "nearly black");
    }

    static void oldHighlighter()
    {
        {
            const SettingsFile file("[highlighter]\nautoHighlight=true\n");
            check(tools().highlightStyle() == HighlightStyle::Cover && tools().highlightOnRelease(), "true");
        }
        {
            const SettingsFile file("[highlighter]\nautoHighlight=false\n");
            check(tools().highlightStyle() == HighlightStyle::Cover && !tools().highlightOnRelease(), "false");
        }
        const SettingsFile file("[highlighter]\nautoHighlight=0\nhighlightOnRelease=true\n");
        check(tools().highlightStyle() == HighlightStyle::Cover && tools().highlightOnRelease(), "0, and on since");
    }

    static void for1x()
    {
        const SettingsFile file;
        ToolChoice choice;
        tools().setColor(Kit::Highlighter, 1, QColor(1, 2, 3));
        tools().setWidth(Kit::Pen, 0, {3.5, 1.5});
        tools().setHighlightStyle(HighlightStyle::DottedUnderline);
        tools().setEraserMode(EraserMode::Lasso);
        choice.pickColor(Kit::Marker, 1);
        choice.pickWidth(Kit::PartialEraser, 2);
        check(file.stored("marker/color2").value<QColor>() == QColor(1, 2, 3), "color");
        check(file.content().contains("color2=@Variant("), "in the old form");
        check(file.stored("pen/thickness1").toDouble() == 3.5 && file.stored("pen/minWidth1").toDouble() == 1.5, "width");
        check(file.stored("highlighter/autoHighlight").toInt() == 3, "style");
        check(file.stored("eraser/eraserMode").toInt() == 2 && file.stored("eraser/eraserModeVersion").toInt() == 3,
              "eraser");
        check(file.stored("marker/selectedColor").toInt() == 1
                  && file.stored("eraser/partial/selectedSize").toInt() == 2, "what is picked");
        check(!file.content().contains("Count"), "three of each is not worth a count");
    }

    static void anyLength()
    {
        const SettingsFile file;
        ToolChoice choice;
        ToolChoice other;
        tools().addColor(Kit::Pen, Qt::green);
        tools().addColor(Kit::Pen, Qt::cyan);
        tools().addWidth(Kit::Pen, {30, 40});
        choice.pickColor(Kit::Pen, 4);
        choice.pickWidth(Kit::Pen, 3);
        check(choice.color(Kit::Pen) == QColor(Qt::cyan) && choice.width(Kit::Pen) == ToolState::Width{30, 30}, "more");
        tools().load();
        check(tools().colors(Kit::Pen).size() == 5 && choice.color(Kit::Pen) == QColor(Qt::cyan), "kept");
        check(file.stored("pen/color1").isValid() && file.stored("pen/color3").isValid(), "1.x has its three");

        const QColor before = other.color(Kit::Pen);
        tools().removeColor(Kit::Pen, 0);
        check(choice.color(Kit::Pen) == QColor(Qt::cyan) && other.color(Kit::Pen) == before,
              "views keep their color when one before it goes");
        choice.nextColor(Kit::Pen);
        check(choice.colorIndex(Kit::Pen) == 0, "after the last comes the first");
        while (tools().colors(Kit::Pen).size() > 1) {
            tools().removeColor(Kit::Pen, 1);
        }
        tools().removeColor(Kit::Pen, 0);
        check(tools().colors(Kit::Pen).size() == 1, "one always stays");
        tools().load();
        check(tools().colors(Kit::Pen).size() == 1 && !file.stored("pen/color2").isValid(), "nothing left behind");
        check(other.color(Kit::Pen).isValid(), "a view whose color went has one");
        for (int i = 0; i < 2; ++i) {
            tools().addColor(Kit::Pen, Qt::blue);
        }
        check(!file.stored("pen/colorCount").isValid(), "three again, no count");

        tools().addColor(Kit::Marker, Qt::green);
        choice.pickColor(Kit::Marker, 3);
        choice.pickColor(Kit::Highlighter, 2);
        tools().removeColor(Kit::Highlighter, 0);
        check(choice.colorIndex(Kit::Marker) == 2 && choice.colorIndex(Kit::Highlighter) == 1, "both share one list");
    }

    static void favorites()
    {
        const SettingsFile file;
        const QList<FavoriteTool> some = {{Kit::Pen, QColor(1, 2, 3), 2.5, 0.5}, {Kit::Marker, QColor(4, 5, 6), 20, 0}};
        tools().setFavorites(some);
        tools().load();
        check(tools().favorites() == some, "kept");
        const SettingsFile broken("[tools]\nfavorites=\"[{\\\"tool\\\":\\\"spoon\\\"},3\"\n");
        check(tools().favorites().isEmpty(), "damaged ones are ignored");
    }

    static void twoViews()
    {
        const SettingsFile file;
        const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("ToolState"));
        TestCanvas leftWidget;
        DocumentViewport& left = leftWidget.viewport();
        TestCanvas rightWidget;
        DocumentViewport& right = rightWidget.viewport();
        TestCanvas apartWidget;
        DocumentViewport& apart = apartWidget.viewport();
        const QColor plain = apart.penColor();
        for (DocumentViewport* view : {&left, &right}) {
            view->followTools();
            view->setDocument(doc.get());
        }
        left.setCurrentTool(ToolType::Pen);
        right.setCurrentTool(ToolType::Marker);
        left.toolChoice()->pickColor(Kit::Pen, 0);
        right.toolChoice()->pickColor(Kit::Pen, 1);
        right.toolChoice()->pickWidth(Kit::Marker, 2);
        // The page is light, whatever the app is
        const auto seen = [](int pen) { return tools().seen(Kit::Pen, tools().colors(Kit::Pen)[pen], false); };
        check(left.penColor() == seen(0) && right.penColor() == seen(1) && seen(0) != seen(1), "each writes with its own");
        check(left.markerThickness() == 8 && right.markerThickness() == 32, "marker too");

        tools().setColor(Kit::Pen, 0, QColor(9, 9, 9));
        const QColor nine = tools().seen(Kit::Pen, QColor(9, 9, 9), false), eight = tools().seen(Kit::Pen, QColor(8, 8, 8), false);
        check(left.penColor() == nine && right.penColor() == seen(1),
              "a color changed in one is right in both");
        tools().setColor(Kit::Pen, 1, QColor(8, 8, 8));
        check(left.penColor() == nine && right.penColor() == eight, "and the other way");
        tools().setWidth(Kit::Pen, 0, {7, 2});
        check(left.penThickness() == 7 && right.penThickness() == 7 && right.penMinStrokeWidth() == 2, "widths");
        check(left.currentTool() == ToolType::Pen && right.currentTool() == ToolType::Marker, "tools stay");

        tools().setEraserMode(EraserMode::Partial);
        left.toolChoice()->pickWidth(Kit::PartialEraser, 0);
        check(left.eraserMode() == EraserMode::Partial && right.eraserMode() == EraserMode::Partial, "one eraser mode");
        check(left.eraserSize() == 8 && right.eraserSize() == 15, "with the size of that eraser");
        tools().setHighlightOnRelease(false);
        tools().setHighlighterMode(HighlighterMode::Ocr);
        check(!left.highlightOnRelease() && right.highlighterMode() == HighlighterMode::Ocr, "one highlighter");
        check(apart.penColor() == plain && apart.eraserMode() == EraserMode::Normal, "a view that doesn't follow");
    }

    static void newViews()
    {
        const SettingsFile file;
        ToolChoice first;
        first.pickColor(Kit::Pen, 0);
        ToolChoice second;
        check(second.colorIndex(Kit::Pen) == 0, "picked last");
        second.pickColor(Kit::Pen, 1);
        first.makeLast();  // the user goes back to it
        check(ToolChoice().colorIndex(Kit::Pen) == 0, "the view in use counts");
        tools().load();
        check(ToolChoice().colorIndex(Kit::Pen) == 1, "after a restart, the last pick");
    }

    static void nonsense()
    {
        const SettingsFile file("[pen]\nselectedColor=77\nselectedThickness=-5\ncolor1=junk\ncolorCount=-2\n"
                                "[eraser]\neraserMode=9\neraserModeVersion=3\n");
        ToolChoice choice;
        check(choice.color(Kit::Pen).isValid() && choice.width(Kit::Pen).width == 2, "a pen all the same");
        check(tools().eraserMode() == EraserMode::LassoPartial, "eraser");
        choice.pickColor(Kit::Pen, 99);
        choice.pickWidth(Kit::Highlighter, 0);
        choice.nextWidth(Kit::Highlighter);
        choice.nextColor(Kit::WholeEraser);
        tools().setColor(Kit::Pen, 50, Qt::red);
        tools().setColor(Kit::Pen, 0, QColor());
        check(choice.color(Kit::Pen).isValid() && !choice.color(Kit::WholeEraser).isValid(), "ignored");
        check(!ToolState::kitFor(ToolType::Lasso, EraserMode::Normal)
                  && !ToolState::kitFor(ToolType::Eraser, EraserMode::Lasso)
                  && ToolState::kitFor(ToolType::Eraser, EraserMode::Partial) == Kit::PartialEraser, "tools with a kit");
    }
};
