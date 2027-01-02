// ============================================================================
// SnbxPickerAndroid - Implementation
// ============================================================================

#include "SnbxPickerAndroid.h"

#ifdef Q_OS_ANDROID

#include "../platform/PlatformServices.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJniEnvironment>
#include <QJniObject>
#include <QStandardPaths>

#include <jni.h>

#include <utility>

namespace {

/// Who asked last. Qt's thread only.
SnbxPickerAndroid::Picked s_done;
bool s_copying = false;

/// From Android's thread. Nothing was chosen if there are no @p paths.
void answer(const QStringList& paths)
{
    QMetaObject::invokeMethod(qApp, [paths] {
        const SnbxPickerAndroid::Picked done = std::exchange(s_done, nullptr);
        if (std::exchange(s_copying, false)) {
            emit PlatformServices::instance().filePicked();
        }
        if (done && !paths.isEmpty()) {
            done(paths);
        }
    }, Qt::QueuedConnection);
}

} // namespace

// From ImportHelper.java, which has copied the files while it was allowed to read them
/// It may come from a server
extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_ImportHelper_onCopying(JNIEnv*, jclass)
{
    QMetaObject::invokeMethod(qApp, [] {
        s_copying = true;
        emit PlatformServices::instance().fileComing();
    }, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_ImportHelper_onPackageFilesPicked(JNIEnv* env, jclass, jobjectArray paths)
{
    QStringList files;
    for (jsize i = 0; i < env->GetArrayLength(paths); ++i) {
        const jobject path = env->GetObjectArrayElement(paths, i);
        files.append(QJniObject(path).toString());
        env->DeleteLocalRef(path);
    }
    answer(files);
}

extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_ImportHelper_onPackagePickCancelled(JNIEnv*, jclass)
{
    answer({});
}

void SnbxPickerAndroid::pickSnbxFiles(const Picked& done) { pickFiles({}, done); }

void SnbxPickerAndroid::pickFiles(const QStringList& suffixes, const Picked& done)
{
    const QDir folder(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/imports"));
    QDir().mkpath(folder.path());
    const QStringList left = folder.entryList(QDir::Files);  // of an import that was interrupted
    for (const QString& file : left) {
        QFile::remove(folder.absoluteFilePath(file));
    }
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        qWarning() << "SnbxPickerAndroid: no activity";
        return;
    }
    s_done = done;
    QJniObject::callStaticMethod<void>("org/speedynote/app/ImportHelper", "pickPackageFile",
                                       "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)V", activity.object(),
                                       QJniObject::fromString(folder.path()).object<jstring>(),
                                       QJniObject::fromString(suffixes.join(QLatin1Char(' '))).object<jstring>());
    if (QJniEnvironment().checkAndClearExceptions()) {
        qWarning() << "SnbxPickerAndroid: the picker can't be opened";
        s_done = nullptr;
    }
}

#endif // Q_OS_ANDROID
