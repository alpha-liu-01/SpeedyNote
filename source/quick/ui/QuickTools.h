#pragma once

// ============================================================================
// QuickTools - `Tools` in QML: what the view in use has in hand
// ============================================================================
// The presets are ToolState's, the same as in the old UI. Tools have the names of their
// icons here: pen, marker, highlighter, eraser, lasso, hand, laser, text, image.
// ============================================================================

#include "../../app/ToolState.h"

#include <QMetaObject>
#include <QObject>
#include <QVariantList>

#include <optional>

class AppState;

class QuickTools final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString tool READ tool NOTIFY changed)
    /// Presets of the tool. Empty: it has none.
    Q_PROPERTY(QVariantList colors READ colors NOTIFY changed)
    Q_PROPERTY(int color READ color NOTIFY changed)      ///< Which one is picked
    Q_PROPERTY(QVariantList widths READ widths NOTIFY changed)
    Q_PROPERTY(int width READ width NOTIFY changed)
    Q_PROPERTY(int eraserMode READ eraserMode WRITE setEraserMode NOTIFY changed)
    /// Text and pictures: something new, or what is there is chosen
    Q_PROPERTY(bool creates READ creates WRITE setCreates NOTIFY changed)

public:
    explicit QuickTools(AppState* app, QObject* parent = nullptr);

    QString tool() const;
    Q_INVOKABLE void pick(const QString& tool);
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
    bool creates() const;
    void setCreates(bool on);

signals:
    void changed();

private:
    std::optional<Kit> kit() const;
    ToolChoice* choice() const;
    void follow();

    AppState* m_app;
    QMetaObject::Connection m_followed;
};
