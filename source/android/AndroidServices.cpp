// ============================================================================
// AndroidServices - What SpeedyNoteActivity.java and the helpers know
// ============================================================================

#include "AndroidShareHelper.h"
#include "PdfPickerAndroid.h"
#include "SnbxPickerAndroid.h"
#include "../platform/AppPalette.h"
#include "../platform/PlatformServices.h"
#include "../viewport/CanvasHost.h"

#include <QApplication>
#include <QCursor>
#include <QDebug>
#include <QFont>
#include <QFutureWatcher>
#include <QImage>
#include <QJniEnvironment>
#include <QJniObject>
#include <QKeyEvent>
#include <QLocale>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrent>

namespace {

constexpr const char* kActivity = "org/speedynote/app/SpeedyNoteActivity";

/// Back never reaches the window: Qt would put the app in the background.
class BackFilter final : public QObject
{
public:
    explicit BackFilter(PlatformServices& services) : m_services(services) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        const QEvent::Type type = event->type();
        if ((type != QEvent::KeyPress && type != QEvent::KeyRelease)
            || static_cast<QKeyEvent*>(event)->key() != Qt::Key_Back) {
            return QObject::eventFilter(watched, event);
        }
        // Later, because Android's UI thread waits for this event, and going back may
        // open a question. Once, because Qt may offer the event to two windows.
        if (type == QEvent::KeyRelease && !m_pending) {
            m_pending = true;
            QTimer::singleShot(0, this, [this] {
                m_pending = false;
                emit m_services.backPressed();
            });
        }
        event->accept();
        return true;
    }

private:
    PlatformServices& m_services;
    bool m_pending = false;
};

class AndroidServices final : public PlatformServices
{
public:
    void start(QApplication& app) override
    {
        for (const auto where : {QStandardPaths::AppDataLocation, QStandardPaths::DocumentsLocation,
                                 QStandardPaths::DownloadLocation, QStandardPaths::CacheLocation}) {
            qDebug() << QStandardPaths::displayName(where) << QStandardPaths::writableLocation(where);
        }

        app.setStyle(QStringLiteral("Fusion"));
        app.setFont(font());
        app.installEventFilter(&m_back);
    }

    void applyLook(bool dark) override
    {
        usePalette(dark ? AppPalette::dark() : AppPalette::light(QColor(0xcf, 0xff, 0xf5), Qt::black));
    }

    QColor accent() const override
    {
        // Android 12: made from the wallpaper
        const jint argb = QJniObject::callStaticMethod<jint>(kActivity, "getAccentColor", "()I");
        return argb ? QColor(QRgb(argb)) : QColor();
    }

    void setWindowColor(const QColor& color, bool dark, bool follows) override
    {
        QJniObject::callStaticMethod<void>(kActivity, "setWindowColor", "(IZZ)V", jint(color.rgba()),
                                           jboolean(dark), jboolean(follows));
    }

    /// The page goes on under the bars of the system. The bars get no colour of their own.
    Qt::WindowFlags windowFlags() const override { return Qt::ExpandedClientAreaHint | Qt::NoTitleBarBackgroundHint; }

    bool canKeepAwake() const override { return true; }

    void keepAwake(bool on) override
    {
        QJniObject::callStaticMethod<void>(kActivity, "keepAwake", "(Z)V", jboolean(on));
    }

