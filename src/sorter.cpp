#include "sorter.h"

#include "bookmeta.h"
#include "library.h"
#include "ollama.h"

#include <QCollator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <memory>

namespace {

QString normal(QString name) {
    name = name.simplified();
    while (!name.isEmpty() && QStringLiteral("\"'“”‘’.,:;-*").contains(name.front()))
        name.remove(0, 1);
    while (!name.isEmpty() && QStringLiteral("\"'“”‘’.,:;-*").contains(name.back()))
        name.chop(1);
    return name.trimmed();
}

QStringList collectionsOf(const QJsonObject &book) { return book.value("collections").toVariant().toStringList(); }

bool containsName(const QStringList &names, const QString &name) { return names.contains(name, Qt::CaseInsensitive); }

} // namespace

Sorter::Sorter(Library *library, QObject *parent) : QObject(parent), m_library(library) {
    if (m_library)
        connect(m_library, &Library::bookAdded, this, &Sorter::onBookAdded);
}

Sorter::~Sorter() = default;

QString Sorter::unsortedName() { return tr("Unsorted"); }

QStringList Sorter::bookIds(bool onlyUnsorted) const {
    QStringList ids;
    if (!m_library)
        return ids;
    const auto records = m_library->records();
    for (auto it = records.begin(); it != records.end(); ++it)
        if (!onlyUnsorted || collectionsOf(it.value()).isEmpty())
            ids << it.key();
    return ids;
}

bool Sorter::ready() const { return m_ask || (m_ollama && m_ollama->status() == "ready"); }

void Sorter::call(const QString &system, const QString &prompt, const QJsonObject &schema, const Reply &done) {
    if (m_ask)
        m_ask(system, prompt, schema, done);
    else if (m_ollama)
        m_ollama->ask(system, prompt, schema, done);
    else
        done({}, tr("The local AI isn't set up."));
}

void Sorter::setState(const QString &state, const QString &error) {
    m_state = state;
    m_error = error;
    emit changed();
}

QString Sorter::match(const QString &name, const QStringList &known) {
    const QString wanted = normal(name);
    if (wanted.isEmpty())
        return {};
    for (const QString &k : known)
        if (normal(k).compare(wanted, Qt::CaseInsensitive) == 0)
            return k;
    return {};
}

QString Sorter::prompt(const QStringList &collections, const QString &leftovers, const QList<QVariantMap> &books) {
    // Saying what kind of book it is first ("Cookbook", "Epic poetry") makes
    // a small model much less likely to force a book into a collection.
    QString text;
    if (collections.isEmpty()) {
        text += "For each book, first say in two or three words what kind of book it is. Then give it a short "
                "collection name (one to three words, such as \"Biology\", \"Poetry\" or \"Cooking\") that several "
                "books could share, the way a librarian would shelve it.\n";
    } else {
        text += "Collections:\n";
        for (const QString &c : collections)
            text += "- " + c + "\n";
        text += "\nFor each book, first say in two or three words what kind of book it is. Then give the collection "
                "it belongs in, the way a librarian would shelve it. Only use a collection above if that kind of book "
                "truly belongs there. ";
        if (leftovers == "invent")
            text += "Otherwise answer with a new collection name for that kind of book (one to three words, such as "
                    "\"Poetry\" or \"Cooking\"), which other books could share.\n";
        else
            text += "Otherwise answer \"" + unsortedName() + "\".\n";
    }
    text += "\nBooks:\n";
    for (int i = 0; i < books.size(); ++i) {
        const QVariantMap &b = books[i];
        text += QString::number(i + 1) + ". " + b.value("title").toString();
        if (!b.value("author").toString().isEmpty())
            text += " by " + b.value("author").toString();
        if (!b.value("about").toString().isEmpty())
            text += "\n   About: " + b.value("about").toString();
        text += "\n";
    }
    text += "\nAnswer with every book's number, its kind and its collection.";
    return text;
}

QJsonObject Sorter::schema(const QStringList &collections, const QString &leftovers) {
    QJsonObject collection{{"type", "string"}};
    if (!collections.isEmpty() && leftovers != "invent")
        collection["enum"] = QJsonArray::fromStringList(QStringList(collections) << unsortedName());
    const QJsonObject item{{"type", "object"},
                           {"properties", QJsonObject{{"n", QJsonObject{{"type", "integer"}}},
                                                      {"kind", QJsonObject{{"type", "string"}}},
                                                      {"collection", collection}}},
                           {"required", QJsonArray{"n", "kind", "collection"}}};
    return QJsonObject{{"type", "object"},
                       {"properties", QJsonObject{{"books", QJsonObject{{"type", "array"}, {"items", item}}}}},
                       {"required", QJsonArray{"books"}}};
}

