// ============================================================================
// MacMenuBar - Implementation
// ============================================================================

#include "MacMenuBar.h"

#ifdef Q_OS_MACOS

#include "../app/Actions.h"
#include "../core/ShortcutManager.h"

#include <QAction>
#include <QActionGroup>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QMenu>
#include <QMenuBar>
#include <QUrl>

namespace {

QString tr(const char* text) { return QCoreApplication::translate("MacMenuBar", text); }

/// "-" is a line. What this build doesn't have is left out.
void fill(QMenu* menu, std::initializer_list<const char*> ids)
{
    for (const char* id : ids) {
        if (qstrcmp(id, "-") == 0) {
            menu->addSeparator();
        } else if (ShortcutManager::instance()->hasAction(QLatin1String(id))) {
            menu->addAction(ShortcutManager::instance()->action(QLatin1String(id)));
        }
    }
}

/// One of them has a check mark (Actions::refresh()).
void checkOne(QMenu* menu, std::initializer_list<const char*> ids)
{
    auto* group = new QActionGroup(menu);
    for (const char* id : ids) {
        if (QAction* action = ShortcutManager::instance()->action(QLatin1String(id))) {
            action->setCheckable(true);
            group->addAction(action);
        }
    }
    fill(menu, ids);
}

void open(QMenu* menu, const QString& text, const char* page)
{
    QObject::connect(menu->addAction(text), &QAction::triggered, menu,
                     [page] { QDesktopServices::openUrl(QUrl(QLatin1String(page))); });
}

/// Actions that a window adds later (AppWindow) are not known before it is there.
void fillLater(QMenu* menu, std::initializer_list<const char*> ids)
{
    const QVector<const char*> all(ids);
    QObject::connect(menu, &QMenu::aboutToShow, menu, [menu, all] {
        for (const char* id : all) {
            QAction* action = ShortcutManager::instance()->hasAction(QLatin1String(id))
                ? ShortcutManager::instance()->action(QLatin1String(id)) : nullptr;
            if (action && !menu->actions().contains(action)) {
                menu->addAction(action);
            }
        }
    });
}

} // namespace

void MacMenuBar::create()
{
    static QMenuBar* const bar = new QMenuBar(nullptr);  // without a parent it belongs to all windows
    bar->setNativeMenuBar(true);

    // Its title is the app's name. Hide, Services and Quit are the system's.
    QMenu* app = bar->addMenu(QString());
    QAction* about = app->addAction(tr("About SpeedyNote"));
    about->setMenuRole(QAction::AboutRole);
    QObject::connect(about, &QAction::triggered, app, [] { Actions::instance().run(QStringLiteral("app.about")); });
    ShortcutManager::instance()->action(QStringLiteral("app.settings"))->setMenuRole(QAction::PreferencesRole);
    fill(app, {"app.settings"});

    QMenu* file = bar->addMenu(tr("&File"));
    fill(file, {"file.new_paged", "file.new_edgeless", "-", "file.open_pdf", "file.open_notebook", "-",
                "file.save", "file.save_as", "file.history", "-", "file.export_pdf", "file.export", "-",
                "file.close_tab"});
    fillLater(file, {"document.pdfs"});

    // Nobody does "edit.redo_alt" and "zoom.in_alt" from a menu: they are other keys for the same.
    fill(bar->addMenu(tr("&Edit")),
         {"edit.undo", "edit.redo", "-", "edit.cut", "edit.copy", "edit.paste", "edit.delete", "-",
          "app.find", "app.find_next", "app.find_prev"});

    // Some are only for pages or only for a canvas. ShortcutManager turns off the others.
    QMenu* view = bar->addMenu(tr("&View"));
    fill(view, {"zoom.in", "zoom.out", "zoom.fit", "zoom.100", "zoom.fit_width", "-",
                "navigation.prev_page", "navigation.next_page", "navigation.first_page", "navigation.last_page",
                "navigation.go_to_page", "-", "edgeless.home", "edgeless.go_back", "-",
                "navigation.launcher", "view.left_sidebar", "view.auto_layout",
                "view.two_pages", "view.cover_alone", "view.layout_sideways", "view.layout_single",
                "view.right_to_left", "-", "view.split_right", "view.merge_panes", "view.focus_left_pane",
                "view.focus_right_pane", "-", "view.fullscreen"});
#ifdef SPEEDYNOTE_DEBUG
    fill(view, {"-", "view.debug_overlay"});
#endif

    fill(bar->addMenu(tr("&Document")), {"document.add_page", "document.insert_page", "document.delete_page"});

    // "tool.pan" is held, which a menu can't do.
    QMenu* tools = bar->addMenu(tr("&Tools"));
    fill(tools, {"tool.pen", "tool.marker", "tool.highlighter", "tool.eraser", "tool.lasso",
                 "tool.object_select", "tool.laser", "-"});
    fill(tools->addMenu(tr("Highlighter Style")),
         {"highlighter.style_none", "highlighter.style_cover", "highlighter.style_underline",
          "highlighter.style_dotted", "-", "highlighter.toggle_source"});
    QMenu* modes = tools->addMenu(tr("Object Mode"));
    checkOne(modes, {"object.mode_image", "object.mode_link", "object.mode_text"});
    modes->addSeparator();
    checkOne(modes, {"object.mode_create", "object.mode_select"});
    fill(tools->addMenu(tr("Object")),
         {"object.bring_front", "object.bring_forward", "object.send_backward", "object.send_back", "-",
          "object.affinity_up", "object.affinity_down", "object.affinity_background"});
    fill(tools->addMenu(tr("Layers")),
         {"layer.new", "layer.toggle_visibility", "layer.select_all", "layer.select_top",
          "layer.select_bottom", "layer.merge"});
    fill(tools->addMenu(tr("Links")), {"link.slot_1", "link.slot_2", "link.slot_3"});

    QMenu* ocr = bar->addMenu(tr("&OCR"));
    fill(ocr, {"ocr.scan_page", "ocr.scan_all", "ocr.auto_ocr", "-", "ocr.show_text", "ocr.snap_grid", "-"});
    fillLater(ocr, {"ocr.lock_all"});

    // The system adds what windows can do, and the windows.
    fill(bar->addMenu(tr("&Window")), {"-", "navigation.next_tab", "navigation.prev_tab"});

    QMenu* help = bar->addMenu(tr("&Help"));
    fill(help, {"app.keyboard_shortcuts", "-"});
    open(help, tr("Visit GitHub"), "https://github.com/alpha-liu-01/SpeedyNote");
    open(help, tr("Report a Bug..."), "https://github.com/alpha-liu-01/SpeedyNote/issues/new");
}

#endif // Q_OS_MACOS
