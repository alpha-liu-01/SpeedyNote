// ============================================================================
// IOSServices - iPadOS, with the helpers next to this file
// ============================================================================

#include "IOSPlatformHelper.h"
#include "IOSShareHelper.h"
#include "IOSTouchTracker.h"
#include "PdfPickerIOS.h"
#include "SnbxPickerIOS.h"
#include "../platform/AppPalette.h"
#include "../platform/MobileDialogFilter.h"
#include "../platform/PlatformServices.h"
#include "../viewport/CanvasHost.h"

#include <QApplication>
#include <QTimer>
#include <QWidget>

#import <UIKit/UIKit.h>

// Tells SpeedyNote about a double tap on the Pencil (#396).
@interface SNPencilTaps : NSObject <UIPencilInteractionDelegate>
@end

@implementation SNPencilTaps
- (void)pencilInteractionDidTap:(UIPencilInteraction *)interaction
{
    Q_UNUSED(interaction);
    using Tap = PlatformServices::PenTap;
    PlatformServices &services = PlatformServices::instance();
    // Chosen in Settings > Apple Pencil. "Off" and shortcuts are up to iPadOS.
    switch (UIPencilInteraction.preferredTapAction) {
    case UIPencilPreferredActionSwitchEraser:
        emit services.penTapped(Tap::SwitchEraser);
        break;
    case UIPencilPreferredActionSwitchPrevious:
        emit services.penTapped(Tap::PreviousTool);
        break;
    case UIPencilPreferredActionShowColorPalette:
        emit services.penTapped(Tap::ShowColors);
        break;
    default:
        break;
    }
}
@end

namespace {

class IOSServices final : public PlatformServices
{
public:
    void start(QApplication& app) override
    {
        app.setStyle(QStringLiteral("Fusion"));
        IOSPlatformHelper::applyFonts(app);
        IOSPlatformHelper::installKeyboardFilter(app);
        IOSTouchTracker::install();
        app.installEventFilter(new MobileDialogFilter(&app));
    }

    void applyLook(bool dark) override
    {
        usePalette(dark ? AppPalette::dark() : AppPalette::light(QColor(0, 120, 215), Qt::white));
    }

    void windowShown(QWidget* window) override
    {
        // Later, when Qt has made its view
        QTimer::singleShot(0, window, [window] {
            IOSPlatformHelper::disableEditMenuOverlay();
            listenToPencil((__bridge UIView *)reinterpret_cast<void *>(window->winId()));
        });
    }

    bool canShare() const override { return IOSShareHelper::isAvailable(); }

    void share(const QStringList& files, const QString& mimeType, const QString& title) override
    {
        IOSShareHelper::shareMultipleFiles(files, mimeType, title);
    }

    // Both answer later: the picker runs in another process, and its answer
    // can't be received in a nested event loop.
    void pickPdf(QWidget*, const QString&, const QString&, const Picked& done) override
    {
        PdfPickerIOS::pickPdfFile([done](const QString& file) {
            if (!file.isEmpty()) {
                done(file, QString());
            }
        });
    }

    void pickNotebooks(QWidget*, const PickedNotebooks& done) override
    {
        SnbxPickerIOS::pickSnbxFiles([done](const QStringList& files) {
            if (!files.isEmpty()) {
                done(files, QString());
            }
        });
    }

    InputSystem::Fingers fingers() const override
    {
        InputSystem::Fingers now;
        now.count = IOSTouchTracker::getNativeTouchCount();
        now.ageMs = IOSTouchTracker::getTimeSinceLastTouch();
        return now;
    }

    bool fingerPositions(const CanvasHost& canvas, QPointF& first, QPointF& second) const override
    {
        if (!IOSTouchTracker::getNativeTouchPositions(first, second)) {
            return false;
        }
        first = canvas.canvasFromGlobal(first);
        second = canvas.canvasFromGlobal(second);
        return true;
    }

private:
    static void listenToPencil(UIView *view)
    {
        static SNPencilTaps *taps = [[SNPencilTaps alloc] init];
        for (id<UIInteraction> interaction in view.interactions) {
            if ([interaction isKindOfClass:[UIPencilInteraction class]]) {
                return;
            }
        }
        UIPencilInteraction *interaction = [[UIPencilInteraction alloc] init];
        interaction.delegate = taps;
        [view addInteraction:interaction];
    }
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<IOSServices>();
}