void Sorter::start(const QStringList &collections, const QStringList &ids, const QString &leftovers) {
    if (m_state == "sorting" || !m_library)
        return;
    m_proposal.clear();
    m_targets.clear();
    if (!ready()) {
        setState("failed", tr("The local AI isn't ready. Set it up in Settings › Local AI."));
        return;
    }
    Run run;
    for (const QString &c : collections) {
        const QString name = c.simplified();
        if (!name.isEmpty() && !containsName(run.given, name)
            && name.compare(unsortedName(), Qt::CaseInsensitive) != 0)
            run.given << name;
    }
    run.collections = run.given;
    run.leftovers = run.given.isEmpty() || leftovers == "invent" ? QStringLiteral("invent") : QStringLiteral("unsorted");
    for (const QString &id : ids) {
        const QJsonObject book = m_library->record(id);
        if (!book.isEmpty())
            run.books << QVariantMap{{"id", id}, {"title", book.value("title").toString()},
                                     {"author", book.value("author").toString()},
                                     {"path", book.value("path").toString()}};
    }
    if (run.books.isEmpty()) {
        setState("failed", tr("There are no books to sort."));
        return;
    }
    run.generation = ++m_generation;
    m_done = 0;
    m_total = int(run.books.size());
    setState("sorting");
    gather(run);
}

void Sorter::cancel() {
    ++m_generation;
    m_proposal.clear();
    m_targets.clear();
    m_done = m_total = 0;
    setState("");
}

// Reading what each book is about opens every file, so it happens on a
// worker thread.
void Sorter::gather(Run run) {
    auto books = std::make_shared<QList<QVariantMap>>(run.books);
    QThread *worker = QThread::create([books]() {
        for (QVariantMap &b : *books) {
            const QString path = b.value("path").toString();
            if (QFileInfo::exists(path))
                b["about"] = BookMetaReader::about(path);
        }
    });
    QPointer<Sorter> self(this);
    connect(worker, &QThread::finished, this, [self, worker, books, run]() mutable {
        worker->deleteLater();
        if (!self)
            return;
        if (!run.automatic && run.generation != self->m_generation)
            return;
        run.books = *books;
        self->askNext(run);
    });
    worker->start(QThread::LowPriority);
}

void Sorter::askNext(Run run) {
    if (run.next >= run.books.size()) {
        finishRun(run);
        return;
    }
    const QList<QVariantMap> batch = run.books.mid(run.next, batchSize);
    const QStringList known = run.collections;
    const QString text = prompt(known, run.leftovers, batch);
    QPointer<Sorter> self(this);
    call(QStringLiteral("You sort a reader's books into collections by subject or kind. Answer only with JSON."), text,
         schema(known, run.leftovers), [self, run, batch](const QString &answer, const QString &error) mutable {
             if (!self || (!run.automatic && run.generation != self->m_generation))
                 return;
             if (!error.isEmpty()) {
                 if (run.automatic) {
                     qWarning("Shelf: sorting new books failed: %s", qPrintable(error));
                     self->m_autoRunning = false;
                     self->startAutomatic();
                 } else {
                     self->setState("failed", error);
                 }
                 return;
             }
             QHash<int, QString> named;
             const QJsonArray items = QJsonDocument::fromJson(answer.toUtf8()).object().value("books").toArray();
             for (const QJsonValue &v : items)
                 named.insert(v.toObject().value("n").toInt(), v.toObject().value("collection").toString());
             for (int i = 0; i < batch.size(); ++i) {
                 const QString said = named.value(i + 1);
                 QString collection = match(said, QStringList(run.collections) << unsortedName());
                 if (collection.isEmpty() && run.leftovers == "invent") {
                     QString made = normal(said).left(40).trimmed();
                     if (!made.isEmpty()) {
                         made[0] = made[0].toUpper();
                         run.collections << made;   // offered to the next batches too
                         collection = made;
                     }
                 }
                 if (collection.isEmpty())
                     collection = unsortedName();
                 run.answers.insert(batch[i].value("id").toString(), collection);
             }
             run.next += int(batch.size());
             if (!run.automatic) {
                 self->m_done = run.next;
                 emit self->changed();
             }
             self->askNext(run);
         });
}

