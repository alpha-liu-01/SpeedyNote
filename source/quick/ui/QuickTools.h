#pragma once

// ============================================================================
// QuickTools - `Tools` in QML: what the view in use has in hand
// ============================================================================
// The presets are ToolState's, the same as in the old UI. Tools have the names of their
// icons here: pen, marker, highlighter, eraser, lasso, hand, laser, text, image.
//
// Finished pens (ToolState::favorites) stand at the edge in one layout and come first
// under the pen in the other. It is one list.
// ============================================================================

#include "../../app/ToolState.h"

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantList>

#include <optional>

class AppState;
class DocumentViewport;

class QuickTools final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString tool READ tool NOTIFY changed)
    /// The page in view looks dark. All colours here are as they look on it.
    Q_PROPERTY(bool dark READ onDark NOTIFY changed)
    /// Presets of the tool. Empty: it has none.
    Q_PROPERTY(QVariantList colors READ colors NOTIFY changed)
    Q_PROPERTY(int color READ color NOTIFY changed)      ///< Which one is picked
    Q_PROPERTY(QVariantList widths READ widths NOTIFY changed)
    Q_PROPERTY(int width READ width NOTIFY changed)
    Q_PROPERTY(int eraserMode READ eraserMode WRITE setEraserMode NOTIFY changed)
    /// What pen and marker pull open instead of writing: line, arrow, rectangle, ellipse,
    /// triangle or polygon. Empty: they write.
    Q_PROPERTY(QString shape READ shape WRITE setShape NOTIFY changed)
    /// What the highlighter leaves on text: 1 colour, 2 line, 3 dots, 0 nothing, it only selects
    Q_PROPERTY(int highlight READ highlight WRITE setHighlight NOTIFY changed)

    /// The finished pens: maps with tool ("pen" or "marker"), color and width
    Q_PROPERTY(QVariantList pens READ pens NOTIFY pensChanged)
    /// Which one is in the hand, or -1
    Q_PROPERTY(int pen READ pen NOTIFY changed)

    /// What is in the tray, in the user's order, and what could be
    Q_PROPERTY(QStringList tray READ tray WRITE setTray NOTIFY trayChanged)
    Q_PROPERTY(QStringList notInTray READ notInTray NOTIFY trayChanged)

public:
    explicit QuickTools(AppState* app, QObject* parent = nullptr);

    QString tool() const;
    bool onDark() const;
    Q_INVOKABLE void pick(const QString& tool);
    /// How @p color is stored if that is another one: where a light page is shown dark.
    /// Invalid: it is stored as it is seen.
    Q_INVOKABLE QColor onPaper(const QColor& color) const;
    /// What a tool would draw with, for the line below its icon. Invalid if it has no colour.
    Q_INVOKABLE QColor colorOf(const QString& tool) const;
    /// Limits for its widths: smallest, largest.
    Q_INVOKABLE QVariantList limits() const;

    QVariantList colors() const;
    int color() const;
    Q_INVOKABLE void pickColor(int index);
    Q_INVOKABLE void setColor(int index, const QColor& color);
    Q_INVOKABLE void addColor(const QColor& color);
    Q_INVOKABLE void removeColor(int index);

    QVariantList widths() const;
    int width() const;
    Q_INVOKABLE void pickWidth(int index);
    Q_INVOKABLE void setWidth(int index, qreal width);
    Q_INVOKABLE void addWidth(qreal width);
    Q_INVOKABLE void removeWidth(int index);

    int eraserMode() const;
    void setEraserMode(int mode);

    /// What was copied last, whatever tool is in hand
    void paste();
    /// The system's clipboard has a picture.
    bool canPastePicture() const { return m_hasPicture; }
    QString shape() const;
    bool isStraight() const { return shape() == QLatin1String("line"); }
    void setShape(const QString& name);
    void setStraight(bool on) { setShape(on ? QStringLiteral("line") : QString()); }
    int highlight() const;
    void setHighlight(int style);

    static constexpr int kMostPens = 12;
    QVariantList pens() const;
    int pen() const;
    Q_INVOKABLE void pickPen(int index);
    /// @p what: "tool", "color" or "width". Another tool gets a width that suits it.
    Q_INVOKABLE void changePen(int index, const QString& what, const QVariant& value);
    /// Like the one in the hand
    Q_INVOKABLE void addPen();
    /// Widths to offer for one of these tools
    Q_INVOKABLE QVariantList widthsFor(const QString& tool) const;
    /// Where only finished pens can be seen: one of them instead of a pen or marker that is none.
    void takeUpPen();
    /// The other pane is in use now: the tools in the tray are the ones it has, too.
    void carry(DocumentViewport* from, DocumentViewport* to);

    QStringList tray() const;
    void setTray(const QStringList& tools);
    QStringList notInTray() const;
    /// These can't be taken out of the tray.
    Q_INVOKABLE static bool staysInTray(const QString& tool);
    Q_INVOKABLE void resetTray();

signals:
    void changed();
    void pensChanged();
    void trayChanged();

private:
    std::optional<Kit> kit() const;
    QColor seen(Kit kit, const QColor& color) const { return ToolState::instance().seen(kit, color, onDark()); }
    ToolChoice* choice() const;
    void follow();
    /// Something is selected that another tool is for. It is taken for as long as that lasts.
    void followSelection();
    void lookAtClipboard();
    void take(ToolType tool);

    AppState* m_app;
    std::optional<ToolType> m_back;   ///< The one before take()
    QPointer<DocumentViewport> m_backIn;
    bool m_taking = false;
    bool m_dark = false;              ///< onDark() when it was last told
    enum class Copied { Strokes, Objects, Picture };
    Copied m_copied = Copied::Strokes;
    bool m_hasPicture = false;
    QMetaObject::Connection m_followed;
    QVariantList m_pens;
};
