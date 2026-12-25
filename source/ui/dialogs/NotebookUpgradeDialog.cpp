// ============================================================================
// NotebookUpgradeDialog - Implementation
// ============================================================================

#include "NotebookUpgradeDialog.h"

#include "../../core/DeviceStore.h"
#include "../../core/Document.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QLocale>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QtConcurrent>

namespace {

struct Text {
    Q_DECLARE_TR_FUNCTIONS(NotebookUpgradeDialog)
};

constexpr int kShowProgressAfterMs = 400;
constexpr const char* kToldKey = "notebooks/toldAboutUpgrade";

} // namespace

namespace NotebookUpgradeDialog {

bool makeOldCopy(QWidget* parent, Document* doc)
{
    if (!doc->needsOldCopy()) {
        return true;
    }
    NotebookUpgrade::Progress progress;
    QFutureWatcher<bool> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<bool>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&] { return doc->makeOldCopy(&progress); }));

    // Nobody may draw or close the window meanwhile, so at first no input is taken
    QTimer::singleShot(kShowProgressAfterMs, &loop, &QEventLoop::quit);
    if (!watcher.isFinished()) {
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    if (!watcher.isFinished()) {
        QProgressDialog dialog(Text::tr("Keeping a copy of \"%1\" for SpeedyNote 1.x…").arg(doc->displayName()),
                               Text::tr("Cancel"), 0, 1000, parent);
        dialog.setWindowModality(Qt::ApplicationModal);
        dialog.setMinimumDuration(0);
        dialog.setAutoClose(false);
        dialog.setAutoReset(false);
        QObject::connect(&dialog, &QProgressDialog::canceled, [&] { progress.cancel = true; });
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &dialog, [&] {
            const qint64 all = progress.allBytes;
            if (all > 0 && !progress.cancel) {
                dialog.setValue(static_cast<int>(qMin<qint64>(999, progress.doneBytes * 1000 / all)));
            }
        });
        poll.start(100);
        dialog.show();
        while (!watcher.isFinished()) {
            loop.exec();
        }
    }

    using Status = NotebookUpgrade::Result::Status;
    const NotebookUpgrade::Result& result = doc->oldCopy();
    if (result.done()) {
        return true;
    }
    if (result.status == Status::Cancelled) {
        return false;
    }
    QMessageBox box(QMessageBox::Warning, Text::tr("No Copy for SpeedyNote 1.x"),
                    result.status == Status::NoSpace
                        ? Text::tr("There is not enough space to keep a copy of \"%1\" as it is now. %2 more are needed.")
                              .arg(doc->displayName(), QLocale().formattedDataSize(result.neededBytes))
                        : Text::tr("A copy of \"%1\" as it is now could not be made.").arg(doc->displayName()),
                    QMessageBox::Cancel, parent);
    box.setInformativeText(
        Text::tr("Saving changes the notebook to the format of SpeedyNote 2. SpeedyNote 1.x can't open it afterwards. "
                 "You can cancel, free some space and save again. Your changes stay open until then."));
    QPushButton* goOn = box.addButton(Text::tr("Save Without a Copy"), QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() != goOn) {
        return false;
    }
    doc->setUpgradeWithoutCopy();
    return true;
}

void tellOnce(QWidget* parent, const QString& name, const NotebookUpgrade::Result& copy)
{
    QSettings settings(QStringLiteral("SpeedyNote"), QStringLiteral("App"));
    if (!copy.done() || settings.value(QLatin1String(kToldKey)).toBool()) {
        return;
    }
    settings.setValue(QLatin1String(kToldKey), true);
    const QString where = copy.insideApp
        ? Text::tr("A copy that SpeedyNote 1.x can open is kept in the app for %n day(s). To get it, long-press the "
                   "notebook in the list and choose \"Share 1.x Copy...\".", nullptr, DeviceStore::kOldCopyDays)
        : Text::tr("A copy that SpeedyNote 1.x can open is in this folder until you delete it:\n%1")
              .arg(QDir::toNativeSeparators(QFileInfo(copy.copy).absolutePath()));
    QMessageBox::information(
        parent, Text::tr("New Notebook Format"),
        Text::tr("SpeedyNote 2 saves notebooks in a new format. SpeedyNote 1.x can't open \"%1\" any more.")
                .arg(name)
            + QStringLiteral("\n\n") + where + QStringLiteral("\n\n")
            + Text::tr("This happens with each older notebook when it is changed for the first time. "
                       "You won't be told again."));
}

} // namespace NotebookUpgradeDialog
