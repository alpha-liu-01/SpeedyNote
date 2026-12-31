// ============================================================================
// LibraryModel - Implementation
// ============================================================================

#include "LibraryModel.h"

#include "../../app/Settings.h"
#include "../../core/NotebookFile.h"
#include "../../library/PlaceNames.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>

#include <algorithm>

namespace {

const QLatin1String kFolder("folder:");
const QLatin1String kMark("mark:");
const QLatin1String kLabel("label:");
const QLatin1String kCategory("category:");
const QLatin1String kRating("rating:");
const QLatin1String kDeleted("deleted");

QString parentOf(const QString& path) { return path.left(qMax(qsizetype(0), path.lastIndexOf(QLatin1Char('/')))); }

bool isSame(const NotebookInfo& a, const NotebookInfo& b) { return a.bundlePath == b.bundlePath; }

} // namespace

LibraryModel::LibraryModel(QObject* parent)
    : SteadyList(parent)
{
    const QStringList open = Settings::get(Option::libraryOpenFolders);
    m_openFolders = QSet<QString>(open.cbegin(), open.cend());

    NotebookLibrary* library = NotebookLibrary::instance();
    connect(library, &NotebookLibrary::libraryChanged, this, &LibraryModel::changed);
    connect(&NotesFolders::instance(), &NotesFolders::changed, this, &LibraryModel::changed);
    connect(library, &NotebookLibrary::thumbnailUpdated, this, &LibraryModel::coverChanged);
    connect(&m_maker, &CoverMaker::made, this, &LibraryModel::coverChanged);
    Settings::instance().onChange(Option::notesFolders, this, [this] {
        m_homes.clear();
        changed();
    });
    Settings::instance().onChange(Option::markNames, this, [this] { changed(); });
    for (const QString& key : {Option::librarySort.key, Option::libraryAsList.key}) {
        connect(&Settings::instance(), &Settings::changed, this, [this, key](const QString& what) {
            if (what == key) {
                m_old = true;
                read(true);
                emit lookChanged();
            }
        });
    }
}

void LibraryModel::coverChanged(const QString& path)
{
    ++m_covers[path];
    for (int i = 0; i < count(); ++i) {
        if (m_books[i].bundlePath == path) {
            emit dataChanged(index(i), index(i), {CoverRole});
        }
    }
}

QHash<int, QByteArray> LibraryModel::roleNames() const
{
    return {{PathRole, "path"},   {NameRole, "name"},   {DateRole, "date"},     {PagesRole, "pages"}, {KindRole, "kind"},
            {MarksRole, "marks"}, {CoverRole, "cover"}, {PickedRole, "picked"}, {LeftRole, "daysLeft"},
            {CategoryRole, "category"}, {RatingRole, "rating"}};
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
        const QDateTime when = book.when();
        const QLocale locale;
        const qint64 days = when.date().daysTo(QDate::currentDate());
        return days == 0 ? locale.toString(when.time(), QLocale::ShortFormat)
             : days == 1 ? tr("Yesterday")
                         : locale.toString(when.date(), QLocale::ShortFormat);
    }
    case PagesRole:
        return book.isEdgeless || book.pages <= 0 ? QString() : tr("%n page(s)", nullptr, book.pages);
    case KindRole:
        return book.isEdgeless   ? QStringLiteral("canvas")
               : book.isPdfBased ? QStringLiteral("pdf")
                                 : QStringLiteral("pages");
    case MarksRole:
        return QVariant::fromValue(book.marks);
    case CategoryRole:
        return book.category;
    case RatingRole:
        return book.rating;
    case PickedRole:
        return m_picked.contains(book.bundlePath);
    case LeftRole:
        return m_place == kDeleted && m_text.isEmpty() ? m_deleted.value(index.row()).daysLeft(QDateTime::currentDateTime()) : -1;
    case CoverRole: {
        // Asked only for what is seen, as this looks for the file
        const_cast<CoverMaker&>(m_maker).want(book);
        const QString file = NotebookLibrary::instance()->thumbnailOf(book.documentId);
        return QString::number(m_covers.value(book.bundlePath)) + QLatin1Char('/')
            + QString::fromLatin1(file.toUtf8().toBase64(QByteArray::Base64UrlEncoding));
    }
    default:
        return {};
    }
}

// ============================================================================
// Where
// ============================================================================

QString LibraryModel::folderOf(const QString& place) { return place.startsWith(kFolder) ? place.mid(kFolder.size()) : QString(); }

