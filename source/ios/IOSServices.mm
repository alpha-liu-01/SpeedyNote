// ============================================================================
// IOSServices - iPadOS, with the helpers next to this file
// ============================================================================

#include "IOSPlatformHelper.h"
#include "IOSShareHelper.h"
#include "IOSTouchTracker.h"
#include "PdfPickerIOS.h"
#include "SnbxPickerIOS.h"
#include "../platform/AppPalette.h"
#include "../platform/PlatformServices.h"
#include "../viewport/CanvasHost.h"

#include <QApplication>
#include <QImage>
#include <QTimer>
#include <QWindow>

#import <UIKit/UIKit.h>

// Tells SpeedyNote about a double tap on the Pencil (#396), and about squeezing it.
@interface SNPencilTaps : NSObject <UIPencilInteractionDelegate>
@end

@implementation SNPencilTaps
- (void)pencilInteractionDidTap:(UIPencilInteraction *)interaction
{
    Q_UNUSED(interaction);
    [self does:UIPencilInteraction.preferredTapAction];
}

// Apple Pencil Pro
- (void)pencilInteraction:(UIPencilInteraction *)interaction didReceiveSqueeze:(UIPencilInteractionSqueeze *)squeeze API_AVAILABLE(ios(17.5))
{
    Q_UNUSED(interaction);
    if (squeeze.phase == UIPencilInteractionPhaseEnded) {
        [self does:UIPencilInteraction.preferredSqueezeAction];
    }
}

- (void)does:(UIPencilPreferredAction)action
{
    using Tap = PlatformServices::PenTap;
    PlatformServices &services = PlatformServices::instance();
    // Chosen in Settings > Apple Pencil. "Off" and shortcuts are up to iPadOS.
    switch (action) {
    case UIPencilPreferredActionSwitchEraser:
        emit services.penTapped(Tap::SwitchEraser);
        break;
    case UIPencilPreferredActionSwitchPrevious:
        emit services.penTapped(Tap::PreviousTool);
        break;
    case UIPencilPreferredActionShowColorPalette:
    case UIPencilPreferredActionShowInkAttributes:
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
        IOSTouchTracker::install();
    }

    void applyLook(bool dark) override
    {
        usePalette(dark ? AppPalette::dark() : AppPalette::light(QColor(0, 120, 215), Qt::white));
    }

    void windowShown(QWindow* window) override
    {
        // Later, when Qt has made its view
        QTimer::singleShot(0, window, [window] {
            IOSPlatformHelper::disableEditMenuOverlay();
            listenToPencil((__bridge UIView *)reinterpret_cast<void *>(window->winId()));
        });
    }

    /// The page goes on under the bars of the system.
    Qt::WindowFlags windowFlags() const override { return Qt::ExpandedClientAreaHint | Qt::NoTitleBarBackgroundHint; }

    QImage symbol(const QString& name, const QColor& color, int size) const override
    {
        // The largest that fits: some are wider than others
        UIImageSymbolConfiguration *config = [UIImageSymbolConfiguration configurationWithPointSize:size * 0.78
                                                                                             weight:UIImageSymbolWeightRegular];
        UIImage *symbol = [UIImage systemImageNamed:name.toNSString() withConfiguration:config];
        if (!symbol) {
            return {};
        }
        symbol = [symbol imageWithTintColor:[UIColor colorWithRed:color.redF() green:color.greenF() blue:color.blueF() alpha:color.alphaF()]
                              renderingMode:UIImageRenderingModeAlwaysOriginal];
        QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        const CGFloat fit = MIN(1.0, size / MAX(symbol.size.width, symbol.size.height));
        const CGSize is = CGSizeMake(symbol.size.width * fit, symbol.size.height * fit);
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGContextRef context = CGBitmapContextCreate(image.bits(), size, size, 8, image.bytesPerLine(), space,
                                                     uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Host));
        CGColorSpaceRelease(space);
        CGContextTranslateCTM(context, 0, size);
        CGContextScaleCTM(context, 1, -1);
        UIGraphicsPushContext(context);
        [symbol drawInRect:CGRectMake((size - is.width) / 2, (size - is.height) / 2, is.width, is.height)];
        UIGraphicsPopContext();
        CGContextRelease(context);
        return image;
    }

    Power power() const override
    {
        UIDevice* const device = UIDevice.currentDevice;
        device.batteryMonitoringEnabled = YES;
        return {device.batteryLevel < 0 ? -1 : int(device.batteryLevel * 100 + 0.5f),
                device.batteryState == UIDeviceBatteryStateCharging || device.batteryState == UIDeviceBatteryStateFull,
                bool(NSProcessInfo.processInfo.lowPowerModeEnabled)};
    }

    bool canKeepAwake() const override { return true; }
    void keepAwake(bool on) override { UIApplication.sharedApplication.idleTimerDisabled = on; }

    void tick() override
    {
        // iPads have nothing that could move; iPhones do
        static UIImpactFeedbackGenerator *generator = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleMedium];
        [generator impactOccurred];
    }

    bool canShare() const override { return IOSShareHelper::isAvailable(); }

    void share(const QStringList& files, const QString& mimeType, const QString& title) override
    {
        IOSShareHelper::shareMultipleFiles(files, mimeType, title);
    }

    // Both answer later: the picker runs in another process, and its answer
    // can't be received in a nested event loop.
    void pickPdf(const QString&, const QString&, const Picked& done) override
    {
        PdfPickerIOS::pickPdfFile([done](const QString& file) {
            if (!file.isEmpty()) {
                done(file, QString());
            }
        });
    }

    void pickNotebooks(const PickedNotebooks& done) override
    {
        SnbxPickerIOS::pickSnbxFiles([done](const QStringList& files) {
            if (!files.isEmpty()) {
                done(files);
            }
        });
    }

    void pickFiles(const QString&, const QString&, const QStringList& suffixes, const PickedFiles& done) override
    {
        SnbxPickerIOS::pickFiles(suffixes, [done](const QStringList& files) {
            if (!files.isEmpty()) {
                done(files, true);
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