void Sorter::finishRun(const Run &run) {
    const QStringList sortedInto = QStringList(run.collections) << unsortedName();
    if (run.automatic) {
        QHash<QString, QString> wanted;
        for (const QVariantMap &b : run.books) {
            const QString id = b.value("id").toString();
            // Unless the user has put it somewhere meanwhile.
            if (collectionsOf(m_library->record(id)).isEmpty() && run.answers.contains(id))
                wanted.insert(id, run.answers.value(id));
        }
        const int moved = change(wanted, sortedInto);
        if (moved > 0) {
            const QString first = wanted.begin().key();
            emit autoSorted(moved, m_library->record(first).value("title").toString(), wanted.value(first));
        }
        m_autoRunning = false;
        startAutomatic();
        return;
    }

    const QStringList existing = m_library->collections();
    QVariantList proposal;
    bool anyUnsorted = false;
    for (const QVariantMap &b : run.books) {
        const QString collection = run.answers.value(b.value("id").toString(), unsortedName());
        anyUnsorted = anyUnsorted || collection == unsortedName();
        proposal << QVariantMap{{"id", b.value("id")}, {"title", b.value("title")}, {"author", b.value("author")},
                                {"collection", collection},
                                // Named by the model, not the user: shown so it can be renamed.
                                {"isNew", !containsName(existing, collection) && !containsName(run.given, collection)
                                              && collection != unsortedName()}};
    }
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    collator.setNumericMode(true);
    std::sort(proposal.begin(), proposal.end(), [&](const QVariant &x, const QVariant &y) {
        const QVariantMap a = x.toMap(), b = y.toMap();
        const QString ca = a.value("collection").toString(), cb = b.value("collection").toString();
        if (ca != cb) {
            if (ca == unsortedName() || cb == unsortedName())
                return cb == unsortedName();   // Unsorted last
            return collator.compare(ca, cb) < 0;
        }
        return collator.compare(a.value("title").toString(), b.value("title").toString()) < 0;
    });
    m_proposal = proposal;
    m_targets = run.collections;
    if (anyUnsorted || run.leftovers == "unsorted")
        m_targets << unsortedName();
    m_sortedInto = sortedInto;
    setState("review");
}

int Sorter::change(const QHash<QString, QString> &collectionById, const QStringList &sortedInto) {
    QVariantMap before, after;
    QStringList created;
    const QStringList existing = m_library->collections();
    for (auto it = collectionById.begin(); it != collectionById.end(); ++it) {
        const QString collection = it.value().simplified();
        const QJsonObject book = m_library->record(it.key());
        if (collection.isEmpty() || book.isEmpty())
            continue;
        const QStringList current = collectionsOf(book);
        // One collection each among those sorted into; the rest stay.
        QStringList next;
        for (const QString &c : current)
            if (!containsName(sortedInto, c))
                next << c;
        if (!containsName(next, collection))
            next << collection;
        if (next == current)
            continue;
        before.insert(it.key(), current);
        after.insert(it.key(), next);
        if (!containsName(existing, collection) && !containsName(created, collection))
            created << collection;
    }
    if (after.isEmpty())
        return 0;
    m_library->setBookCollections(after);
    m_undo = before;
    m_created = created;
    emit changed();
    return int(after.size());
}

int Sorter::apply(const QVariantList &assignments) {
    QHash<QString, QString> wanted;
    QStringList sortedInto = m_sortedInto;
    for (const QVariant &v : assignments) {
        const QVariantMap a = v.toMap();
        const QString collection = a.value("collection").toString().simplified();
        if (collection.isEmpty())
            continue;
        wanted.insert(a.value("id").toString(), collection);
        if (!containsName(sortedInto, collection))
            sortedInto << collection;
    }
    const int moved = change(wanted, sortedInto);
    m_proposal.clear();
    m_targets.clear();
    m_done = m_total = 0;
    setState("");
    return moved;
}

void Sorter::undo() {
    if (m_undo.isEmpty())
        return;
    m_library->setBookCollections(m_undo);
    for (const QString &c : std::as_const(m_created)) {
        const QString name = match(c, m_library->collections());
        if (!name.isEmpty() && m_library->collectionMembers(name).isEmpty())
            m_library->deleteCollection(name);
    }
    m_undo.clear();
    m_created.clear();
    emit changed();
}

void Sorter::onBookAdded(const QString &id) {
    if (!m_library->setting("sort:newBooks", false).toBool() || !ready())
        return;
    m_autoQueue << id;
    // Books dropped together are added in one go; sort them together.
    QTimer::singleShot(0, this, &Sorter::startAutomatic);
}

void Sorter::startAutomatic() {
    if (m_autoRunning || m_autoQueue.isEmpty())
        return;
    Run run;
    run.automatic = true;
    for (const QString &c : m_library->collections())
        if (c.compare(unsortedName(), Qt::CaseInsensitive) != 0)
            run.given << c;
    run.collections = run.given;
    run.leftovers = m_library->setting("sort:leftovers", "unsorted").toString() == "invent" ? QStringLiteral("invent")
                                                                                           : QStringLiteral("unsorted");
    const QStringList queue = std::exchange(m_autoQueue, {});
    // With nothing to sort into, every book would just be "Unsorted".
    if (run.given.isEmpty() && run.leftovers == "unsorted")
        return;
    for (const QString &id : queue) {
        const QJsonObject book = m_library->record(id);
        if (!book.isEmpty() && collectionsOf(book).isEmpty())
            run.books << QVariantMap{{"id", id}, {"title", book.value("title").toString()},
                                     {"author", book.value("author").toString()},
                                     {"path", book.value("path").toString()}};
    }
    if (run.books.isEmpty())
        return;
    m_autoRunning = true;
    gather(run);
}
