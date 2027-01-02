#pragma once

// ============================================================================
// OwnFilesTests - fonts and styles that somebody adds
// ============================================================================
// Run with: speedynote --test-own-files (debug-output builds)
// ============================================================================

#include "OwnFiles.h"
#include "SettingsTests.h"
#include "../objects/TextBoxObject.h"
#include "../platform/PlatformServices.h"
#include "../text/HandFonts.h"
#include "../theme/Style.h"

#include <QDir>
#include <QFontDatabase>
#include <QPainter>

#include <miniz.h>

#include <random>

class OwnFilesTests : private AppTests
{
public:
    static bool runAllTests()
    {
        return run({
            {"a font", font},
            {"a style", style},
            {"zips", zips},
            {"names in zips", names},
            {"what is neither", strange},
            {"broken zips", broken},
            {"taken away again", removed},
            {"text that waits for its font", waiting},
        });
    }

    /// Ours under another name, which has to be as long
    static QByteArray fontCalled(const char* name)
    {
        QFile file(QStringLiteral(":/fonts/Caveat.ttf"));
        QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        const auto wide = [](const char* text) {  // names in it are in UTF-16
            QByteArray all;
            for (; *text; ++text) {
                all.append('\0').append(*text);
            }
            return all;
        };
        return data.replace(wide("Caveat"), wide(name));
    }

    static QByteArray zip(const QVector<QPair<QByteArray, QByteArray>>& files)
    {
        mz_zip_archive zip;
        memset(&zip, 0, sizeof(zip));
        mz_zip_writer_init_heap(&zip, 0, 0);
        for (const auto& file : files) {
            mz_zip_writer_add_mem(&zip, file.first.constData(), file.second.constData(), size_t(file.second.size()), MZ_BEST_SPEED);
        }
        void* data = nullptr;
        size_t size = 0;
        mz_zip_writer_finalize_heap_archive(&zip, &data, &size);
        const QByteArray all(static_cast<const char*>(data), qsizetype(size));
        mz_free(data);
        mz_zip_writer_end(&zip);
        return all;
    }

    /// The app's folders, as long as it lives, and no bin: that would be the one of whoever runs the tests
    struct Place : PlatformServices {
        QTemporaryDir data, from;
        Place()
        {
            Style::setUserFolder(data.filePath(QStringLiteral("styles")));
            HandFonts::setUserFolder(data.filePath(QStringLiteral("fonts")));
            replace(this);
        }
        ~Place() override
        {
            replace(nullptr);
            Style::setUserFolder(QString());
            HandFonts::setUserFolder(QString());
        }
        bool recycle(const QString&) override { return false; }
        QString put(const QString& name, const QByteArray& content) const
        {
            const QString path = from.filePath(name);
            QDir().mkpath(QFileInfo(path).path());
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size() ? path : QString();
        }
        OwnFiles::Taken take(const QString& name, const QByteArray& content) const { return OwnFiles::take({put(name, content)}); }
        QStringList in(const char* folder) const { return QDir(data.filePath(QLatin1String(folder))).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name); }
        QStringList all() const { return QDir(data.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name); }
    };