QString LibraryModel::newPlace() const { return isInFolder() ? folderOf(m_place) : NotesFolders::main(); }

void LibraryModel::setPlace(const QString& place)
{
    if (m_place == place && m_text.isEmpty()) {
        return;
    }
    m_place = place;
    m_text.clear();
    if (isInFolder()) {
        openUpTo(parentOf(folderOf(place)));
    }
    stopPicking();
    m_old = true;
    read(true);
    emit placeChanged();
    emit placesChanged();  // its name
}

void LibraryModel::setText(const QString& text)
{
    if (m_text != text) {
        m_text = text;
        m_old = true;
        read(true);
        emit placeChanged();
        emit placesChanged();
    }
}

/// In a folder that is deleted as soon as "Undo" is gone. A new notebook mustn't go there.
bool LibraryModel::isGoing(const QString& folder) const
{
    return std::any_of(m_hiddenFolders.cbegin(), m_hiddenFolders.cend(), [&](const QString& gone) { return NotesFolders::isInside(folder, gone); });
}

bool LibraryModel::up(bool byLists)
{
    if (!m_text.isEmpty()) {
        setText(QString());
        return true;
    }
    if (isInFolder()) {
        const QVariantList folders = way();
        setPlace(folders.size() > 1 ? folders[folders.size() - 2].toMap().value(QStringLiteral("id")).toString()
                                    : byLists            ? QStringLiteral("folders")
                                                         : QStringLiteral("all"));
        return true;
    }
    if (m_place.startsWith(kLabel)) {
        setPlace(kMark + QString::number(NotebookFile::kStar));
        return true;
    }
    const bool isList = m_place == QLatin1String("folders") || m_place == QLatin1String("marks");
    if (m_place == QLatin1String("recent") || (m_place == QLatin1String("all") && !byLists)) {
        return false;
    }
    const bool underMarks = m_place.startsWith(kMark) || m_place.startsWith(kCategory) || m_place.startsWith(kRating);
    setPlace(!byLists || isList ? QStringLiteral("recent") : underMarks ? QStringLiteral("marks") : QStringLiteral("folders"));
    return true;
}

QString LibraryModel::title() const
{
    if (!m_text.isEmpty()) {
        return tr("Found");
    }
    if (isInFolder()) {
        const QVariantList folders = way();
        return folders.isEmpty() ? QString() : folders.last().toMap().value(QStringLiteral("name")).toString();
    }
    if (m_place.startsWith(kMark)) {
        return markName(m_place.mid(kMark.size()).toInt());
    }
    if (m_place.startsWith(kLabel)) {
        return m_place.mid(kLabel.size());
    }
    if (m_place.startsWith(kCategory)) {
        return m_place.mid(kCategory.size());
    }
    if (m_place.startsWith(kRating)) {
        return tr("%n star(s)", nullptr, m_place.mid(kRating.size()).toInt());
    }
    return m_place == QLatin1String("recent")  ? tr("Recent")
         : m_place == QLatin1String("other")   ? tr("Other places")
         : m_place == QLatin1String("folders") ? tr("Folders")
         : m_place == QLatin1String("marks")   ? tr("Marks")
         : m_place == kDeleted                 ? tr("Deleted")
                                               : tr("All notebooks");
}

/// Where nobody sees the notes folder in a file manager, being in it is being in no folder.
bool LibraryModel::isNoFolder(const NotesFolders::Folder& folder)
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return folder.depth == 0;
#else
    Q_UNUSED(folder)
    return false;
#endif
}

/// The usual one is called what it is in the file manager.
QString LibraryModel::nameOfFolder(const NotesFolders::Folder& folder)
{
    if (isNoFolder(folder)) {
        return tr("In no folder");
    }
    return folder.name.isEmpty() ? QDir::toNativeSeparators(folder.path) : folder.name;  // a whole drive
}

QVariantList LibraryModel::way() const
{
    QVariantList folders;
    const QString here = folderOf(m_place);
    if (here.isEmpty()) {
        return folders;
    }
    const bool oneRoot = NotesFolders::roots().size() == 1;
    for (const NotesFolders::Folder& folder : NotesFolders::instance().folders()) {
        if (NotesFolders::isInside(here, folder.path) && !(oneRoot && folder.depth == 0)) {
            folders += QVariantMap{{QStringLiteral("id"), placeOf(folder.path)}, {QStringLiteral("name"), nameOfFolder(folder)}};
        }
    }
    return folders;
}

