#include "MissingPdfBanner.h"
#include "../../compat/qt_compat.h"
#include <QHBoxLayout>
#include <QPainter>
#include <QStyle>
#include <QApplication>

MissingPdfBanner::MissingPdfBanner(QWidget* parent)
    : QWidget(parent)
    , m_animation(new QPropertyAnimation(this, "slideOffset", this))
{
    setupUi();
    
    // Start hidden (above the viewport)
    m_slideOffset = -BANNER_HEIGHT;
    setFixedHeight(BANNER_HEIGHT);
    
    // Configure animation
    m_animation->setDuration(ANIMATION_DURATION);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
}

void MissingPdfBanner::setupUi()
{
    QHBoxLayout* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 6, 12, 6);
    layout->setSpacing(10);
    
    // Warning icon
    m_iconLabel = new QLabel(this);
    QPixmap warningIcon = QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(20, 20);
    m_iconLabel->setPixmap(warningIcon);
    m_iconLabel->setFixedSize(20, 20);
    
    // Message label
    m_messageLabel = new QLabel(tr("PDF file not found"), this);
    m_messageLabel->setStyleSheet("color: #5a3d00; font-weight: 500;");
    m_messageLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    
    // Review sources button
    m_locateButton = new QPushButton(tr("Review Sources..."), this);
    m_locateButton->setCursor(Qt::PointingHandCursor);
    m_locateButton->setStyleSheet(R"(
        QPushButton {
            background: #d35400;
            color: white;
            border: none;
            border-radius: 4px;
            padding: 4px 12px;
            font-weight: bold;
            font-size: 11px;
        }
        QPushButton:hover {
            background: #e67e22;
        }
        QPushButton:pressed {
            background: #ba4a00;
        }
    )");
    connect(m_locateButton, &QPushButton::clicked, this, [this] {
        switch (m_offers) {
        case Offers::Sources: emit reviewSourcesClicked(); break;
        case Offers::Copy: emit saveCopyClicked(); break;
        case Offers::History: emit historyClicked(); break;
        }
    });
    
    // Dismiss button
    m_dismissButton = new QPushButton(tr("Dismiss"), this);
    m_dismissButton->setCursor(Qt::PointingHandCursor);
    m_dismissButton->setStyleSheet(R"(
        QPushButton {
            background: transparent;
            color: #5a3d00;
            border: 1px solid #c9a227;
            border-radius: 4px;
            padding: 4px 12px;
            font-size: 11px;
        }
        QPushButton:hover {
            background: rgba(0, 0, 0, 0.05);
            border-color: #8b7355;
        }
        QPushButton:pressed {
            background: rgba(0, 0, 0, 0.1);
        }
    )");
    connect(m_dismissButton, &QPushButton::clicked, this, [this]() {
        hideAnimated();
        emit dismissed();
    });
    
    layout->addWidget(m_iconLabel);
    layout->addWidget(m_messageLabel);
    layout->addStretch();
    layout->addWidget(m_locateButton);
    layout->addWidget(m_dismissButton);
}

void MissingPdfBanner::setSaveProblem(const QString& text)
{
    setReadOnly(text + QLatin1Char(' ') + tr("SpeedyNote keeps trying."), true);
    m_dismissButton->setVisible(false);
}

void MissingPdfBanner::setChangedElsewhere()
{
    m_dismissButton->setVisible(true);
    m_offers = Offers::History;
    m_messageLabel->setText(tr("Another device or program had changed this notebook as well. "
                               "What you wrote is saved, the other version is in the history."));
    m_locateButton->setText(tr("History..."));
    m_locateButton->setVisible(true);
}

void MissingPdfBanner::setReadOnly(const QString& text, bool offersCopy)
{
    m_dismissButton->setVisible(true);
    m_offers = Offers::Copy;
    m_messageLabel->setText(text);
    m_locateButton->setText(tr("Save As..."));
    m_locateButton->setVisible(offersCopy);
}

void MissingPdfBanner::setSummary(int sourceCount, int affectedPages, const QString& singleSourceName)
{
    m_offers = Offers::Sources;
    m_dismissButton->setVisible(true);
    m_locateButton->setText(tr("Review Sources..."));
    m_locateButton->setVisible(true);
    if (sourceCount == 1 && !singleSourceName.isEmpty()) {
        m_messageLabel->setText(
            tr("PDF source \"%1\" is unavailable — %2 page background(s) affected.")
                .arg(singleSourceName).arg(affectedPages));
    } else {
        m_messageLabel->setText(
            tr("%1 PDF source(s) unavailable — %2 page background(s) affected.")
                .arg(sourceCount).arg(affectedPages));
    }
}

void MissingPdfBanner::showAnimated()
{
    // Disconnect any pending hide-on-finish connections
    disconnect(m_animation, &QPropertyAnimation::finished, nullptr, nullptr);
    
    show();
    m_animation->stop();
    m_animation->setStartValue(m_slideOffset);
    m_animation->setEndValue(0);
    m_animation->start();
}

void MissingPdfBanner::hideAnimated()
{
    // Disconnect any pending connections before adding new one
    disconnect(m_animation, &QPropertyAnimation::finished, nullptr, nullptr);
    
    m_animation->stop();
    m_animation->setStartValue(m_slideOffset);
    m_animation->setEndValue(-BANNER_HEIGHT);
    
    SN_CONNECT_ONCE(m_animation, &QPropertyAnimation::finished, this, [this]() {
        if (m_slideOffset <= -BANNER_HEIGHT) {
            hide();
        }
    });
    
    m_animation->start();
}

void MissingPdfBanner::setShown(bool shown)
{
    // Cancel whatever the animation was heading for, including the hide-on-
    // finish connection, or it would undo this on its next tick.
    disconnect(m_animation, &QPropertyAnimation::finished, nullptr, nullptr);
    m_animation->stop();
    setSlideOffset(shown ? 0 : -BANNER_HEIGHT);
    setVisible(shown);
}

void MissingPdfBanner::setSlideOffset(int offset)
{
    m_slideOffset = offset;
    // Move the banner vertically based on offset
    move(x(), offset);
    update();
}

void MissingPdfBanner::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    
    // Yellow/orange warning background
    QColor bgColor(0xFFF3CD);  // Bootstrap warning yellow
    painter.fillRect(rect(), bgColor);
    
    // Bottom border for separation
    painter.setPen(QPen(QColor(0xC9, 0xA2, 0x27), 1));  // Darker yellow border
    painter.drawLine(0, height() - 1, width(), height() - 1);
}

