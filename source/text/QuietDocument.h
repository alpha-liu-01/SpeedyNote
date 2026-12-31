#pragma once

// ============================================================================
// QuietDocument - a document that opens nothing by itself
// ============================================================================
// Texts and what is pasted may come from somebody else. A plain QTextDocument opens
// every picture and style sheet they name, also "file://server/share/x.png", as soon
// as it is laid out.
// ============================================================================

#include <QTextDocument>
#include <QVariant>

class QuietDocument : public QTextDocument
{
public:
    using QTextDocument::QTextDocument;

protected:
    QVariant loadResource(int, const QUrl&) override { return {}; }
};