void LibraryModel::toggleFolder(const QString& id)
{
    const QString key = NotesFolders::key(folderOf(id));
    if (!m_openFolders.remove(key)) {
        m_openFolders.insert(key);
    }
    Settings::set(Option::libraryOpenFolders, QStringList(m_openFolders.cbegin(), m_openFolders.cend()));
    readPlaces();
}

void LibraryModel::openUpTo(const QString& folder)
{
    const qsizetype before = m_openFolders.size();
    for (const NotesFolders::Folder& above : NotesFolders::instance().folders()) {
        if (NotesFolders::isInside(folder, above.path)) {
            m_openFolders.insert(NotesFolders::key(above.path));
        }
    }
    if (m_openFolders.size() != before) {
        Settings::set(Option::libraryOpenFolders, QStringList(m_openFolders.cbegin(), m_openFolders.cend()));
        readPlaces();
    }
}

QString LibraryModel::markName(int mark)
{
    if (mark < 1 || mark > NotebookFile::kMarks) {
        return {};
    }
    if (const QString own = Settings::get(Option::markNames).value(mark - 1); !own.isEmpty()) {
        return own;
    }
    const QString names[] = {tr("Red"), tr("Orange"), tr("Starred"), tr("Green"), tr("Blue"), tr("Purple"), tr("Grey")};
    return names[mark - 1];
}

void LibraryModel::setMarkName(int mark, const QString& name)
{
    QStringList names = Settings::get(Option::markNames);
    names.resize(NotebookFile::kMarks);
    if (mark >= 1 && mark <= names.size()) {
        names[mark - 1] = name.trimmed();
        Settings::set(Option::markNames, names);
    }
}

const QString& LibraryModel::homeOf(const NotebookInfo& book) const
{
    const QString folder = parentOf(book.bundlePath);
    auto it = m_homes.constFind(folder);
    if (it == m_homes.cend()) {
        it = m_homes.insert(folder, NotesFolders::rootOf(folder).isEmpty() ? QString() : NotesFolders::key(folder));
    }
    return *it;
}

bool LibraryModel::isHidden(const NotebookInfo& book) const
{
    return book.away || m_hidden.contains(book.bundlePath)
        || (!m_hiddenFolders.isEmpty() && std::any_of(m_hiddenFolders.cbegin(), m_hiddenFolders.cend(), [&](const QString& folder) {
               return NotesFolders::isInside(book.bundlePath, folder);
           }));
}

