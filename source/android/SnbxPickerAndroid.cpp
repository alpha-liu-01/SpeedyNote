// ============================================================================
// SnbxPickerAndroid - Choosing exported notebooks through ImportHelper.java
// ============================================================================

#include "SnbxPickerAndroid.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJniObject>
#include <QStandardPaths>
#include <jni.h>

namespace {
    // Static variables for async package picker result
    static QStringList s_pickedPackagePaths;  // Supports multi-file selection
    static bool s_packagePickerCancelled = false;
    static QEventLoop* s_packagePickerLoop = nullptr;
}

// JNI callback: Called from Java when a single package file is picked and copied
extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_ImportHelper_onPackageFilePicked(JNIEnv *env, jclass /*clazz*/, jstring localPath)
{
    const char* pathChars = env->GetStringUTFChars(localPath, nullptr);
    s_pickedPackagePaths.clear();
    s_pickedPackagePaths.append(QString::fromUtf8(pathChars));
    env->ReleaseStringUTFChars(localPath, pathChars);
    
    s_packagePickerCancelled = false;
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "JNI callback: Package picked -" << s_pickedPackagePaths;
#endif
    
    if (s_packagePickerLoop) {
        s_packagePickerLoop->quit();
    }
}

// JNI callback: Called from Java when multiple package files are picked and copied
extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_ImportHelper_onPackageFilesPicked(JNIEnv *env, jclass /*clazz*/, jobjectArray localPaths)
{
    s_pickedPackagePaths.clear();
    
    int count = env->GetArrayLength(localPaths);
    for (int i = 0; i < count; i++) {
        jstring jPath = (jstring)env->GetObjectArrayElement(localPaths, i);
        const char* pathChars = env->GetStringUTFChars(jPath, nullptr);
        s_pickedPackagePaths.append(QString::fromUtf8(pathChars));
        env->ReleaseStringUTFChars(jPath, pathChars);
        env->DeleteLocalRef(jPath);
    }
    
    s_packagePickerCancelled = false;
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "JNI callback: Multiple packages picked -" << s_pickedPackagePaths.size() << "files";
#endif
    
    if (s_packagePickerLoop) {
        s_packagePickerLoop->quit();
    }
}

// JNI callback: Called from Java when package picking is cancelled or fails
extern "C" JNIEXPORT void JNICALL
Java_org_speedynote_app_ImportHelper_onPackagePickCancelled(JNIEnv * /*env*/, jclass /*clazz*/)
{
    s_pickedPackagePaths.clear();
    s_packagePickerCancelled = true;
#ifdef SPEEDYNOTE_DEBUG
    qDebug() << "JNI callback: Package pick cancelled";
#endif
    
    if (s_packagePickerLoop) {
        s_packagePickerLoop->quit();
    }
}

// Helper function to pick .snbx package file(s) on Android via SAF
// Supports multi-file selection (Phase 3: Batch Import)
QStringList SnbxPickerAndroid::pickSnbxFiles()
{
    // Reset state
    s_pickedPackagePaths.clear();
    s_packagePickerCancelled = false;
    
    // Get the destination directory for imported packages
    QString destDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/imports";
    QDir().mkpath(destDir);
    
    // Clean up any leftover files from previous failed/interrupted imports
    // This prevents disk space leaks from accumulated import failures
    QDir importsDir(destDir);
    for (const QString& entry : importsDir.entryList(QDir::Files | QDir::NoDotAndDotDot)) {
        QString filePath = importsDir.absoluteFilePath(entry);
        QFile::remove(filePath);
#ifdef SPEEDYNOTE_DEBUG
        qDebug() << "SnbxPickerAndroid: Cleaned up old import:" << filePath;
#endif
    }
    
    // Get the Activity
    QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid()) {
        qWarning() << "SnbxPickerAndroid: Failed to get Android context";
        return QStringList();
    }
    
    // Call ImportHelper.pickPackageFile(activity, destDir)
    // Java side now enables EXTRA_ALLOW_MULTIPLE for multi-file selection
    QJniObject::callStaticMethod<void>(
        "org/speedynote/app/ImportHelper",
        "pickPackageFile",
        "(Landroid/app/Activity;Ljava/lang/String;)V",
        activity.object<jobject>(),
        QJniObject::fromString(destDir).object<jstring>()
    );
    
    // Wait for the result (file picker is async)
    QEventLoop loop;
    s_packagePickerLoop = &loop;
    loop.exec();
    s_packagePickerLoop = nullptr;
    
    if (s_packagePickerCancelled || s_pickedPackagePaths.isEmpty()) {
        return QStringList();
    }
    
    return s_pickedPackagePaths;
}
