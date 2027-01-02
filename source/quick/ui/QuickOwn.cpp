// ============================================================================
// QuickOwn - Implementation
// ============================================================================

#include "QuickOwn.h"

#include "Talk.h"
#include "../../app/OwnFiles.h"
#include "../../platform/PlatformServices.h"
#include "../../theme/ThemeManager.h"

#include <QCoreApplication>
#include <QFile>
#include <QPointer>

#include <memory>

QuickOwn::QuickOwn(Talk* talk, QObject* parent)
    : QObject(parent)
    , m_talk(talk)
{
    m_disk.setMaxThreadCount(1);
}

QuickOwn::~QuickOwn() { m_disk.waitForDone(); }

QVariantList QuickOwn::rows() const
{
    QVariantList rows;
    const QString now = ThemeManager::instance().style().id();
    const QVector<OwnFiles::Thing> all = OwnFiles::all();
    for (const OwnFiles::Thing& thing : all) {
        rows += QVariantMap{{QStringLiteral("name"), thing.name},
                            {QStringLiteral("style"), thing.isStyle},
                            {QStringLiteral("on"), thing.isStyle && thing.id == now}};
    }
    return rows;
}

void QuickOwn::pick()
{
    PlatformServices::instance().pickFiles(tr("Add fonts and styles"), tr("Fonts and styles"), OwnFiles::suffixes(),
                                           [self = QPointer<QuickOwn>(this)](const QStringList& files, bool copies) {
                                               if (self) {
                                                   self->add(files, copies);
                                               }
                                           });
}

void QuickOwn::add(const QStringList& files, bool copies)
{
    if (files.isEmpty()) {
        return;
    }
    ++m_busy;
    emit busyChanged();
    m_disk.start([this, files, copies] {
        const auto taken = std::make_shared<OwnFiles::Taken>(OwnFiles::take(files));
        for (const QString& file : copies ? files : QStringList()) {
            QFile::remove(file);
        }
        QMetaObject::invokeMethod(this, [this, taken] {
            --m_busy;
            emit busyChanged();
            if (!taken->styles.isEmpty()) {
                ThemeManager::instance().readStyleAgain();
            }
            if (!taken->fonts.isEmpty()) {
                emit fontsChanged();
            }
            emit changed();
            if (!taken->problems.isEmpty()) {
                QStringList shown = taken->problems.mid(0, 6);
                if (taken->problems.size() > shown.size()) {
                    shown += tr("And %n more.", nullptr, int(taken->problems.size() - shown.size()));
                }
                m_talk->tell(taken->fonts.isEmpty() && taken->styles.isEmpty() ? tr("Nothing was added") : tr("Not everything was added"),
                             shown.join(QLatin1Char('\n')));
            }
        }, Qt::QueuedConnection);
    });
}

void QuickOwn::remove(int row)
{
    const QVector<OwnFiles::Thing> all = OwnFiles::all();
    if (row < 0 || row >= all.size()) {
        return;
    }
    const OwnFiles::Thing thing = all[row];
    m_talk->ask(tr("Remove \"%1\"?").arg(thing.name),
                thing.isStyle ? tr("If it is in use, SpeedyNote gets its usual style again.")
                              : tr("Text that uses this font is shown in another one until you add it again."),
                {tr("Remove"), QCoreApplication::translate("QPlatformTheme", "Cancel")}, [this, thing](int button) {
                    if (button != 0) {
                        return;
                    }
                    const bool gone = OwnFiles::remove(thing);
                    if (thing.isStyle) {
                        ThemeManager::instance().readStyleAgain();
                    } else {
                        emit fontsChanged();
                    }
                    emit changed();
                    if (!gone) {
                        m_talk->tell(tr("\"%1\" can't be deleted").arg(thing.name), tr("It will be there again after the next start."));
                    }
                }, 0);
}
