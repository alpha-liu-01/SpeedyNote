#pragma once

// ============================================================================
// OwnFiles - fonts and styles that somebody adds to the app, and takes away again
// ============================================================================
// They lie in two folders of the app's data (HandFonts, Style), where people can put them by
// hand if they get there. On Android and iPad nobody does. So take() sorts what was chosen: font
// files, the style.json of a style, or a zip with any number of both, as they are downloaded.
//
// What is in a file decides, and nothing of it is trusted: sizes, numbers and names have limits,
// and something that can't be read changes nothing. Page templates will come in the same way.
//
// take() on any thread, one call after the other. The rest belongs to the GUI thread.
// ============================================================================

#include <QCoreApplication>
#include <QString>
#include <QStringList>
#include <QVector>

class OwnFiles
{
    Q_DECLARE_TR_FUNCTIONS(OwnFiles)

public:
    struct Taken {
        QStringList fonts;     ///< Families
        QStringList styles;    ///< Ids
        QStringList problems;  ///< For the user, a line for each file
    };
    /// Of files to choose from, without the dot
    static QStringList suffixes();
    static Taken take(const QStringList& files);

    struct Thing {
        bool isStyle = false;
        QString id;          ///< Of a style
        QString name;
        QStringList files;   ///< Of a style: its folder
    };
    /// What is there now, the styles first
    static QVector<Thing> all();
    /// Into the system's bin, if it has one. Settings that name it are as if nobody had chosen.
    static bool remove(const Thing& thing);

private:
    struct Found;
    static void takeZip(const QString& file, const QString& work, Taken& taken);
    static bool addStyle(const QByteArray& json, const QVector<Found>& icons, const QString& id, const QString& work, Taken& taken);
    static bool addFont(const QString& file, const QString& name, Taken& taken);
    static QString idFrom(const QString& name);
};
