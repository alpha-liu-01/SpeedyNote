#pragma once

// ============================================================================
// QuickOwn - `Own` in QML: fonts and styles that the user has added (OwnFiles)
// ============================================================================
// The sheet with them (Sheet_own.qml) is the only way to them on Android and iPad, where nobody
// gets to the folders of the app. Files are read in the background; what was added is there at
// once, also for text that has waited for its font.
// ============================================================================

#include <QObject>
#include <QStringList>
#include <QThreadPool>
#include <QVariantList>

class Talk;

class QuickOwn final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ isBusy NOTIFY busyChanged)

public:
    QuickOwn(Talk* talk, QObject* parent);
    ~QuickOwn() override;

    /// `name`, `style` (or else a font) and `on` (it is the style in use)
    Q_INVOKABLE QVariantList rows() const;
    /// Lets the user choose files.
    Q_INVOKABLE void pick();
    /// Asks first.
    Q_INVOKABLE void remove(int row);

    void add(const QStringList& files, bool copies);
    bool isBusy() const { return m_busy > 0; }

signals:
    void changed();
    void busyChanged();
    void fontsChanged();

private:
    Talk* m_talk;
    QThreadPool m_disk;  ///< One thing after the other
    int m_busy = 0;
};
