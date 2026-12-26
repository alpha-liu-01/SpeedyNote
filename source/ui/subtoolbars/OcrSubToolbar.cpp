#include "OcrSubToolbar.h"

#include "../../app/Ocr.h"

#include <QPushButton>
#include <QLabel>
#include <QTimer>
#include <QIcon>
#include <QFrame>

OcrSubToolbar::OcrSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    m_darkMode = isDarkMode();
    createWidgets();
}

static QPushButton* makeIconButton(QWidget* parent, int size)
{
    auto* btn = new QPushButton(parent);
    btn->setFixedSize(size, size);
    btn->setIconSize(QSize(size - 10, size - 10));
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFlat(true);
    return btn;
}

void OcrSubToolbar::createWidgets()
{
    m_scanPageButton = makeIconButton(this, BUTTON_SIZE);
    m_scanPageButton->setToolTip(tr("Scan Page"));
    addWidget(m_scanPageButton);

    m_scanAllButton = makeIconButton(this, BUTTON_SIZE);
    m_scanAllButton->setToolTip(tr("Scan All Pages"));
    addWidget(m_scanAllButton);

    m_scanSeparator = addSeparator();

    m_autoOcrButton = makeIconButton(this, BUTTON_SIZE);
    m_autoOcrButton->setCheckable(true);
    m_autoOcrButton->setToolTip(tr("Auto OCR"));
    addWidget(m_autoOcrButton);

    m_showTextButton = makeIconButton(this, BUTTON_SIZE);
    m_showTextButton->setCheckable(true);
    m_showTextButton->setToolTip(tr("Show Recognized Text"));
    addWidget(m_showTextButton);

    m_confidenceButton = makeIconButton(this, BUTTON_SIZE);
    m_confidenceButton->setCheckable(true);
    m_confidenceButton->setToolTip(tr("Mark Low-Confidence Text"));
    // Without a real score, there is nothing it could mark.
    m_confidenceButton->setVisible(false);
    addWidget(m_confidenceButton);

    m_snapButton = makeIconButton(this, BUTTON_SIZE);
    m_snapButton->setCheckable(true);
    m_snapButton->setToolTip(tr("Snap OCR to Grid/Lines"));
    addWidget(m_snapButton);

    addSeparator();

    m_statusLabel = new QLabel(this);
    m_statusLabel->setStyleSheet("color: gray; font-size: 11px;");
    addWidget(m_statusLabel);

    m_statusClearTimer = new QTimer(this);
    m_statusClearTimer->setSingleShot(true);
    connect(m_statusClearTimer, &QTimer::timeout, this, [this]() {
        m_statusLabel->clear();
    });

    updateIcons();
    applyButtonStyle();
}

void OcrSubToolbar::setOcr(Ocr* ocr)
{
    m_ocr = ocr;
    connect(m_scanPageButton, &QPushButton::clicked, ocr, &Ocr::readPage);
    connect(m_scanAllButton, &QPushButton::clicked, ocr, &Ocr::readAll);
    connect(m_autoOcrButton, &QPushButton::clicked, ocr, &Ocr::setAutomatic);
    connect(m_showTextButton, &QPushButton::clicked, ocr, &Ocr::setTextShown);
    connect(m_confidenceButton, &QPushButton::clicked, ocr, &Ocr::setUnsureMarked);
    connect(m_snapButton, &QPushButton::clicked, ocr, &Ocr::setSnapped);
    connect(ocr, &Ocr::changed, this, &OcrSubToolbar::showState);
    connect(ocr, &Ocr::told, this, [this](const QString& message, int forMs) {
        m_statusClearTimer->stop();
        m_statusLabel->setText(message);
        if (forMs > 0) {
            m_statusClearTimer->start(forMs);
        }
    });
    showState();
}

void OcrSubToolbar::showState()
{
    m_autoOcrButton->setChecked(m_ocr->isAutomatic());
    m_showTextButton->setChecked(m_ocr->isTextShown());
    m_confidenceButton->setChecked(m_ocr->isUnsureMarked());
    m_snapButton->setChecked(m_ocr->isSnapped());

    m_confidenceButton->setVisible(m_ocr->hasScores());
    if (m_available != m_ocr->isAvailable()) {
        m_available = m_ocr->isAvailable();
        m_scanPageButton->setVisible(m_available);
        m_scanAllButton->setVisible(m_available);
        m_autoOcrButton->setVisible(m_available);
        m_scanSeparator->setVisible(m_available);
        m_statusLabel->setText(m_available ? QString() : tr("Cached text only"));
    }
}

void OcrSubToolbar::updateIcons()
{
    auto load = [this](const QString& baseName) -> QIcon {
        QString path = m_darkMode
            ? QStringLiteral(":/resources/icons/%1_reversed.png").arg(baseName)
            : QStringLiteral(":/resources/icons/%1.png").arg(baseName);
        return QIcon(path);
    };

    m_scanPageButton->setIcon(load("scan"));
    m_scanAllButton->setIcon(load("scanall"));
    m_autoOcrButton->setIcon(load("auto"));
    m_showTextButton->setIcon(load("showtext"));
    m_confidenceButton->setIcon(load("warning"));
    m_snapButton->setIcon(load("aligncenter"));
}

void OcrSubToolbar::applyButtonStyle()
{
    QString style;
    if (m_darkMode) {
        style = QStringLiteral(
            "QPushButton { background: transparent; border: none; border-radius: 4px; }"
            "QPushButton:hover { background: rgba(255,255,255,30); }"
            "QPushButton:pressed { background: rgba(255,255,255,55); }"
            "QPushButton:checked { background: rgba(80,160,255,100); border: 1px solid rgba(80,160,255,180); }"
            "QPushButton:checked:hover { background: rgba(80,160,255,130); }");
    } else {
        style = QStringLiteral(
            "QPushButton { background: transparent; border: none; border-radius: 4px; }"
            "QPushButton:hover { background: rgba(0,0,0,20); }"
            "QPushButton:pressed { background: rgba(0,0,0,45); }"
            "QPushButton:checked { background: rgba(0,120,212,70); border: 1px solid rgba(0,120,212,140); }"
            "QPushButton:checked:hover { background: rgba(0,120,212,95); }");
    }

    m_scanPageButton->setStyleSheet(style);
    m_scanAllButton->setStyleSheet(style);
    m_autoOcrButton->setStyleSheet(style);
    m_showTextButton->setStyleSheet(style);
    m_confidenceButton->setStyleSheet(style);
    m_snapButton->setStyleSheet(style);
}

void OcrSubToolbar::setDarkMode(bool darkMode)
{
    SubToolbar::setDarkMode(darkMode);
    if (m_darkMode == darkMode)
        return;
    m_darkMode = darkMode;
    updateIcons();
    applyButtonStyle();
}