private:
    static QString s(const char* text) { return QString::fromUtf8(text); }

    static void font()
    {
        Place place;
        const int before = HandFonts::changes();
        OwnFiles::Taken taken = place.take(s("Kaveet.ttf"), fontCalled("Kaveet"));
        check(taken.fonts == QStringList{s("Kaveet")} && taken.problems.isEmpty(), "it is taken");
        check(QFontDatabase::hasFamily(s("Kaveet")) && HandFonts::own() == QStringList{s("Kaveet")} && HandFonts::changes() != before, "and there at once");
        check(QFileInfo::exists(place.from.filePath(s("Kaveet.ttf"))), "the user's file stays");
        place.take(s("Kaveet.ttf"), fontCalled("Kaveet"));
        check(place.in("fonts") == QStringList{s("Kaveet.ttf")} && HandFonts::own().size() == 1, "the same again is there once");
        place.take(s("Kaveet.ttf"), fontCalled("Kabeet"));
        check(place.in("fonts").size() == 2 && HandFonts::own() == QStringList{s("Kabeet"), s("Kaveet")}, "another one with this file name doesn't take its place");
        place.take(s("Kaveet.ttf"), fontCalled("Kaveet"));
        check(place.in("fonts").size() == 2, "each keeps its own");
        HandFonts::setUserFolder(place.data.filePath(s("fonts")));
        check(HandFonts::own().size() == 2, "they are there after the next start");
        check(place.all() == QStringList{s("fonts")}, "nothing else is left");
    }

    static void style()
    {
        Place place;
        OwnFiles::Taken taken = place.take(s("style.json"), R"({"format": 1, "name": "Night Sea", "basedOn": "material", "corners": {"tray": 3}})");
        check(taken.styles == QStringList{s("night-sea")} && taken.problems.isEmpty(), "a style.json alone is called as it says");
        check(Style::available().contains(s("night-sea")) && Style::load(s("night-sea")).corner(Style::Corner::Tray) == 3, "it can be used");
        place.take(s("style(1).json"), R"({"name": "Night Sea", "corners": {"tray": 5}})");
        check(place.in("styles").size() == 1 && Style::load(s("night-sea")).corner(Style::Corner::Tray) == 5, "a newer one takes its place");
        taken = place.take(s("winui.json"), R"({"name": "Mine", "basedOn": "winui"})");
        check(taken.styles == QStringList{s("my-winui")} && Style::load(s("my-winui")).name() == s("Mine"), "none of ours is replaced");
        taken = place.take(s("night-sea.json"), R"({"name": "Another", "font": ["Serif"]})");
        check(taken.styles == QStringList{s("night-sea-2")} && Style::load(s("night-sea")).name() == s("Night Sea"), "nor one that is called alike");
        taken = place.take(s("夜.json"), R"({"name": "夜", "basedOn": "plasma"})");
        check(taken.styles.size() == 1 && Style::isName(taken.styles.value(0)) && Style::load(taken.styles.value(0)).name() == s("夜"), "one with a Chinese name");
        check(place.all() == QStringList{s("styles")}, "nothing else is left");
    }

    static void zips()
    {
        const QByteArray json = R"({"name": "Paper", "basedOn": "adwaita"})", icon = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path d="M0 0h9v9z"/></svg>)";
        {
            Place place;
            const OwnFiles::Taken taken = place.take(s("download.zip"), zip({{"Paper Look/style.json", json}, {"Paper Look/icons/pen.svg", icon}, {"Paper Look/icons/pen-on.svg", icon},
                {"Paper Look/icons/run.sh", "no"}, {"Paper Look/readme.txt", "Hello"}, {"__MACOSX/Paper Look/._style.json", "junk"}, {"Paper Look/fonts/K.ttf", fontCalled("Kaveet")}}));
            check(taken.styles == QStringList{s("paper-look")} && taken.fonts == QStringList{s("Kaveet")} && taken.problems.isEmpty(), "a style with its icons and a font");
            check(QDir(place.data.filePath(s("styles/paper-look/icons"))).entryList(QDir::Files, QDir::Name) == QStringList{s("pen-on.svg"), s("pen.svg")}, "icons, and nothing else");
            check(Style::load(s("paper-look")).iconFile(s("pen"), false).startsWith(place.data.path()), "they are used");
        }
        {
            Place place;
            const OwnFiles::Taken taken = place.take(s("Paper (2).zip"), zip({{"style.json", json}}));
            check(taken.styles == QStringList{s("paper")}, "without a folder it is called like the zip");
        }
        {
            Place place;
            const OwnFiles::Taken taken = place.take(s("Kaveet.zip"), zip({{"OFL.txt", "free"}, {"Kaveet-VariableFont_wght.ttf", fontCalled("Kaveet")},
                {"static/Kaveet-Regular.ttf", fontCalled("Kaveet")}, {"static/Kaveet-Bold.ttf", fontCalled("Kaveet")}}));
            check(taken.fonts.size() == 1 && place.in("fonts") == QStringList{s("Kaveet-VariableFont_wght.ttf")}, "of the same font in two forms, only one");
        }
        {
            Place place;
            const OwnFiles::Taken taken = place.take(s("two.zip"), zip({{"a/Regular.ttf", fontCalled("Kaveet")}, {"b/Regular.ttf", fontCalled("Kabeet")}}));
            check(taken.fonts.size() == 2 && HandFonts::own().size() == 2, "two files with the same name");
            const QVector<OwnFiles::Thing> all = OwnFiles::all();
            check(all.size() == 2 && !all[0].isStyle && all[0].name == s("Kabeet"), "a list of them");
        }
    }

    static void names()
    {
        Place place;
        const QByteArray json = R"({"basedOn": "adwaita"})";
        const OwnFiles::Taken taken = place.take(s("x.zip"), zip({{"../../up/style.json", json}, {"..\\down\\style.json", json}, {"../style.json", json},
            {"../../../evil.ttf", fontCalled("Kaveet")}, {"a/style.json", json}, {"a/icons/../../out.svg", "x"}, {"a/icons/../style.svg", "x"}, {"a/icons/sub/in.svg", "x"}}));
        check(place.all() == QStringList({s("fonts"), s("styles")}), "nothing gets out of the folders");
        for (const QString& id : place.in("styles")) {
            check(Style::isName(id), "a folder that may be called so");
        }
        check(place.in("fonts").size() == 1 && QDir(place.data.filePath(s("styles/a/icons"))).isEmpty() && !taken.styles.isEmpty(), "and the rest is taken");
        check(QDir(place.from.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot) == QStringList{s("x.zip")}, "nor beside the zip");
    }

    static void strange()
    {
        Place place;
        for (const auto& [name, content] : QVector<QPair<const char*, QByteArray>>{{"notes.txt", "Hello"}, {"empty.ttf", {}}, {"words.otf", "This is no font"}, {"half.ttf", fontCalled("Kaveet").left(9000)},
                 {"list.json", "[1, 2]"}, {"broken.json", "{\"colors\": "}, {"package.json", "{\"name\": \"left-pad\", \"version\": \"1\"}"}, {"large.json", "{\"colors\": {}, \"x\": \"" + QByteArray(300000, 'x') + "\"}"},
                 {"no.zip", "PK but not really"}, {"empty.zip", zip({})}, {"other.zip", zip({{"a.txt", "a"}})}}) {
            const OwnFiles::Taken taken = place.take(s(name), content);
            check(taken.problems.size() == 1 && taken.fonts.isEmpty() && taken.styles.isEmpty(), name);
        }
        check(OwnFiles::take({place.from.filePath(s("gone.ttf"))}).problems.size() == 1 && OwnFiles::take({place.from.filePath(s("film.mp4"))}).problems.size() == 1, "files that aren't there");
        check(OwnFiles::all().isEmpty() && place.in("fonts").isEmpty() && place.in("styles").isEmpty(), "nothing of it stays");
        const OwnFiles::Taken taken = OwnFiles::take({place.put(s("a.ttf"), "no"), place.put(s("b.ttf"), fontCalled("Kaveet"))});
        check(taken.problems.size() == 1 && taken.fonts.size() == 1, "a good one beside a bad one");
    }

    static void broken()
    {
        Place place;
        const QByteArray good = zip({{"a/style.json", R"({"name": "A", "basedOn": "winui"})"}, {"a/icons/pen.svg", "<svg/>"}, {"b.ttf", fontCalled("Kaveet")}});
        std::mt19937 random(11);
        for (int i = 0; i < 60; ++i) {
            QByteArray bad = i % 3 == 0 ? good.left(qsizetype(random() % quint32(good.size()))) : good;
            for (int k = 0; k < 40 && !bad.isEmpty(); ++k) {
                const qsizetype last = i % 3 == 1 ? std::min<qsizetype>(400, bad.size()) : bad.size();  // its list of files is at the end
                bad[bad.size() - 1 - qsizetype(random() % quint32(last))] = char(random());
            }
            place.take(s("bad.zip"), bad);
        }
        for (const QString& folder : place.all()) {
            check(folder == s("fonts") || folder == s("styles"), "nothing else is left");
        }
        check(place.take(s("good.zip"), good).problems.isEmpty(), "a good one afterwards");
    }

    static void removed()
    {
        SettingsFile settings;
        Place place;
        place.take(s("all.zip"), zip({{"sea/style.json", R"({"name": "Sea", "basedOn": "winui"})"}, {"Kaveet-Regular.ttf", fontCalled("Kaveet")}, {"Kaveet-Bold.ttf", fontCalled("Kaveet")}, {"Kabeet.ttf", fontCalled("Kabeet")}}));
        QVector<OwnFiles::Thing> all = OwnFiles::all();
        check(all.size() == 3 && all[0].isStyle && all[0].name == s("Sea") && all[2].name == s("Kaveet") && all[2].files.size() == 2, "files of one family are one thing");
        if (all.size() != 3) {
            return;
        }
        Settings::set(Option::style, "sea");
        Settings::set(Option::handFont, "Kaveet");
        Settings::set(Option::textFont, "Kabeet");
        check(OwnFiles::remove(all[2]) && place.in("fonts") == QStringList{s("Kabeet.ttf")} && !QFontDatabase::hasFamily(s("Kaveet")), "a font with all its files");
        check(!Settings::has(Option::handFont) && Settings::get(Option::textFont) == s("Kabeet"), "and where it was chosen");
        check(OwnFiles::remove(all[0]) && place.in("styles").isEmpty() && !Settings::has(Option::style), "a style");
#ifndef Q_OS_WIN
        // Somebody who makes a style may have a link there
        QDir(place.from.path()).mkpath(s("work"));
        place.put(s("work/style.json"), R"({"name": "Work", "basedOn": "winui"})");
        QFile::link(place.from.filePath(s("work")), place.data.filePath(s("styles/work")));
        all = OwnFiles::all();
        check(all.size() == 2 && OwnFiles::remove(all[0]) && place.in("styles").isEmpty() && QFileInfo::exists(place.from.filePath(s("work/style.json"))), "of a link only the link");
#endif
    }

    static void waiting()
    {
        Place place;
        TextBoxObject box;
        box.textLayoutVersion = TextBoxObject::CURRENT_TEXT_LAYOUT_VERSION;
        box.fontFamily = s("Kaveet");
        box.fontSize = 30;
        box.size = QSizeF(300, 60);
        box.setText(s("Hello, waves"));
        const auto picture = [&box] {
            QImage image(300, 80, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            box.render(painter, 1);
            return image;
        };
        const QImage before = picture();
        const size_t key = box.pictureKey();
        check(picture() == before && box.pictureKey() == key, "the same as long as nothing changes");
        place.take(s("Kaveet.ttf"), fontCalled("Kaveet"));
        check(box.pictureKey() != key && picture() != before, "drawn again once the font is there");
        OwnFiles::remove(OwnFiles::all().value(0));
        check(picture() == before, "and when it is gone");
    }
};
