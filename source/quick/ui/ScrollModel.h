#pragma once

// ============================================================================
// ScrollModel - `App.panes[n].scroll` in QML: where the view is among the pages (beta1 3.3)
// ============================================================================
// For one pane. While the other one is in use with another notebook, marks stay as they were.
//
// Two bars: along the pages, which go down or sideways, and across them. On the first one
// there are marks: matches of the search, bookmarks, notes and links; and a band for each
// PDF if there are several.
//
// Moving the pages only moves two numbers. The marks are made anew when something they
// show has changed, and those that would be on top of each other become one, so there
// are never more than fit.
// ============================================================================

#include <QObject>
#include <QTimer>
#include <QVariantList>

class AppState;
class FindModel;
class PagesModel;

class ScrollModel final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool down READ isDown NOTIFY downChanged)       ///< The pages follow each other downwards
    Q_PROPERTY(qreal along READ along NOTIFY moved)           ///< 0 to 1
    Q_PROPERTY(qreal across READ across NOTIFY moved)
    Q_PROPERTY(qreal alongPart READ alongPart NOTIFY moved)   ///< How much of all can be seen
    Q_PROPERTY(qreal acrossPart READ acrossPart NOTIFY moved)
    /// `at` (0 to 1), `kind` ("match", "bookmark", "note", "link"), `now` (the match gone to)
    Q_PROPERTY(QVariantList marks READ marks NOTIFY marksChanged)
    /// `from`, `to`, `slot` (its colour, see Headings.colorOf)
    Q_PROPERTY(QVariantList bands READ bands NOTIFY marksChanged)
    /// Always there. Otherwise only while something moves.
    Q_PROPERTY(bool stays READ stays NOTIFY staysChanged)
    /// In pixels, from QML
    Q_PROPERTY(qreal length READ length WRITE setLength NOTIFY lengthChanged)

public:
    ScrollModel(AppState* app, PagesModel* pages, FindModel* find, QObject* parent);

    bool isDown() const { return m_down; }
    qreal along() const { return m_along; }
    qreal across() const { return m_across; }
    qreal alongPart() const { return m_alongPart; }
    qreal acrossPart() const { return m_acrossPart; }
    QVariantList marks() const { return m_shown; }
    QVariantList bands() const { return m_bands; }
    static bool stays();
    qreal length() const { return m_length; }
    void setLength(qreal length);

    Q_INVOKABLE void goAlong(qreal at);
    Q_INVOKABLE void goAcross(qreal at);
    /// Tapped beside the handle: to a mark if there is one within @p reach, else one screen on.
    Q_INVOKABLE void tapped(qreal at, qreal reach);

signals:
    void moved();
    void downChanged();
    void marksChanged();
    void staysChanged();
    void lengthChanged();

private:
    friend class NotebookPageTests;
    struct Mark {
        qreal at = 0.0;
        int kind = 0;   ///< The lowest wins
        int page = -1;
        qreal y = 0.0;  ///< Of a match
        int match = -1;
        bool now = false;
    };
    void look();
    void collect();
    void show();

    AppState* m_app;
    PagesModel* m_pages;
    FindModel* m_find;
    bool m_down = true;
    qreal m_along = 0.0, m_across = 0.0, m_alongPart = 1.0, m_acrossPart = 1.0;
    QList<Mark> m_marks;   ///< All, by place
    QList<Mark> m_merged;  ///< Those that are shown
    QVariantList m_shown;
    QVariantList m_bands;
    qreal m_length = 0.0;
    QTimer m_soon;
};
