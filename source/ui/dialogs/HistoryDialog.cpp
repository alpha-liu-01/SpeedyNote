// ============================================================================
// HistoryDialog - Implementation
// ============================================================================

#include "HistoryDialog.h"

#include "DialogSizing.h"

#include "../../core/Document.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QScroller>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int kListWidth = 250;
constexpr int kPreviewWidth = 340;
constexpr int kPictureWidth = 700;  // so that a larger window shows more
constexpr int kRowHeight = 44;  // for a finger
constexpr qreal kCanvasExtent = 2.0 * Document::EDGELESS_TILE_SIZE;

} // namespace

QString HistoryDialog::timeText(qint64 time)
{
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(time);
    const QString clock = QLocale().toString(at.time(), QLocale::ShortFormat);
    const qint64 days = at.date().daysTo(QDate::currentDate());
    if (days == 0) {
        return tr("Today, %1").arg(clock);
    }
    if (days == 1) {
        return tr("Yesterday, %1").arg(clock);
    }
    return QStringLiteral("%1, %2").arg(QLocale().toString(at.date(), QLocale::ShortFormat), clock);
}

QString HistoryDialog::kindText(NotebookHistory::Kind kind)
{
    switch (kind) {
    case NotebookHistory::Kind::Opened: return tr("When you opened it");
    case NotebookHistory::Kind::BeforeRestore: return tr("Before an earlier version was restored");
    case NotebookHistory::Kind::Elsewhere: return tr("Changed by another device or program");
    case NotebookHistory::Kind::BeforeMerge: return tr("Before it was merged with another copy");
    case NotebookHistory::Kind::OtherCopy: return tr("The other copy, before it was merged");
    case NotebookHistory::Kind::Saved: break;
    }
    return {};
}

HistoryDialog::HistoryDialog(const Notebook& notebook, QWidget* parent)
    : QDialog(parent)
    , m_notebook(notebook)
    , m_history(notebook.id, notebook.path)
{
    setWindowTitle(tr("History of \"%1\"").arg(notebook.name));

    m_scope = new QComboBox(this);
    m_scope->addItem(tr("Versions of this page"), OfPage);
    m_scope->addItem(tr("Versions of the whole notebook"), OfNotebook);
    m_scope->setMinimumHeight(36);
    m_scope->setCurrentIndex(isCanvas() ? OfNotebook : OfPage);
    m_scope->setVisible(!isCanvas());

    m_list = new QListWidget(this);
    m_list->setMinimumWidth(kListWidth);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
#ifdef Q_OS_HARMONY
    QScroller::grabGesture(m_list->viewport(), QScroller::LeftMouseButtonGesture);
#endif

    m_preview = new QLabel(this);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setWordWrap(true);
    m_preview->setMinimumSize(200, 200);
    m_preview->setFrameShape(QFrame::StyledPanel);
    m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    m_previous = new QToolButton(this);
    m_previous->setArrowType(Qt::LeftArrow);
    m_next = new QToolButton(this);
    m_next->setArrowType(Qt::RightArrow);
    for (QToolButton* button : {m_previous, m_next}) {
        button->setMinimumSize(40, 36);
        button->setAutoRepeat(true);
    }
    m_pageLabel = new QLabel(this);
    m_pageLabel->setAlignment(Qt::AlignCenter);

    m_restorePage = new QPushButton(tr("Restore This Page"), this);
    m_restoreNotebook = new QPushButton(tr("Restore Notebook"), this);
    auto* close = new QPushButton(tr("Close"), this);
    for (QPushButton* button : {m_restorePage, m_restoreNotebook, close}) {
        button->setMinimumHeight(36);
        button->setAutoDefault(false);
    }
    close->setDefault(true);

    auto* pager = new QHBoxLayout;
    pager->addWidget(m_previous);
    pager->addWidget(m_pageLabel, 1);
    pager->addWidget(m_next);
    auto* right = new QVBoxLayout;
    right->addWidget(m_preview, 1);
    right->addLayout(pager);
    auto* middle = new QHBoxLayout;
    middle->addWidget(m_list);
    middle->addLayout(right, 1);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(m_restorePage);
    buttons->addWidget(m_restoreNotebook);
    buttons->addWidget(close);
    auto* all = new QVBoxLayout(this);
    all->addWidget(m_scope);
    all->addLayout(middle, 1);
    all->addLayout(buttons);

    connect(m_scope, &QComboBox::currentIndexChanged, this, &HistoryDialog::fillList);
    connect(m_list, &QListWidget::currentRowChanged, this, &HistoryDialog::showVersion);
    connect(m_previous, &QToolButton::clicked, this, [this] { turnTo(-1); });
    connect(m_next, &QToolButton::clicked, this, [this] { turnTo(1); });
    connect(m_restorePage, &QPushButton::clicked, this, [this] { restore(true); });
    connect(m_restoreNotebook, &QPushButton::clicked, this, [this] { restore(false); });
    connect(close, &QPushButton::clicked, this, &QDialog::reject);

    fillList();
    DialogSizing::openAtSize(this, QSize(kListWidth + kPreviewWidth + 60, 600));
}

