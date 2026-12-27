#include "IOSPlatformHelper.h"
#include "../platform/AppPalette.h"

#ifdef Q_OS_IOS

#include <QApplication>
#include <QEvent>
#include <QFont>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QWidget>

#import <UIKit/UIKit.h>
#import <objc/runtime.h>

namespace IOSPlatformHelper {

bool isDarkMode()
{
    UITraitCollection *tc = [UITraitCollection currentTraitCollection];
    return tc.userInterfaceStyle == UIUserInterfaceStyleDark;
}

void applyPalette(QApplication& app)
{
    app.setStyle("Fusion");
    app.setPalette(isDarkMode() ? AppPalette::dark() : AppPalette::light(QColor(0, 120, 215), Qt::white));
}

void applyFonts(QApplication& app)
{
    QString locale = QLocale::system().name();

    UIFont *sysFont = [UIFont systemFontOfSize:14];
    QString sysFontName = QString::fromNSString(sysFont.familyName);

    QFont font(sysFontName, 14);
    font.setStyleHint(QFont::SansSerif);

    if (locale.startsWith("zh_CN") || locale.startsWith("zh_Hans")) {
        font.setFamilies({sysFontName, "PingFang SC",
                          "Heiti SC", "STHeitiSC-Light"});
    } else if (locale.startsWith("zh_TW") || locale.startsWith("zh_HK") || locale.startsWith("zh_Hant")) {
        font.setFamilies({sysFontName, "PingFang TC",
                          "Heiti TC", "STHeitiTC-Light"});
    } else if (locale.startsWith("ja")) {
        font.setFamilies({sysFontName, "Hiragino Sans",
                          "Hiragino Kaku Gothic ProN"});
    } else if (locale.startsWith("ko")) {
        font.setFamilies({sysFontName, "Apple SD Gothic Neo"});
    } else {
        font.setFamilies({sysFontName, "PingFang SC"});
    }

    app.setFont(font);
}

static bool s_swizzled = false;

void disableEditMenuOverlay()
{
    if (s_swizzled)
        return;

    Class cls = NSClassFromString(@"QIOSTapRecognizer");
    if (!cls) {
        #ifdef SPEEDYNOTE_DEBUG
        fprintf(stderr, "[IOSPlatformHelper] QIOSTapRecognizer class not found, skipping\n");
        #endif
        return;
    }

    // Swizzle touchesEnded:withEvent: to a no-op. This is permanent —
    // no matter how many times Qt re-adds the recognizer to new views,
    // its dangerous async block (which captures a stale QPlatformWindow*)
    // will never be dispatched.
    SEL sel = @selector(touchesEnded:withEvent:);
    Method m = class_getInstanceMethod(cls, sel);
    if (!m) {
        #ifdef SPEEDYNOTE_DEBUG
        fprintf(stderr, "[IOSPlatformHelper] touchesEnded:withEvent: not found on QIOSTapRecognizer\n");
        #endif
        return;
    }

    IMP noop = imp_implementationWithBlock(^(id, NSSet<UITouch *> *, UIEvent *) {});
    method_setImplementation(m, noop);
    s_swizzled = true;
    #ifdef SPEEDYNOTE_DEBUG
    fprintf(stderr, "[IOSPlatformHelper] swizzled QIOSTapRecognizer touchesEnded:withEvent: to no-op\n");
    #endif
}

// ============================================================================
// Keyboard filter — prevent the virtual keyboard from appearing on non-text
// widgets.  Qt's iOS plugin creates a UITextInput responder for every focused
// QWidget, so iOS shows the keyboard on every tap.  We intercept FocusIn and
// mark non-text widgets as not needing input methods.
// ============================================================================

class IOSKeyboardFilter : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *obj, QEvent *event) override
    {
        if (event->type() == QEvent::FocusIn) {
            if (auto *w = qobject_cast<QWidget *>(obj)) {
                if (!isTextInputWidget(w))
                    w->setAttribute(Qt::WA_InputMethodEnabled, false);
            }
        }
        return false;
    }

private:
    static bool isTextInputWidget(QWidget *w)
    {
        return qobject_cast<QLineEdit *>(w) ||
               qobject_cast<QTextEdit *>(w) ||
               qobject_cast<QPlainTextEdit *>(w);
    }
};

void installKeyboardFilter(QApplication& app)
{
    static IOSKeyboardFilter *filter = nullptr;
    if (!filter) {
        filter = new IOSKeyboardFilter(&app);
        app.installEventFilter(filter);
        fprintf(stderr, "[IOSPlatformHelper] keyboard filter installed\n");
    }
}

} // namespace IOSPlatformHelper

#endif // Q_OS_IOS
