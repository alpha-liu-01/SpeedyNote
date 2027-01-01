// ============================================================================
// MacServices - The Mac's colours, and its symbols for the Apple style
// ============================================================================

#include "../platform/PlatformServices.h"

#include <QApplication>
#include <QColor>
#include <QImage>

#import <AppKit/AppKit.h>
#import <IOKit/ps/IOPowerSources.h>
#import <IOKit/ps/IOPSKeys.h>

namespace {

class MacServices final : public PlatformServices
{
public:
    void start(QApplication&) override
    {
        [NSNotificationCenter.defaultCenter addObserverForName:NSSystemColorsDidChangeNotification
                                                        object:nil
                                                         queue:NSOperationQueue.mainQueue
                                                    usingBlock:^(NSNotification *) { emit lookChanged(); }];
    }

    Power power() const override
    {
        Power power;
        const CFTypeRef all = IOPSCopyPowerSourcesInfo();
        const CFArrayRef list = all ? IOPSCopyPowerSourcesList(all) : nullptr;
        for (CFIndex i = 0; list && i < CFArrayGetCount(list); ++i) {
            NSDictionary* source = (__bridge NSDictionary*)IOPSGetPowerSourceDescription(all, CFArrayGetValueAtIndex(list, i));
            if ([source[@kIOPSTypeKey] isEqual:@kIOPSInternalBatteryType]) {
                power.percent = [source[@kIOPSCurrentCapacityKey] intValue];
                power.plugged = [source[@kIOPSPowerSourceStateKey] isEqual:@kIOPSACPowerValue];
            }
        }
        if (list) {
            CFRelease(list);
        }
        if (all) {
            CFRelease(all);
        }
        if (@available(macOS 12.0, *)) {
            power.saving = NSProcessInfo.processInfo.lowPowerModeEnabled;
        }
        return power;
    }

    QColor accent() const override
    {
        NSColor *color = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        return color ? QColor::fromRgbF(float(color.redComponent), float(color.greenComponent), float(color.blueComponent)) : QColor();
    }

    QImage symbol(const QString& name, const QColor& color, int size) const override
    {
        NSImage *symbol = [NSImage imageWithSystemSymbolName:name.toNSString() accessibilityDescription:nil];
        // The largest that fits: some are wider than others
        symbol = [symbol imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:size * 0.78
                                                                                                     weight:NSFontWeightRegular]];
        if (!symbol) {
            return {};
        }
        QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        const CGFloat fit = MIN(1.0, size / MAX(symbol.size.width, symbol.size.height));
        const NSSize is = NSMakeSize(symbol.size.width * fit, symbol.size.height * fit);
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGContextRef context = CGBitmapContextCreate(image.bits(), size, size, 8, image.bytesPerLine(), space,
                                                     uint32_t(kCGImageAlphaPremultipliedFirst) | uint32_t(kCGBitmapByteOrder32Host));
        CGColorSpaceRelease(space);
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:context flipped:NO];
        [symbol drawInRect:NSMakeRect((size - is.width) / 2, (size - is.height) / 2, is.width, is.height)];
        [NSGraphicsContext restoreGraphicsState];
        // It is black: only its shape stays
        CGContextSetBlendMode(context, kCGBlendModeSourceIn);
        CGContextSetRGBFillColor(context, color.redF(), color.greenF(), color.blueF(), color.alphaF());
        CGContextFillRect(context, CGRectMake(0, 0, size, size));
        CGContextRelease(context);
        return image;
    }
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<MacServices>();
}