void LibraryModel::readPlaces()
{
    const QList<NotesFolders::Folder>& folders = NotesFolders::instance().folders();
    QHash<QString, int> counts;
    int marked[NotebookFile::kMarks + 1] = {};
    int rated[NotebookInfo::kStars + 1] = {};
    m_hasCategories = false;
    QHash<QString, int> labels;
    m_others = 0;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (isHidden(book)) {
            continue;
        }
        const QString& home = homeOf(book);
        home.isEmpty() ? ++m_others : ++counts[home];
        for (int mark : book.marks) {
            ++marked[qBound(0, mark, NotebookFile::kMarks)];
        }
        m_hasCategories |= !book.category.isEmpty();
        if (book.rating > 0 && book.rating <= NotebookInfo::kStars) {
            ++rated[book.rating];
        }
        if (book.isStarred && !book.starredFolder.isEmpty()) {
            ++labels[book.starredFolder];
        }
    }

    // Each one is followed by what is in it. From the end, so that those inside are counted before.
    QList<int> all(folders.size(), 0);
    QList<bool> more(folders.size(), false);
    QList<int> sums;  // by depth: of the folders that have been seen so far
    for (qsizetype i = folders.size() - 1; i >= 0; --i) {
        const int depth = folders[i].depth;
        sums.resize(qMax(sums.size(), qsizetype(depth) + 2), 0);
        more[i] = i + 1 < folders.size() && folders[i + 1].depth > depth;
        all[i] = counts.value(NotesFolders::key(folders[i].path)) + std::exchange(sums[depth + 1], 0);
        sums[depth] += all[i];
    }

    const bool oneRoot = NotesFolders::roots().size() == 1;
    const QString here = folderOf(m_place);
    const QString words = m_text.trimmed();
    QList<QVariantMap> tree, whole, inside;
    int closed = -1;        // nothing deeper than this is shown
    int within = -1;        // the depth of the folder that is shown, while in it
    bool hereIsThere = here.isEmpty();
    for (qsizetype i = 0; i < folders.size(); ++i) {
        const NotesFolders::Folder& folder = folders[i];
        if (isGoing(folder.path)) {
            continue;
        }
        const QString key = NotesFolders::key(folder.path);
        const bool open = m_openFolders.contains(key);
        QVariantMap map{{QStringLiteral("id"), placeOf(folder.path)}, {QStringLiteral("name"), nameOfFolder(folder)},
                        {QStringLiteral("count"), all[i]},            {QStringLiteral("depth"), folder.depth},
                        {QStringLiteral("more"), more[i]},            {QStringLiteral("open"), open},
                        {QStringLiteral("there"), folder.there || folder.path == NotesFolders::usual()},      {QStringLiteral("root"), folder.depth == 0}};
        whole += map;
        if (words.isEmpty() ? within >= 0 && folder.depth == within + 1
                            : folder.depth > 0 && folder.name.contains(words, Qt::CaseInsensitive)) {
            inside += map;
        }
        if (!here.isEmpty() && key == NotesFolders::key(here)) {
            within = folder.depth;
            hereIsThere = true;
        } else if (folder.depth <= within) {
            within = -1;
        }
        if (oneRoot) {
            if (folder.depth == 0) {
                continue;  // that is "All notebooks"
            }
            map[QStringLiteral("depth")] = folder.depth - 1;
        }
        if (closed >= 0 && folder.depth > closed) {
            continue;
        }
        closed = open ? -1 : folder.depth;
        tree += map;
    }
    if (words.isEmpty() && m_place == kMark + QString::number(NotebookFile::kStar)) {
        QStringList names = labels.keys();
        sortStrings(names);
        for (const QString& name : std::as_const(names)) {
            inside += {{QStringLiteral("id"), kLabel + name}, {QStringLiteral("name"), name}, {QStringLiteral("count"), labels[name]},
                       {QStringLiteral("there"), true}, {QStringLiteral("root"), false}};
        }
    }
    QList<QVariantMap> marks;
    for (int mark = 1; mark <= NotebookFile::kMarks; ++mark) {
        if (marked[mark] > 0) {
            marks += {{QStringLiteral("id"), kMark + QString::number(mark)}, {QStringLiteral("mark"), mark},
                      {QStringLiteral("name"), markName(mark)}, {QStringLiteral("count"), marked[mark]}};
        }
    }
    QList<QVariantMap> ratings;
    for (int stars = NotebookInfo::kStars; stars > 0; --stars) {
        if (rated[stars] > 0) {
            ratings += {{QStringLiteral("id"), kRating + QString::number(stars)},
                        {QStringLiteral("name"), tr("%n star(s)", nullptr, stars)}, {QStringLiteral("count"), rated[stars]}};
        }
    }
    m_ratings.set(ratings);
    m_tree.set(tree);
    m_wholeTree.set(whole);
    m_inside.set(inside);
    m_marks.set(marks);
    emit placesChanged();

    // Somebody has removed or renamed the folder that is shown
    if (!hereIsThere && NotesFolders::instance().isKnown()) {
        QString above = here;
        while (!above.isEmpty() && (!QFileInfo(above).isDir() || isGoing(above))) {
            above = parentOf(above);
        }
        const QString root = NotesFolders::rootOf(above);
        setPlace(root.isEmpty() || (oneRoot && NotesFolders::key(above) == NotesFolders::key(root)) ? QStringLiteral("all") : placeOf(above));
    }
}

// ============================================================================
// The notebooks
// ============================================================================

void LibraryModel::changed()
{
    m_old = true;
    read();
}

void LibraryModel::setShown(bool shown)
{
    if (m_shown != shown) {
        m_shown = shown;
        read();
        emit shownChanged();
    }
}

QString LibraryModel::sort() const { return Settings::get(Option::librarySort); }
void LibraryModel::setSort(const QString& sort) { Settings::set(Option::librarySort, sort); }
bool LibraryModel::isList() const { return Settings::get(Option::libraryAsList); }
void LibraryModel::setList(bool on) { Settings::set(Option::libraryAsList, on); }