    Power power() const override
    {
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        const auto service = [&context](const char* name) {
            return context.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
                                            QJniObject::fromString(QLatin1String(name)).object<jstring>());
        };
        Power power;
        if (const QJniObject battery = service("batterymanager"); battery.isValid()) {
            constexpr jint kCapacity = 4;  // BATTERY_PROPERTY_CAPACITY
            const jint percent = battery.callMethod<jint>("getIntProperty", "(I)I", kCapacity);
            power.percent = percent >= 0 && percent <= 100 ? percent : -1;
            power.plugged = battery.callMethod<jboolean>("isCharging", "()Z");
        }
        if (const QJniObject saver = service("power"); saver.isValid()) {
            power.saving = saver.callMethod<jboolean>("isPowerSaveMode", "()Z");
        }
        return power;
    }

    bool isNetworkMetered() const override
    {
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        const QJniObject network = context.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
                                                            QJniObject::fromString(QStringLiteral("connectivity")).object<jstring>());
        QJniEnvironment env;
        const bool metered = network.isValid() && network.callMethod<jboolean>("isActiveNetworkMetered", "()Z");
        return !env.checkAndClearExceptions() && metered;
    }

    void tick() override { QJniObject::callStaticMethod<void>(kActivity, "tick", "()V"); }

    void makesRoomForKeyboard() override
    {
        QJniObject::callStaticMethod<void>(kActivity, "makesRoomForKeyboard", "()V");
    }

    bool toBackground() override
    {
        QJniObject::callStaticMethod<void>(kActivity, "toBackground", "()V");
        return true;
    }

    // ===== Files =====

    /// The activity keeps what it was asked to open until somebody takes it.
    void takeFiles() override
    {
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive) {
                takeOne();
            }
        });
        takeOne();
    }

    bool canShare() const override { return true; }

    void share(const QStringList& files, const QString& mimeType, const QString& title) override
    {
        AndroidShareHelper::shareMultipleFiles(files, mimeType, title);
    }

    void pickPdf(const QString&, const QString&, const Picked& done) override
    {
        PdfPickerAndroid::pickPdfFile([done](const QString& file) { done(file, QString()); });
    }

    void pickNotebooks(const PickedNotebooks& done) override
    {
        SnbxPickerAndroid::pickSnbxFiles([done](const QStringList& files) { done(files); });
    }

    void pickFiles(const QString&, const QString&, const QStringList& suffixes, const PickedFiles& done) override
    {
        SnbxPickerAndroid::pickFiles(suffixes, [done](const QStringList& files) { done(files, true); });
    }

    // ===== Touch and pen =====

    InputSystem::Fingers fingers() const override
    {
        InputSystem::Fingers now;
        now.count = int(QJniObject::callStaticMethod<jint>(kActivity, "getNativeTouchCount", "()I"));
        now.ageMs = qint64(QJniObject::callStaticMethod<jlong>(kActivity, "getTimeSinceLastTouch", "()J"));
        return now;
    }

    bool fingerPositions(const CanvasHost& canvas, QPointF& first, QPointF& second) const override
    {
        const QJniObject array = QJniObject::callStaticObjectMethod(kActivity, "getNativeTouchPositions", "()[F");
        if (!array.isValid()) {
            return false;
        }
        QJniEnvironment env;
        const auto floats = array.object<jfloatArray>();
        if (env->GetArrayLength(floats) < 4) {
            return false;
        }
        jfloat at[4] = {};  // x1, y1, x2, y2 in physical pixels of the screen
        env->GetFloatArrayRegion(floats, 0, 4, at);

        const QPointF origin = canvas.canvasToGlobal(QPointF(0, 0));
        const qreal dpr = canvas.canvasDpr();
        first = QPointF(at[0], at[1]) / dpr - origin;
        second = QPointF(at[2], at[3]) / dpr - origin;
        return true;
    }

    /// Qt doesn't pass on that Android calls the tool an eraser (BUG-A008).
    /// Looking the method up takes 20-50 ms on slow devices. That happens once,
    /// while the pen still hovers.
    bool penIsEraser() const override
    {
        static jclass activity = nullptr;
        static jmethodID method = nullptr;
        QJniEnvironment env;
        if (static bool lookedUp = false; !lookedUp) {
            lookedUp = true;
            if (jclass local = env->FindClass(kActivity)) {
                activity = static_cast<jclass>(env->NewGlobalRef(local));
                method = env->GetStaticMethodID(activity, "isEraserToolActive", "()Z");
                env->DeleteLocalRef(local);
            }
        }
        return method && env->CallStaticBooleanMethod(activity, method);
    }

    /// Qt has no cursors on Android. A picture is needed, so only the tools' dots.
    void setPointer(const QCursor* cursor) override
    {
        const QImage image = cursor ? cursor->pixmap().toImage().convertToFormat(QImage::Format_ARGB32)
                                    : QImage();
        QJniEnvironment env;
        jintArray pixels = nullptr;
        if (!image.isNull()) {
            pixels = env->NewIntArray(image.width() * image.height());
            env->SetIntArrayRegion(pixels, 0, image.width() * image.height(),
                                   reinterpret_cast<const jint*>(image.constBits()));
        }
        QJniObject::callStaticMethod<void>(kActivity, "setPointer", "([II)V", pixels, jint(image.width()));
        if (pixels) {
            env->DeleteLocalRef(pixels);
        }
    }

private:
    BackFilter m_back{*this};
    bool m_taking = false;

    void takeOne()
    {
        if (m_taking || !QJniObject::callStaticMethod<jboolean>(kActivity, "isGivenFile", "()Z")) {
            return;
        }
        m_taking = true;
        emit fileComing();
        const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        auto* copied = new QFutureWatcher<QString>(this);
        connect(copied, &QFutureWatcherBase::finished, this, [this, copied] {
            const QString path = copied->result();
            copied->deleteLater();
            m_taking = false;
            emit fileGiven(path);
            takeOne();
        });
        // It may come from a server
        copied->setFuture(QtConcurrent::run([data, cache] {
            return QJniObject::callStaticObjectMethod(
                       kActivity, "takeGivenFile", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                       QJniObject::fromString(data + QStringLiteral("/pdfs")).object<jstring>(),
                       QJniObject::fromString(cache + QStringLiteral("/given")).object<jstring>())
                .toString();
        }));
    }

    /// Qt doesn't choose Android's fonts by language, which mixes Chinese,
    /// Japanese and Korean forms of the same characters. The first font that has
    /// a character wins.
    static QFont font()
    {
        const QString locale = QLocale::system().name();
        QStringList families{QStringLiteral("Roboto")};
        const auto add = [&families](const char* region, bool sourceHan = true) {
            const QString suffix = QLatin1String(region);
            families << QStringLiteral("Noto Sans CJK ") + suffix << QStringLiteral("Noto Sans ") + suffix;
            if (sourceHan) {
                families << QStringLiteral("Source Han Sans ") + suffix;
            }
        };
        if (locale.startsWith(QLatin1String("zh_TW")) || locale.startsWith(QLatin1String("zh_HK"))
            || locale.startsWith(QLatin1String("zh_Hant"))) {
            add("TC");
        } else if (locale.startsWith(QLatin1String("ja"))) {
            add("JP");
        } else if (locale.startsWith(QLatin1String("ko"))) {
            add("KR");
        } else {
            add("SC", locale.startsWith(QLatin1String("zh")));
        }
        families << QStringLiteral("Droid Sans Fallback");

        QFont font(QStringLiteral("Roboto"), 14);  // larger than on a desktop, for fingers
        font.setStyleHint(QFont::SansSerif);
        font.setFamilies(families);
        return font;
    }
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<AndroidServices>();
}
