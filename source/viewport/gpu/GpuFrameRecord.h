#pragma once

// ============================================================================
// GpuFrameRecord - are GPU frames still what they were? (R3 Q7.1 C, R4 4.11)
// ============================================================================
// GpuGoldenCompare lets small differences pass, because two rasterisers never
// agree. So a change of the GPU renderer that shifts every edge a little goes
// unnoticed there. This one compares its frames with those it drew before, to the
// byte: one digest per frame, in tests/viewport/golden/gpu/<api>.txt.
//
// That only works on the same device, Qt and fonts. The file says which device it
// was recorded on, and on others nothing is compared. See the README there.
// ============================================================================

#include <algorithm>

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLockFile>
#include <QMap>
#include <QSaveFile>
#include <QString>

#include <cstdio>

class GpuFrameRecord {
public:
    /// @p device: "<api> / <name>". Frames are recorded instead of compared with
    /// SPEEDYNOTE_GEN_GOLDEN=1.
    explicit GpuFrameRecord(const QString& device)
        : m_device(QStringLiteral("%1, Qt %2").arg(device, QLatin1String(qVersion())))
        , m_recording(qEnvironmentVariableIntValue("SPEEDYNOTE_GEN_GOLDEN") != 0)
    {
        QString dir = qEnvironmentVariable("SPEEDYNOTE_GOLDEN_DIR");
#ifdef SPEEDYNOTE_SOURCE_DIR
        if (dir.isEmpty()) {
            dir = QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/viewport/golden");
        }
#endif
        m_file = QStringLiteral("%1/gpu/%2.txt")
                     .arg(dir, device.section(QStringLiteral(" / "), 0, 0).toLower());
        QString recordedOn;
        m_known = read(&recordedOn);
        // At another place in a larger target edges are rounded in another way
        const bool inPart = qEnvironmentVariableIntValue("SPEEDYNOTE_GPU_TEST_PART") != 0;
        m_comparing = !m_recording && !inPart && recordedOn == m_device;
        if (!m_recording && !m_comparing) {
            printf("  frames are not compared with earlier ones: %s\n",
                   inPart ? "they are parts of a larger one"
                   : recordedOn.isEmpty() ? "none recorded for this API"
                                        : qPrintable("recorded on " + recordedOn));
        }
    }

    /// One colour everywhere: comparing that says nothing.
    static bool isBlank(const QImage& frame)
    {
        const QImage image = frame.convertToFormat(QImage::Format_RGB32);
        const QRgb first = image.pixel(0, 0);
        for (int y = 0; y < image.height(); ++y) {
            const auto* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            if (std::any_of(line, line + image.width(), [first](QRgb c) { return c != first; })) {
                return false;
            }
        }
        return true;
    }

    /// False if @p frame is not what it was. Only at whole device pixel ratios,
    /// as the goldens of the CPU renderer.
    bool check(const char* scene, const QImage& frame)
    {
        const QByteArray what(scene);
        const bool mayBe = what.startsWith("empty") || what.startsWith("pdf_nothing_yet") || what.startsWith("pdf_missing");
        if (!mayBe && isBlank(frame)) {
            printf("  FAIL %s: nothing is on it\n", scene);
            ++m_changed;
            m_blank = true;
            return false;
        }
        const qreal dpr = frame.devicePixelRatio();
        if (dpr != qRound(dpr) || (!m_recording && !m_comparing)) {
            return true;
        }
        QByteArray name = scene;
        name.replace(' ', '_');
        name += '@' + QByteArray::number(qRound(dpr)) + 'x';
        const QByteArray now = digest(frame);
        if (m_recording) {
            m_new.insert(name, now);
            return true;
        }
        ++m_compared;
        const QByteArray before = m_known.value(name);
        if (before == now) {
            return true;
        }
        printf("  FAIL %s: %s\n", name.constData(),
               before.isEmpty() ? "no such frame was recorded" : "not the frame it was");
        ++m_changed;
        return false;
    }

    /// Reports, and writes what was recorded. Parts of the suite run side by side
    /// and share the file.
    bool finish()
    {
        if (m_blank) {
            printf("  FAIL there are scenes with nothing on them\n");
            return false;
        }
        if (m_comparing) {
            printf("  %s %d of %d frames are what they were\n", m_changed ? "FAIL" : "PASS",
                   m_compared - m_changed, m_compared);
            return m_changed == 0;
        }
        if (!m_recording) {
            return true;
        }
        QDir().mkpath(QFileInfo(m_file).path());
        QLockFile lock(m_file + QStringLiteral(".lock"));
        lock.lock();
        QString recordedOn;
        QMap<QByteArray, QByteArray> all = read(&recordedOn);
        if (recordedOn != m_device) {
            all.clear();
        }
        for (auto it = m_new.cbegin(); it != m_new.cend(); ++it) {
            all.insert(it.key(), it.value());
        }
        QSaveFile file(m_file);
        bool ok = file.open(QIODevice::WriteOnly);
        if (ok) {
            file.write("# " + m_device.toUtf8() + '\n');
            for (auto it = all.cbegin(); it != all.cend(); ++it) {
                file.write(it.value() + ' ' + it.key() + '\n');
            }
            ok = file.commit();
        }
        printf("  %s %d frames recorded in %s\n", ok ? "PASS" : "FAIL", int(m_new.size()),
               qPrintable(m_file));
        return ok;
    }

private:
    static QByteArray digest(const QImage& frame)
    {
        const QImage image = frame.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        QCryptographicHash hash(QCryptographicHash::Sha1);
        hash.addData(QByteArray::number(image.width()) + 'x' + QByteArray::number(image.height()));
        for (int y = 0; y < image.height(); ++y) {
            hash.addData(QByteArrayView(image.constScanLine(y), 4 * image.width()));
        }
        return hash.result().toHex().left(20);
    }

    QMap<QByteArray, QByteArray> read(QString* recordedOn) const
    {
        QMap<QByteArray, QByteArray> frames;
        QFile file(m_file);
        if (!file.open(QIODevice::ReadOnly)) {
            return frames;
        }
        *recordedOn = QString::fromUtf8(file.readLine().mid(2).trimmed());
        while (!file.atEnd()) {
            const QList<QByteArray> line = file.readLine().trimmed().split(' ');
            if (line.size() == 2) {
                frames.insert(line.at(1), line.at(0));
            }
        }
        return frames;
    }

    QString m_device, m_file;
    bool m_recording = false, m_comparing = false, m_blank = false;
    QMap<QByteArray, QByteArray> m_known, m_new;  ///< Digests by frame
    int m_compared = 0, m_changed = 0;
};