void LibraryModel::sortByName(QList<NotebookInfo>& books) const
{
    if (m_sortKeys.size() > 4 * NotebookLibrary::instance()->all().size() + 100) {
        m_sortKeys.clear();
    }
    QList<QPair<const QCollatorSortKey*, qsizetype>> order;
    order.reserve(books.size());
    for (const NotebookInfo& book : std::as_const(books)) {
        if (const QString name = book.displayName(); !m_sortKeys.contains(name)) {
            m_sortKeys.insert(name, m_byName.sortKey(PlaceNames::sortable(name)));
        }
    }
    for (qsizetype i = 0; i < books.size(); ++i) {
        order.append({&*m_sortKeys.constFind(books[i].displayName()), i});
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first->compare(*b.first) < 0; });
    QList<NotebookInfo> sorted;
    sorted.reserve(books.size());
    for (const auto& [key, i] : std::as_const(order)) {
        sorted.append(books[i]);
    }
    books = sorted;
}

void LibraryModel::sortStrings(QStringList& names) const
{
    std::sort(names.begin(), names.end(), [this](const QString& a, const QString& b) { return m_byName.compare(PlaceNames::sortable(a), PlaceNames::sortable(b)) < 0; });
}

/// Every word is in the name, PDF name or category. Names that begin with it come first.
namespace {
bool isLater(const NotebookInfo& a, const NotebookInfo& b) { return a.when() > b.when(); }
} // namespace

QList<NotebookInfo> LibraryModel::found() const
{
    const QStringList words = m_text.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    // Only what fits is sorted
    QList<NotebookInfo> first;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        const QString name = book.displayName();
        if (std::all_of(words.cbegin(), words.cend(), [&](const QString& word) {
                return name.contains(word, Qt::CaseInsensitive) || book.pdfFileName.contains(word, Qt::CaseInsensitive)
                    || book.category.contains(word, Qt::CaseInsensitive);
            }) && !isHidden(book)) {
            first += book;
        }
    }
    sort(first);
    // Those that begin with it come before the others
    std::stable_partition(first.begin(), first.end(), [&](const NotebookInfo& book) {
        return book.displayName().startsWith(words.first(), Qt::CaseInsensitive);
    });
    return first;
}

QList<NotebookInfo> LibraryModel::booksOf(const QString& place) const
{
    QList<NotebookInfo> books;
    if (place == kDeleted) {
        for (const DeletedNotebooks::Entry& entry : m_deleted) {
            books += entry.book;
        }
        return books;
    }
    const QString folder = NotesFolders::key(folderOf(place));
    const bool inFolder = place.startsWith(kFolder);
    const int mark = place.startsWith(kMark) ? place.mid(kMark.size()).toInt() : 0;
    const QString label = place.startsWith(kLabel) ? place.mid(kLabel.size()) : QString();
    const QString category = place.startsWith(kCategory) ? place.mid(kCategory.size()) : QString();
    const int rating = place.startsWith(kRating) ? place.mid(kRating.size()).toInt() : 0;
    const bool others = place == QLatin1String("other");
    const bool all = place == QLatin1String("all") || place == QLatin1String("recent");
    if (all) {
        books.reserve(NotebookLibrary::instance()->all().size());
    }
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        const bool here = all || (inFolder && homeOf(book) == folder) || (mark > 0 && book.marks.contains(mark))
            || (!category.isEmpty() && book.category == category) || (rating > 0 && book.rating == rating)
            || (!label.isEmpty() && book.starredFolder == label) || (others && homeOf(book).isEmpty());
        if (here && !isHidden(book)) {
            books += book;
        }
    }
    if (place == QLatin1String("recent")) {
        const qsizetype most = qMin(qsizetype(kRecent), books.size());
        std::partial_sort(books.begin(), books.begin() + most, books.end(), isLater);
        books.resize(most);
    } else {
        sort(books);
    }
    return books;
}

void LibraryModel::sort(QList<NotebookInfo>& books) const
{
    if (sort() == QLatin1String("name")) {
        sortByName(books);
    } else {
        std::stable_sort(books.begin(), books.end(), isLater);
    }
}

void LibraryModel::read(bool elsewhere)
{
    if (!m_shown || !m_old) {
        return;
    }
    m_old = false;
    readPlaces();
    if (m_old) {
        return;  // the folder has gone, and another one has been read
    }
    const qsizetype before = m_books.size();
    become(m_books, m_text.trimmed().isEmpty() ? booksOf(m_place) : found(), isSame, elsewhere);
    if (!m_picked.isEmpty()) {
        QSet<QString> there;
        for (const NotebookInfo& book : std::as_const(m_books)) {
            there.insert(book.bundlePath);
        }
        if (const qsizetype chosen = m_picked.size(); m_picked.intersect(there).size() != chosen) {
            emit pickedChanged();
        }
    }
    if (m_books.size() != before) {
        emit countChanged();
    }
    if (elsewhere) {
        emit wentElsewhere();
    }
}

