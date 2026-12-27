// ============================================================================
// LibraryModel - Implementation
// ============================================================================

#include "LibraryModel.h"

#include <QCollator>
#include <QLocale>

#include <algorithm>

LibraryModel::LibraryModel(QObject* parent)
    : QAbstractListModel(parent)
{
    NotebookLibrary* library = NotebookLibrary::instance();
    connect(library, &NotebookLibrary::libraryChanged, this, [this] {
        m_old = true;
        read();
        emit foldersChanged();
    });
    connect(library, &NotebookLibrary::thumbnailUpdated, this, [this](const QString& path) {
        ++m_covers[path];
        for (int i = 0; i < count(); ++i) {
            if (m_books[i].bundlePath == path) {
                emit dataChanged(index(i), index(i), {CoverRole});
            }
        }
    });
}

QHash<int, QByteArray> LibraryModel::roleNames() const
{
    return {{PathRole, "path"}, {NameRole, "name"}, {DateRole, "date"},
            {KindRole, "kind"}, {StarRole, "star"}, {CoverRole, "cover"}};
}

QVariant LibraryModel::data(const QModelIndex& index, int role) const
{
    if (index.row() < 0 || index.row() >= count()) {
        return {};
    }
    const NotebookInfo& book = m_books[index.row()];
    switch (role) {
    case PathRole:
        return book.bundlePath;
    case NameRole:
        return book.displayName();
    case DateRole: {
        const QDateTime when = book.lastAccessed.isValid() ? book.lastAccessed : book.lastModified;
        const QLocale locale;
        return when.date() == QDate::currentDate() ? locale.toString(when.time(), QLocale::ShortFormat)
                                                   : locale.toString(when.date(), QLocale::ShortFormat);
    }
    case KindRole:
        return book.isEdgeless   ? QStringLiteral("canvas")
               : book.isPdfBased ? QStringLiteral("pdf")
                                 : QStringLiteral("pages");
    case StarRole:
        return book.isStarred;
    case CoverRole: {
        // Asked only for what is seen, as this looks for the file
        const QString file = NotebookLibrary::instance()->thumbnailPathFor(book.bundlePath);
        return QString::number(m_covers.value(book.bundlePath)) + QLatin1Char('/')
            + QString::fromLatin1(file.toUtf8().toBase64(QByteArray::Base64UrlEncoding));
    }
    default:
        return {};
    }
}

void LibraryModel::setPlace(const QString& place)
{
    if (m_place != place || !m_text.isEmpty()) {
        m_place = place;
        m_text.clear();
        m_old = true;
        read();
        emit placeChanged();
    }
}

void LibraryModel::setText(const QString& text)
{
    if (m_text != text) {
        m_text = text;
        m_old = true;
        read();
        emit placeChanged();
    }
}

QStringList LibraryModel::folders() const { return NotebookLibrary::instance()->starredFolders(); }

void LibraryModel::setShown(bool shown)
{
    if (m_shown != shown) {
        m_shown = shown;
        read();
        emit shownChanged();
    }
}

void LibraryModel::setStar(const QString& path, bool on)
{
    NotebookLibrary::instance()->setStarred(path, on);
}

void LibraryModel::read()
{
    if (!m_shown || !m_old) {
        return;
    }
    m_old = false;
    const NotebookLibrary& library = *NotebookLibrary::instance();
    QList<NotebookInfo> books;
    if (!m_text.trimmed().isEmpty()) {
        books = library.search(m_text.trimmed());
    } else if (m_place == QLatin1String("star") || m_place.startsWith(QLatin1String("folder:"))) {
        const QString folder = m_place.section(QLatin1Char(':'), 1);
        for (const NotebookInfo& book : library.starredNotebooks()) {
            if (folder.isEmpty() || book.starredFolder == folder) {
                books += book;
            }
        }
    } else {
        books = library.recentNotebooks();
        if (m_place == QLatin1String("all")) {
            QCollator byName;
            byName.setNumericMode(true);
            byName.setCaseSensitivity(Qt::CaseInsensitive);
            std::stable_sort(books.begin(), books.end(), [&byName](const NotebookInfo& a, const NotebookInfo& b) {
                return byName.compare(a.displayName(), b.displayName()) < 0;
            });
        }
    }

    // The list stays where it is if it holds the same notebooks
    const bool same = std::equal(books.cbegin(), books.cend(), m_books.cbegin(), m_books.cend(),
                                 [](const NotebookInfo& a, const NotebookInfo& b) { return a.bundlePath == b.bundlePath; });
    if (same) {
        m_books = books;
        if (!m_books.isEmpty()) {
            emit dataChanged(index(0), index(count() - 1));
        }
        return;
    }
    beginResetModel();
    m_books = books;
    endResetModel();
    emit countChanged();
}
