// ============================================================================
// NotebookOptions - Implementation
// ============================================================================

#include "NotebookOptions.h"

#include "../../app/AppState.h"
#include "../../app/Ocr.h"
#include "../../app/Settings.h"
#include "../../core/Document.h"
#include "../../core/DocumentViewport.h"
#include "../../core/PageLayout.h"

#include <QColor>
#include <QLocale>

#include <algorithm>

namespace {

constexpr int kRestMs = 400;

struct Size {
    int width;
    int height;
    const char* name;
};
constexpr Size kSizes[] = {{1123, 1587, "A3"}, {945, 1334, "B4"}, {794, 1123, "A4"}, {665, 945, "B5"}, {559, 794, "A5"},
                           {816, 1056, "US Letter"}, {816, 1344, "US Legal"}, {1056, 1632, "US Tabloid"}};

QString sizeKey(const QSizeF& size)
{
    return QStringLiteral("%1x%2").arg(qRound(size.width())).arg(qRound(size.height()));
}

} // namespace

NotebookOptions::NotebookOptions(AppState* app, Ocr* ocr, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_ocr(ocr)
{
    app->follow(&DocumentViewport::pageLayoutChanged, this, [this] { tell({"flow", "across", "cover", "rightToLeft"}); });
    connect(ocr, &Ocr::changed, this, [this] { tell({"language", "automatic", "textShown", "unsure", "snapped"}); });
    m_canvasRests.setSingleShot(true);
    m_canvasRests.setInterval(kRestMs);
    connect(&m_canvasRests, &QTimer::timeout, this, [this] { useFor(m_canvasRestsIn, nullptr, nullptr); });
}

Document* NotebookOptions::notebook() const { return m_app->notebook(); }

void NotebookOptions::tell(std::initializer_list<const char*> keys)
{
    for (const char* key : keys) {
        emit changed(QLatin1String(kPrefix) + QLatin1String(key));
    }
}

QVariant NotebookOptions::value(const QString& key) const
{
    const Document* in = notebook();
    if (!in) {
        return {};
    }
    if (key == QLatin1String("size")) return sizeKey(in->defaultPageSize);
    if (key == QLatin1String("type")) return int(in->defaultBackgroundType);
    if (key == QLatin1String("spacing")) {
        return in->defaultBackgroundType == Page::BackgroundType::Lines ? in->defaultLineSpacing : in->defaultGridSpacing;
    }
    if (key == QLatin1String("color")) return in->defaultBackgroundColor.name();
    if (key == QLatin1String("lines")) return in->defaultGridColor.name();
    if (key == QLatin1String("asOnPaper")) return in->asOnPaper;
    if (key == QLatin1String("pdfDark")) return in->pdfInvertDarkOverride;
    if (key == QLatin1String("pdfPictures")) return in->pdfInvertIncludeImagesOverride;
    if (key == QLatin1String("cells")) return in->ocrCjkGridModeOverride;
    if (key == QLatin1String("language")) return in->ocrLanguage;
    if (key == QLatin1String("automatic")) return m_ocr->isAutomatic();
    if (key == QLatin1String("textShown")) return m_ocr->isTextShown();
    if (key == QLatin1String("unsure")) return m_ocr->isUnsureMarked();
    if (key == QLatin1String("snapped")) return m_ocr->isSnapped();
    if (key == QLatin1String("rightToLeft")) return in->rightToLeft;

    const DocumentViewport& view = *m_app->view();
    const PageLayout layout = view.pageLayout();
    if (key == QLatin1String("flow")) return int(layout.flow);
    if (key == QLatin1String("across")) return int(layout.across);
    if (key == QLatin1String("cover")) return layout.coverAlone;
    if (key == QLatin1String("fit")) return int(view.pageFit());
    if (key == QLatin1String("zoomLocked")) return view.zoomLocked();
    if (key == QLatin1String("centerLocked")) return view.centerLocked();
    return {};
}

void NotebookOptions::set(const QString& key, const QVariant& value)
{
    if (!notebook() || this->value(key) == value || setLayout(key, value) || m_app->isReadOnly()) {
        return;
    }
    if (setPaper(key, value) || setHandwriting(key, value)) {
        tell({key.toLatin1().constData()});
    }
}

bool NotebookOptions::setLayout(const QString& key, const QVariant& value)
{
    DocumentViewport& view = *m_app->view();
    PageLayout layout = view.pageLayout();
    if (key == QLatin1String("flow")) {
        layout.flow = PageLayout::Flow(qBound(0, value.toInt(), int(PageLayout::Flow::Single)));
    } else if (key == QLatin1String("across")) {
        layout.across = PageLayout::Across(qBound(0, value.toInt(), int(PageLayout::Across::WhatFits)));
    } else if (key == QLatin1String("cover")) {
        layout.coverAlone = value.toBool();
    } else if (key == QLatin1String("fit")) {
        view.setPageFit(PageFit(qBound(0, value.toInt(), int(PageFit::Page))));
        tell({"fit"});
        return true;
    } else if (key == QLatin1String("zoomLocked")) {
        view.setZoomLocked(value.toBool());
        tell({"zoomLocked", "fit"});
        return true;
    } else if (key == QLatin1String("centerLocked")) {
        view.setCenterLocked(value.toBool());
        tell({"centerLocked"});
        return true;
    } else if (key == QLatin1String("rightToLeft") && !m_app->isReadOnly()) {
        view.setRightToLeft(value.toBool());
        tell({"rightToLeft"});
        return true;
    } else {
        return false;
    }
    view.choosePageLayout(layout);
    return true;
}

bool NotebookOptions::setPaper(const QString& key, const QVariant& value)
{
    Document& in = *notebook();
    if (key == QLatin1String("size")) {
        const QStringList sides = value.toString().split(QLatin1Char('x'));
        const QSizeF size(sides.value(0).toDouble(), sides.value(1).toDouble());
        if (size.isEmpty()) {
            return false;
        }
        in.defaultPageSize = size;
        in.markModified();
        return true;
    }
    if (key == QLatin1String("type")) {
        in.defaultBackgroundType = Page::BackgroundType(value.toInt());
        emit changed(QLatin1String(kPrefix) + QStringLiteral("spacing"));  // each has its own
    } else if (key == QLatin1String("spacing")) {
        in.defaultGridSpacing = in.defaultLineSpacing = value.toInt();
    } else if (key == QLatin1String("color") || key == QLatin1String("lines")) {
        const QColor color(value.toString());
        if (!color.isValid()) {
            return false;
        }
        (key == QLatin1String("color") ? in.defaultBackgroundColor : in.defaultGridColor) = color;
    } else {
        return false;
    }
    in.markModified();
    if (in.isEdgeless()) {
        m_canvasRestsIn = m_app->view()->session();  // another one may be in use by then
        m_canvasRests.start();
    }
    return true;
}

bool NotebookOptions::setHandwriting(const QString& key, const QVariant& value)
{
    Document& in = *notebook();
    if (key == QLatin1String("language")) {
        m_ocr->setLanguage(&in, value.toString());
        return true;
    }
    if (key == QLatin1String("automatic")) {
        m_ocr->setAutomatic(value.toBool());
    } else if (key == QLatin1String("textShown")) {
        m_ocr->setTextShown(value.toBool());
    } else if (key == QLatin1String("unsure")) {
        m_ocr->setUnsureMarked(value.toBool());
    } else if (key == QLatin1String("snapped")) {
        m_ocr->setSnapped(value.toBool());
    } else if (key == QLatin1String("cells")) {
        in.ocrCjkGridModeOverride = value.toInt();
        in.markModified();
        m_ocr->settingsChanged(&in);
        return true;
    } else if (key == QLatin1String("asOnPaper")) {
        in.asOnPaper = value.toBool();
        in.markModified();
        emit lookChanged();
        return true;
    } else if (key == QLatin1String("pdfDark") || key == QLatin1String("pdfPictures")) {
        (key == QLatin1String("pdfDark") ? in.pdfInvertDarkOverride : in.pdfInvertIncludeImagesOverride) = value.toInt();
        in.markModified();
        emit lookChanged();
        return true;
    }
    return false;  // Ocr has told it
}

// ===== What there is to choose =====

QVariantList NotebookOptions::sizes() const
{
    QVariantList list;
    const QString now = notebook() ? sizeKey(notebook()->defaultPageSize) : QString();
    bool there = now.isEmpty();
    for (const Size& size : kSizes) {
        const QString key = QStringLiteral("%1x%2").arg(size.width).arg(size.height);
        there = there || key == now;
        list.append(QVariant(QVariantList{key, QLatin1String(size.name)}));
    }
    if (!there) {
        const QSizeF size = notebook()->defaultPageSize * 25.4 / 96.0;
        list.prepend(QVariant(QVariantList{now, tr("%1 × %2 mm").arg(qRound(size.width())).arg(qRound(size.height()))}));
    }
    return list;
}

QVariantList NotebookOptions::languages(bool ofNotebook) const
{
    static const QStringList kFirst{QStringLiteral("en-US"),      QStringLiteral("en-GB"), QStringLiteral("zh-Hani-CN"),
                                    QStringLiteral("zh-Hani-TW"), QStringLiteral("ja"),    QStringLiteral("ko"),
                                    QStringLiteral("es-ES"),      QStringLiteral("fr-FR"), QStringLiteral("de-DE"),
                                    QStringLiteral("pt-BR"),      QStringLiteral("it-IT"), QStringLiteral("ru"),
                                    QStringLiteral("ar")};
    struct Language {
        qsizetype rank;
        QString name;
        QString tag;
    };
    QList<Language> found;
    for (const QString& tag : m_ocr->languages()) {
        const QString name = QLocale(QString(tag).replace(QLatin1Char('-'), QLatin1Char('_'))).nativeLanguageName();
        const qsizetype rank = kFirst.indexOf(tag);
        found.append({rank < 0 ? kFirst.size() : rank,
                      name.isEmpty() || name == QLatin1String("C") ? tag : QStringLiteral("%1 (%2)").arg(name, tag), tag});
    }
    std::sort(found.begin(), found.end(), [](const Language& a, const Language& b) {
        return a.rank != b.rank ? a.rank < b.rank : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    QVariantList list;
    if (ofNotebook) {
        list.append(QVariant(QVariantList{QString(), tr("As in the app")}));
    }
    list.append(QVariant(QVariantList{QStringLiteral("auto"), m_ocr->anyLanguageName()}));
    for (const Language& language : std::as_const(found)) {
        list.append(QVariant(QVariantList{language.tag, language.name}));
    }
    return list;
}

QString NotebookOptions::languageHint() const { return m_ocr->anyLanguageHint(); }

// ===== The paper of all pages =====

void NotebookOptions::useForAll(std::function<void(qreal)> progress, std::function<void()> done)
{
    useFor(m_app->view() ? m_app->view()->session() : nullptr, std::move(progress), std::move(done));
}

void NotebookOptions::useFor(DocumentSession* session, std::function<void(qreal)> progress, std::function<void()> done)
{
    m_canvasRests.stop();
    if (!session || !session->document() || session->document()->isReadOnly()) {
        if (done) {
            done();
        }
        return;
    }
    stop();
    const Document& in = *session->document();
    m_work = std::make_unique<Work>();
    m_work->change.paper = {in.defaultBackgroundType, in.defaultBackgroundColor, in.defaultGridColor,
                            in.defaultGridSpacing, in.defaultLineSpacing};
    m_work->session = session;
    m_work->progress = std::move(progress);
    m_work->done = std::move(done);
    next();
}

void NotebookOptions::next()
{
    if (!m_work) {
        return;
    }
    Work& work = *m_work;
    // The notebook may have been closed meanwhile
    if (work.session && work.session->changePaper(work.change)) {
        if (work.progress) {
            work.progress(qreal(work.change.next) / qreal(qMax(1, work.change.total)));
        }
        QTimer::singleShot(0, this, &NotebookOptions::next);
        return;
    }
    stop();
}

void NotebookOptions::stop()
{
    if (const std::unique_ptr<Work> work = std::move(m_work)) {
        emit paperChanged();
        if (work->done) {
            work->done();
        }
    }
}