QVariantList LibraryModel::categories() const
{
    // Only requested by the category picker. Typing in search needn't sort all the categories.
    QHash<QString, int> counts;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (!book.category.isEmpty() && !isHidden(book)) {
            ++counts[book.category];
        }
    }
    QStringList names = counts.keys();
    sortStrings(names);
    QVariantList choices;
    for (const QString& name : std::as_const(names)) {
        choices += QVariantMap{{QStringLiteral("id"), kCategory + name}, {QStringLiteral("name"), name},
                               {QStringLiteral("count"), counts.value(name)}};
    }
    return choices;
}

QVariantMap LibraryModel::classificationOf(const QStringList& paths) const
{
    const QSet<QString> selected(paths.cbegin(), paths.cend());
    const NotebookInfo* first = nullptr;
    bool mixed = false;
    int rating = 0;
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (!selected.contains(book.bundlePath)) {
            continue;
        }
        if (!first) {
            first = &book;
            rating = book.rating;
        } else {
            mixed |= first->category != book.category;
            if (rating != book.rating) {
                rating = -1;
            }
        }
    }
    return {{QStringLiteral("category"), first && !mixed ? first->category : QString()},
            {QStringLiteral("mixed"), mixed}, {QStringLiteral("rating"), rating}};
}

QVariantList LibraryModel::marksOf(const QStringList& paths) const
{
    // The marks sheet refreshes this on every change of category or rating as well.
    // Looking up each path separately would be quadratic for "Choose all".
    if (paths.isEmpty()) {
        return {};
    }
    const QSet<QString> selected(paths.cbegin(), paths.cend());
    int counts[NotebookFile::kMarks + 1] = {};
    for (const NotebookInfo& book : NotebookLibrary::instance()->all()) {
        if (selected.contains(book.bundlePath)) {
            for (int mark : book.marks) {
                if (mark >= 1 && mark <= NotebookFile::kMarks) {
                    ++counts[mark];
                }
            }
        }
    }
    QVariantList marks;
    for (int mark = 1; mark <= NotebookFile::kMarks; ++mark) {
        if (counts[mark] == selected.size()) {
            marks += mark;
        }
    }
    return marks;
}

void LibraryModel::hide(const QStringList& paths, const QStringList& folders)
{
    m_hidden.unite(QSet<QString>(paths.cbegin(), paths.cend()));
    m_hiddenFolders += folders;
    changed();
}

void LibraryModel::unhide(const QStringList& paths, const QStringList& folders)
{
    m_hidden.subtract(QSet<QString>(paths.cbegin(), paths.cend()));
    m_hiddenFolders.removeIf([&](const QString& folder) { return folders.contains(folder); });
    changed();
}

void LibraryModel::setDeleted(const QList<DeletedNotebooks::Entry>& deleted)
{
    m_deleted = deleted;
    changed();
}

// ============================================================================
// Several at once
// ============================================================================

QStringList LibraryModel::picked() const
{
    QStringList paths;
    for (const NotebookInfo& book : m_books) {
        if (!m_picked.isEmpty() && m_picked.contains(book.bundlePath)) {
            paths += book.bundlePath;
        }
    }
    return paths;
}

void LibraryModel::pick(const QString& path)
{
    if (!m_picked.remove(path)) {
        m_picked.insert(path);
    }
    for (int i = 0; i < count(); ++i) {
        if (m_books[i].bundlePath == path) {
            emit dataChanged(index(i), index(i), {PickedRole});
        }
    }
    emit pickedChanged();
}

void LibraryModel::pickAll()
{
    for (const NotebookInfo& book : std::as_const(m_books)) {
        m_picked.insert(book.bundlePath);
    }
    if (!m_books.isEmpty()) {
        emit dataChanged(index(0), index(count() - 1), {PickedRole});
    }
    emit pickedChanged();
}

void LibraryModel::stopPicking()
{
    if (!m_picked.isEmpty()) {
        m_picked.clear();
        if (!m_books.isEmpty()) {
            emit dataChanged(index(0), index(count() - 1), {PickedRole});
        }
        emit pickedChanged();
    }
}
