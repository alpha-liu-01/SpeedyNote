#ifndef OCRSUBTOOLBAR_H
#define OCRSUBTOOLBAR_H

#include "SubToolbar.h"

class Ocr;
class QPushButton;
class QLabel;
class QTimer;
class QFrame;

class OcrSubToolbar : public SubToolbar {
    Q_OBJECT

public:
    explicit OcrSubToolbar(QWidget* parent = nullptr);

    void setDarkMode(bool darkMode) override;

    /// The buttons work on this, and show its state.
    void setOcr(Ocr* ocr);

private:
    void createWidgets();
    void showState();  ///< What the engine can do, and what the notebook in use wants
    void updateIcons();
    void applyButtonStyle();

    QPushButton* m_scanPageButton = nullptr;
    QPushButton* m_scanAllButton = nullptr;
    QPushButton* m_autoOcrButton = nullptr;
    QPushButton* m_showTextButton = nullptr;
    QPushButton* m_confidenceButton = nullptr;
    QPushButton* m_snapButton = nullptr;
    QFrame* m_scanSeparator = nullptr;
    QLabel* m_statusLabel = nullptr;
    QTimer* m_statusClearTimer = nullptr;

    Ocr* m_ocr = nullptr;
    bool m_available = true;
    bool m_darkMode = false;

    static constexpr int BUTTON_SIZE = 28;
    static constexpr int ICON_SIZE = 18;
};

#endif // OCRSUBTOOLBAR_H