HistoryDialog::~HistoryDialog() = default;

void HistoryDialog::fillList()
{
    const bool ofPage = m_scope->currentData().toInt() == OfPage;
    const QList<NotebookHistory::Point> points = ofPage
        ? m_history.pointsOf(QStringLiteral("pages/") + m_notebook.pageId)
        : m_history.points();
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    for (auto it = points.crbegin(); it != points.crend(); ++it) {
        const QString kind = kindText(it->kind);
        auto* item = new QListWidgetItem(kind.isEmpty() ? timeText(it->time)
                                                        : timeText(it->time) + QLatin1Char('\n') + kind);
        item->setData(Qt::UserRole, it->time);
        item->setSizeHint(QSize(0, kind.isEmpty() ? kRowHeight : std::max(kRowHeight, 2 * fontMetrics().height() + 12)));
        m_list->addItem(item);
    }
    m_restoreNotebook->setVisible(!ofPage);
    m_restorePage->setVisible(!isCanvas());
    if (!points.isEmpty()) {
        m_list->setCurrentRow(0);
    }
    showVersion();
}

void HistoryDialog::showVersion()
{
    const QListWidgetItem* item = m_list->currentItem();
    m_version = nullptr;
    if (item) {
        const QString page = !m_page.isEmpty() ? m_page : m_notebook.pageId;
        m_point = item->data(Qt::UserRole).toLongLong();
        m_version = std::make_unique<NotebookPreview::Version>(m_history, m_notebook.id, m_notebook.path, m_point);
        const qsizetype index = m_version->pages().indexOf(page);
        // If it wasn't there yet, the place where it is now
        m_shownPage = index >= 0 ? static_cast<int>(index)
                                 : qBound(0, m_shownPage, qMax(0, static_cast<int>(m_version->pages().size()) - 1));
    }
    showPage();
}

void HistoryDialog::turnTo(int step)
{
    if (m_version && m_shownPage + step >= 0 && m_shownPage + step < m_version->pages().size()) {
        m_shownPage += step;
        m_page = m_version->pages().at(m_shownPage);
        showPage();
    }
}

void HistoryDialog::showPage()
{
    const bool ofPage = m_scope->currentData().toInt() == OfPage;
    const qsizetype count = m_version ? m_version->pages().size() : 0;
    const bool hasPage = m_shownPage < count;
    m_previous->setVisible(!isCanvas() && !ofPage);
    m_next->setVisible(!isCanvas() && !ofPage);
    m_previous->setEnabled(m_shownPage > 0);
    m_next->setEnabled(m_shownPage + 1 < count);
    m_pageLabel->setText(hasPage ? tr("Page %1 of %2").arg(m_shownPage + 1).arg(count) : QString());
    m_restorePage->setEnabled(m_notebook.mayRestore && hasPage);
    m_restoreNotebook->setEnabled(m_notebook.mayRestore && m_version);
    if (!m_version) {
        m_preview->setPixmap({});
        m_preview->setText(ofPage ? tr("There are no earlier versions of this page yet.")
                                  : tr("There are no earlier versions yet. They are made while you write."));
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const qreal dpr = devicePixelRatioF();
    m_picture = isCanvas()
        ? m_version->canvas(m_notebook.center, kCanvasExtent, kPictureWidth, dpr)
        : hasPage ? m_version->page(m_version->pages().at(m_shownPage), kPictureWidth, dpr) : QPixmap();
    QApplication::restoreOverrideCursor();
    if (m_picture.isNull()) {
        m_preview->setPixmap({});
        m_preview->setText(tr("This version can't be shown."));
        return;
    }
    fitPicture();
}

void HistoryDialog::fitPicture()
{
    if (m_version && !m_picture.isNull()) {
        const qreal dpr = devicePixelRatioF();
        QPixmap picture = m_picture.scaled((m_preview->contentsRect().size() * dpr).expandedTo(QSize(1, 1)),
                                           Qt::KeepAspectRatio, Qt::SmoothTransformation);
        picture.setDevicePixelRatio(dpr);
        m_preview->setPixmap(picture);
    }
}

void HistoryDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    layout()->activate();
    fitPicture();
}

void HistoryDialog::restore(bool onlyPage)
{
    if (!m_version) {
        return;
    }
    if (!onlyPage) {
        QMessageBox box(QMessageBox::Question, tr("Restore Notebook"),
                        tr("Go back to the version of %1?").arg(timeText(m_point)), QMessageBox::Cancel, this);
        box.setInformativeText(tr("All pages get what they had then. What you have now stays in the history."));
        QPushButton* go = box.addButton(tr("Restore"), QMessageBox::AcceptRole);
        box.setDefaultButton(go);
        box.exec();
        if (box.clickedButton() != go) {
            return;
        }
        m_page.clear();
    } else {
        m_page = m_version->pages().value(m_shownPage);
    }
    accept();
}
