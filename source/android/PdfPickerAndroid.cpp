// ============================================================================
// PdfPickerAndroid - Implementation
// ============================================================================

#include "PdfPickerAndroid.h"

#ifdef Q_OS_ANDROID

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QJniEnvironment>
#include <QJniObject>
#include <QStandardPaths>

#include <jni.h>

#include <utility>

namespace {

/// Who asked last. Qt's thread only. Somebody who asked before has turned away from the picker.
PdfPickerAndroid::Picked s_done;

/// From Android's thread. Nothing was chosen if @p path is empty.
void answer(const QString& path)
{
    QMetaObject::invokeMethod(qApp, [path] {
        const PdfPickerAndroid::Picked done = std::exchange(s_done, nullptr);
        if (done && !path.isEmpty()) {
            done(path);
        }
    }, Qt::QueuedConnection);
}

} // namespace

// From PdfFileHelper.java, which has copied the file while it was allowed to read it
extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_PdfFileHelper_onPdfFilePicked(JNIEnv*, jclass, jstring path)
{
    answer(QJniObject(path).toString());
}

extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_PdfFileHelper_onPdfPickCancelled(JNIEnv*, jclass)
{
    answer(QString());
}

void PdfPickerAndroid::pickPdfFile(const Picked& done)
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/pdfs");
    QDir().mkpath(folder);
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        qWarning() << "PdfPickerAndroid: no activity";
        return;
    }
    s_done = done;
    QJniObject::callStaticMethod<void>("org/speedynote/app/PdfFileHelper", "pickPdfFile",
                                       "(Landroid/app/Activity;Ljava/lang/String;)V", activity.object(),
                                       QJniObject::fromString(folder).object<jstring>());
    if (QJniEnvironment().checkAndClearExceptions()) {
        qWarning() << "PdfPickerAndroid: the picker can't be opened";
        s_done = nullptr;
    }
}

#endif // Q_OS_ANDROID
