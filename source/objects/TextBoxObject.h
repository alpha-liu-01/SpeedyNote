#pragma once

#include "InsertedObject.h"
#include "../text/StyledText.h"
#include <QColor>
#include <QFont>
#include <QVector>
#include <memory>

class QTextDocument;

struct TextBoxState {
    QString text;
    StyledText styled;
    QString fontFamily;
    qreal fontSize = 0.0;
    QColor fontColor;
    QColor backgroundColor;
    TextAlignment alignment = TextAlignment::Left;
    bool showBorder = true;
    int textLayoutVersion = 0;
    qreal lineStep = 0.0;
    QPointF position;
    QSizeF size;
    qreal rotation = 0.0;
};

struct TextBoxLayoutInput {
    QString text;
    StyledText styled;
    QString fontFamily;
    qreal fontSize = 0.0;
    QColor fontColor;
    TextAlignment alignment = TextAlignment::Left;
    QSizeF objectSize;
    int textLayoutVersion = 0;
    qreal lineStep = 0.0;
    bool userTextBox = true;
    qreal legacyZoom = 1.0;
    int fonts = 0;  ///< HandFonts::changes()
};

/**
 * A caller-thread-owned text layout. PdfSearchEngine deliberately builds one
 * of these locally instead of touching the viewport's cached QTextDocument.
 */
struct TextBoxLayoutResult {
    TextBoxLayoutResult();
    ~TextBoxLayoutResult();

    std::unique_ptr<QTextDocument> document;
    QRectF contentRect;
    QColor textColor;            ///< Of text that has none of its own
    QFont plainFont;
    Qt::Alignment plainAlignment = Qt::AlignLeft;
    qreal renderScale = 1.0;
    qreal normalizedHeight = 0.0;
    bool versioned = false;
    bool markdownDocument = false;
    bool legacySingleLine = false;

    QVector<QRectF> findTextRects(const QString& query,
                                  bool caseSensitive,
                                  bool wholeWord) const;
    QString anchorAtObjectPoint(const QPointF& objectPoint) const;
    /// The document, in its own coordinates.
    void draw(QPainter& painter, const QRectF& clip) const;
};

class TextBoxObject : public InsertedObject {
public:
    static constexpr int CURRENT_TEXT_LAYOUT_VERSION = 1;
    static constexpr qreal DEFAULT_BASE_FONT_SIZE = 16.0;
    static constexpr qreal DEFAULT_CREATION_WIDTH = 220.0;
    static constexpr qreal MINIMUM_WIDTH = 40.0;
    static constexpr qreal CONTENT_PADDING = 6.0;
    static constexpr qreal LEGACY_SCREEN_PADDING = 2.0;

    QString text;             ///< Markdown
    /// The same content with all of its look. Null: the box only has `text`. Who changes one
    /// of them changes both: setText(), setStyled().
    StyledText styled;
    QString fontFamily;
    /// Base size in document units. Version-1 boxes always carry a real value;
    /// only legacy (version 0) boxes use 0 to mean "fit to the rectangle".
    qreal fontSize = 0.0;
    QColor fontColor = QColor(60, 60, 60);
    QColor backgroundColor = QColor(255, 255, 255, 160);
    TextAlignment alignment = TextAlignment::Left;
    bool showBorder = true;
    int textLayoutVersion = 0; ///< 0/missing = legacy rectangle-driven layout
    /// Its text stands on the lines of the paper, which are that far apart (beta1 4.11): if the
    /// upper edge is on one of them, so are all base lines. 0: lines as high as the font wants.
    qreal lineStep = 0.0;
    /// The handwriting it was made of, see InkRemake. Empty: it was typed
    QJsonObject ink;

    TextBoxObject() = default;
    ~TextBoxObject() override;

    /**
     * @brief Backdrop for a text box created under the given theme.
     *
     * Pages themselves are created dark in dark mode, so a fixed paper-white
     * fill would sit on the page as a bright slab. OCR text objects draw the
     * same kind of backdrop and share this so both stay in step.
     */
    static QColor defaultBackgroundColor(bool darkMode);

    void setText(const QString& markdown);
    void setStyled(const StyledText& content);
    TextBase textBase() const;
    /// Its content as styled text. Null if there is something in it that would be lost.
    StyledText asStyled() const;
    /// For other apps: no signs of Markdown, if it is known what they mean.
    QString plainText() const;
    /// A text box that shows nothing at all: one was about to write there, and the app was ended.
    static bool isNothing(const InsertedObject& object);

    void render(QPainter& painter, qreal zoom) const override;
    void renderWithTextSuppressed(QPainter& painter, qreal zoom) const;
    QString type() const override { return QStringLiteral("textbox"); }
    size_t pictureKey() const override;
    QRectF pictureBounds() const override;
    std::unique_ptr<InsertedObject> pictureCopy() const override;
    bool hasInk() const override { return true; }
    void turnInk(bool shown = false) override;
    std::unique_ptr<InsertedObject> exportCopy(bool darken) const override;
    void prepareLayout() const override;
    QJsonObject toJson() const override;
    void loadFromJson(const QJsonObject& obj) override;

    bool isMarkdown() const;
    bool usesCurrentLayout() const;
    bool usesLegacyLayout() const;
    bool isOnLines() const { return lineStep > 0.0 && usesCurrentLayout(); }

    TextBoxLayoutInput layoutInput(qreal legacyZoom = 1.0) const;
    static std::unique_ptr<TextBoxLayoutResult> buildLayout(
        const TextBoxLayoutInput& input);
    const TextBoxLayoutResult* ensureLayout(qreal legacyZoom = 1.0) const;

    QSizeF normalizedSizeForWidth(qreal width) const;
    /**
     * Geometry/text callers must also invalidate active PdfSearchEngine
     * results; cached match rectangles are tied to this layout.
     */
    void reflowToWidth(qreal width);
    bool upgradeToCurrentLayout(TextBoxState* before = nullptr,
                                TextBoxState* after = nullptr);

    TextBoxState captureState() const;
    void applyState(const TextBoxState& state);

    /// The paragraph whose box to tick is there, or -1.
    int boxToTickAt(const QPointF& localPoint) const;
    QString anchorAtLocalPoint(const QPointF& localPoint,
                               qreal legacyZoom = 1.0) const;

    void invalidateLayoutCache() const;
    void invalidateDocCache() const { invalidateLayoutCache(); }

private:
    QPointF unrotated(const QPointF& localPoint) const;

protected:
    bool knowsField(const QString& name) const override;
    void renderWithoutText(QPainter& painter, qreal zoom) const override
    {
        renderWithTextSuppressed(painter, zoom);
    }
    void renderInternal(QPainter& painter, qreal zoom,
                        bool suppressText) const;
    void copyTextTo(TextBoxObject& copy) const;
    mutable std::unique_ptr<TextBoxLayoutResult> m_cachedLayout;
    mutable TextBoxLayoutInput m_cachedLayoutInput;
    mutable bool m_hasCachedLayoutInput = false;
};
