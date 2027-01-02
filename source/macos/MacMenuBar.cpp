// ============================================================================
// MacMenuBar - Implementation
// ============================================================================

#include "MacMenuBar.h"

#ifdef Q_OS_MACOS

#include "../app/Actions.h"
#include "../core/ShortcutManager.h"

#include <QAction>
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
            QAction* action = ShortcutManager::instance()->action(QLatin1String(id));
            if (action->menuRole() == QAction::TextHeuristicRole) {
                action->setMenuRole(QAction::NoRole);  // or Qt puts some below the app's name, for their words
            }
            menu->addAction(action);
        }
    }
}

void open(QMenu* menu, const QString& text, const char* page)
{
    QObject::connect(menu->addAction(text), &QAction::triggered, menu,
                     [page] { QDesktopServices::openUrl(QUrl(QLatin1String(page))); });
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

    fill(bar->addMenu(tr("&File")),
         {"file.new_paged", "file.new_edgeless", "file.new_folder", "-", "file.open_pdf", "file.open_notebook", "-",
          "file.save", "file.save_as", "file.history", "-", "file.rename", "file.move", "file.marks", "file.duplicate",
          "file.delete", "-", "file.export_pdf", "file.export", "-", "document.settings", "document.pdfs", "-", "file.close_tab"});

    // Nobody does "edit.redo_alt" and "zoom.in_alt" from a menu: they are other keys for the same.
    fill(bar->addMenu(tr("&Edit")),
         {"edit.undo", "edit.redo", "-", "edit.cut", "edit.copy", "edit.paste", "text.paste_plain", "edit.delete",
          "edit.select_all", "edit.deselect", "-", "app.find", "app.find_next", "app.find_prev"});

    // Some are only for pages or only for a canvas. ShortcutManager turns off the others.
    QMenu* view = bar->addMenu(tr("&View"));
    fill(view, {"navigation.launcher", "view.left_sidebar", "view.overview", "view.layers", "view.pens_at_edge", "-",
                "zoom.in", "zoom.out", "zoom.fit", "zoom.100", "zoom.fit_width", "-"});
    fill(view->addMenu(tr("Page Layout")),
         {"view.auto_layout", "view.layout_single", "view.two_pages", "view.cover_alone", "view.layout_sideways",
          "view.right_to_left", "-", "view.page_layout"});
    fill(view->addMenu(tr("Two Sides")),
         {"view.split_right", "view.open_twice", "view.turn_panes", "view.merge_panes", "-", "view.focus_left_pane",
          "view.focus_right_pane"});
    fill(view, {"-", "view.fullscreen"});
#ifdef SPEEDYNOTE_DEBUG
    fill(view, {"-", "view.debug_overlay"});
#endif

    fill(bar->addMenu(tr("&Go")),
         {"navigation.back", "-", "navigation.prev_page", "navigation.next_page", "navigation.first_page",
          "navigation.last_page", "navigation.go_to_page", "-", "edgeless.home", "edgeless.go_back"});

    fill(bar->addMenu(tr("&Insert")),
         {"document.add_page", "document.insert_page", "document.pages_from_pdf", "-", "object.mode_text",
          "object.mode_image", "annotation.note", "text.formula"});

    // For the text that is being written
    QMenu* format = bar->addMenu(tr("F&ormat"));
    fill(format, {"text.bold", "text.italic", "text.underline", "text.strike", "-", "text.larger", "text.smaller", "-",
                  "text.no_heading", "text.heading_1", "text.heading_2", "text.heading_3", "-", "text.points",
                  "text.numbers", "text.boxes", "text.deeper", "text.less_deep", "-", "text.left", "text.center",
                  "text.right", "-", "text.plain"});

    fill(bar->addMenu(tr("&Pages")),
         {"document.duplicate_page", "document.move_pages", "document.copy_pages", "document.choose_pages",
          "document.delete_page", "-", "document.bookmark"});

    // "tool.pan" is held, which a menu can't do.
    QMenu* tools = bar->addMenu(tr("&Tools"));
    fill(tools, {"tool.pen", "tool.marker", "tool.highlighter", "tool.eraser", "tool.lasso", "tool.laser",
                 "tool.straight", "-"});
    fill(tools->addMenu(tr("Highlighter Style")),
         {"highlighter.style_none", "highlighter.style_cover", "highlighter.style_underline",
          "highlighter.style_dotted"});
    fill(tools->addMenu(tr("Annotation")),
         {"annotation.highlight", "annotation.open", "annotation.adjust", "-", "link.slot_1", "link.slot_2", "link.slot_3"});
    fill(tools->addMenu(tr("Object")),
         {"object.edit_text", "object.keep_shape", "-", "object.bring_front", "object.bring_forward", "object.send_backward",
          "object.send_back", "-", "object.affinity_up", "object.affinity_down", "object.affinity_background"});
    fill(tools->addMenu(tr("Layers")),
         {"layer.new", "layer.toggle_visibility", "layer.select_all", "layer.select_top",
          "layer.select_bottom", "layer.merge"});
    fill(tools->addMenu(tr("Handwriting")),
         {"ocr.show_sheet", "-", "ocr.scan_page", "ocr.scan_all", "ocr.auto_ocr", "-", "ocr.thorough_page", "ocr.thorough_all", "-", "ink.correct", "-", "ink.tidy_page", "ink.text_page", "ink.back_page", "-", "ink.tidy_all", "ink.text_all", "ink.back_all"});

    // The system adds what windows can do, and the windows.
    fill(bar->addMenu(tr("&Window")), {"-", "navigation.next_tab", "navigation.prev_tab"});

    QMenu* help = bar->addMenu(tr("&Help"));
    fill(help, {"app.keyboard_shortcuts", "-"});
    open(help, tr("Visit GitHub"), "https://github.com/alpha-liu-01/SpeedyNote");
    open(help, tr("Report a Bug..."), "https://github.com/alpha-liu-01/SpeedyNote/issues/new");
}

#endif // Q_OS_MACOS
