#include "sync.h"

#include "annotations.h"
#include "cards.h"
#include "filepicker.h"
#include "library.h"
#include "outlines.h"
#include "workspaces.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QUrl>
#include <QUuid>
#include <algorithm>

namespace SyncEngine {

constexpr int kFormat = 1;

// One piece: its value (null once deleted), when it changed, and on which
// computer.
struct Entry {
    QJsonValue v;
    qint64 t = 0;
    QString by;
};
using Entries = QMap<QString, Entry>;

// What this computer keeps between rounds (sync-state.json in the data
// folder, left out of backups).
struct State {
    bool loaded = false;
    QString device;
    Entries merged;                      // everything, as last merged
    QHash<QString, QJsonValue> seen;     // each piece as it was here last time
    QHash<QString, QString> books;       // book's sync id → its id here
    QHash<QString, QJsonArray> hashes;   // path → [size, modified, hash]
    QSet<QString> created;               // books sync copied here
    QHash<QString, qint64> orphans;      // unused file → when first noticed
    QHash<QString, QString> published;   // group → hash of what was written
    qint64 noted = 0;                    // when device.json was last written
};

// Other computers' files as last read, so unchanged ones aren't parsed again.
struct Cache {
    struct File {
        qint64 modified = -1, size = -1;
        Entries entries;
    };
    QHash<QString, File> files;
};

// A change to make here: a store's record, from `before` (as read) to
// `after`, or removed.
struct Unit {
    QString kind;   // "book", "collections", "notes", "card", "ws", "outline"
    QString id;     // the id here
    QJsonValue before, after;   // undefined = not there
    bool remove = false;
    bool refreshCover = false;
    QStringList dropFiles;   // files to delete once applied
    QHash<QString, QJsonValue> seen;   // the pieces as they'll be seen afterwards
};

struct Output {
    State state;
    Cache cache;
    QList<Unit> units;
    QString error;
    int waiting = 0;
    QVariantList devices;
    double usedBytes = 0;
};

struct Paths {
    QString data, library, annotations, cards, workspaces, outlines, books;
};

namespace {

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

bool newer(const Entry &a, const Entry &b) { return a.t != b.t ? a.t > b.t : a.by > b.by; }

bool present(const QJsonValue &v) { return !v.isUndefined() && !v.isNull(); }

// Equal as JSON, numbers by value (a number read back from a file may be
// held differently from the one written).
bool same(const QJsonValue &a, const QJsonValue &b) {
    if (!present(a) || !present(b))
        return present(a) == present(b);
    if (a.isDouble() && b.isDouble())
        return a.toDouble() == b.toDouble();
    if (a.type() != b.type())
        return false;
    if (a.isArray()) {
        const QJsonArray x = a.toArray(), y = b.toArray();
        if (x.size() != y.size())
            return false;
        for (qsizetype i = 0; i < x.size(); ++i)
            if (!same(x[i], y[i]))
                return false;
        return true;
    }
    if (a.isObject()) {
        const QJsonObject x = a.toObject(), y = b.toObject();
        if (x.size() != y.size())
            return false;
        for (auto it = x.begin(); it != x.end(); ++it) {
            const auto other = y.constFind(it.key());
            if (other == y.constEnd() || !same(it.value(), other.value()))
                return false;
        }
        return true;
    }
    return a == b;
}

QJsonValue entryJson(const Entry &e) { return QJsonArray{e.v, double(e.t), e.by}; }
Entry entryFrom(const QJsonValue &json) {
    const QJsonArray a = json.toArray();
    return Entry{a.at(0).isUndefined() ? QJsonValue(QJsonValue::Null) : a.at(0), qint64(a.at(1).toDouble()),
                 a.at(2).toString()};
}

bool readJson(const QString &path, QJsonDocument *doc, bool *missing = nullptr) {
    QFile file(path);
    if (!file.exists()) {
        if (missing)
            *missing = true;
        return true;
    }
    if (missing)
        *missing = false;
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError error;
    *doc = QJsonDocument::fromJson(file.readAll(), &error);
    return error.error == QJsonParseError::NoError;
}

bool writeFile(const QString &path, const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    // Cloud folders sometimes hold a file open; writing in place beats failing.
    file.setDirectWriteFallback(true);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

const QRegularExpression &hexId() {
    static const QRegularExpression re("^[0-9a-f]{8,64}$");
    return re;
}
const QRegularExpression &blobName() {
    static const QRegularExpression re("^[0-9a-f]{20}\\.[a-z0-9]{1,8}$");
    return re;
}

// A path inside a workspace's folder, as a deck names its files.
bool safeRelative(const QString &rel) {
    if (rel.isEmpty() || rel.startsWith('/') || rel.contains('\\') || rel.contains(':'))
        return false;
    for (const QString &part : rel.split('/'))
        if (part.isEmpty() || part == "." || part == "..")
            return false;
    return true;
}

QString extensionOf(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    static const QRegularExpression ok("^[a-z0-9]{1,8}$");
    return ok.match(suffix).hasMatch() ? suffix : QStringLiteral("bin");
}

// A name a book can have on any computer.
QString safeFileName(QString name, const QString &format) {
    static const QRegularExpression bad(R"([<>:"/\\|?*\x00-\x1f])");
    name.replace(bad, "_");
    name = name.trimmed();
    while (name.startsWith('.'))
        name.remove(0, 1);
    if (name.size() > 150)
        name = name.left(150).trimmed();
    if (name.isEmpty())
        name = "Book";
    if (!format.isEmpty() && !name.endsWith("." + format, Qt::CaseInsensitive))
        name += "." + format;
    return name;
}

// The key's parts: kind ("b", "bb", "bp", "bf", "bo", "bc", "c", "n", "k",
// "w", "wp", "wo", "wd", "o") and what it is about.
struct Key {
    QString kind, a, b;
    bool valid = false;
    QString unit() const {
        if (kind.startsWith('b'))
            return "book:" + a;
        if (kind == "c")
            return "collections";
        if (kind == "n")
            return "notes:" + a;
        if (kind == "k")
            return "card:" + a;
        if (kind.startsWith('w'))
            return "ws:" + a;
        return "outline:" + a;
    }
    QString group() const {
        if (kind.startsWith('b') || kind == "c")
            return "library";
        if (kind == "k")
            return "cards";
        if (kind == "n")
            return "notes-" + a;
        if (kind.startsWith('w'))
            return "ws-" + a;
        return "outlines";
    }
};

Key parse(const QString &key) {
    Key k;
    const int slash = key.indexOf('/');
    if (slash <= 0)
        return k;
    k.kind = key.left(slash);
    const QString rest = key.mid(slash + 1);
    static const QSet<QString> book{"b", "bb", "bp", "bf", "bo", "bc"};
    static const QRegularExpression simple("^[0-9A-Za-z_-]{1,64}$");
    if (book.contains(k.kind) || k.kind == "o") {
        k.a = rest;
        k.valid = hexId().match(rest).hasMatch();
    } else if (k.kind == "c" || k.kind == "k") {
        k.a = rest;
        k.valid = !rest.isEmpty() && rest.size() < 400;
    } else if (k.kind == "n" || k.kind == "wd") {
        const int s = rest.indexOf('/');
        k.a = rest.left(s);
        k.b = s > 0 ? rest.mid(s + 1) : QString();
        k.valid = s > 0 && !k.b.isEmpty() && k.b.size() < 200
                  && (k.kind == "n" ? hexId().match(k.a).hasMatch() : simple.match(k.a).hasMatch());
    } else if (k.kind == "w" || k.kind == "wp" || k.kind == "wo") {
        k.a = rest;
        k.valid = simple.match(rest).hasMatch();
    }
    return k;
}

class Round {
public:
    Round(const Paths &paths, const QString &root, bool transfers, Output &out)
        : p(paths), root(root), transfers(transfers), out(out), st(out.state) {}

    void run();

private:
    QString hashOf(const QString &path);
    bool copyVerified(const QString &from, const QString &to, const QString &hash);
    void readRemote();
    bool readLocal();
    void stamp();
    void plan();
    void planBook(const QString &cid);
    void planNotes(const QString &cid);
    void planCard(const QString &id);
    void planCollections();
    void planWorkspace(const QString &wid);
    void planOutline(const QString &cid);
    void upload();
    void publish();
    void collect();
    void note();

    QJsonValue want(const QString &key) const {
        const auto it = merged.constFind(key);
        return it == merged.constEnd() || it->v.isNull() ? QJsonValue(QJsonValue::Undefined) : it->v;
    }
    void keep(const QString &key, const QJsonValue &v) {
        if (present(v))
            st.seen.insert(key, v);
        else
            st.seen.remove(key);
    }
    QString toSync(const QString &localId) const { return localToCid.value(localId, localId); }
    QString toLocal(const QString &id) const { return st.books.value(id, id); }
    QJsonObject translateDeck(QJsonObject deck, bool outgoing) const;
    static QStringList deckFiles(const QJsonObject &deck);

    const Paths &p;
    const QString root;
    const bool transfers;
    Output &out;
    State &st;
    const QString me = st.device;
    const qint64 started = now();

    Entries merged;
    QHash<QString, QJsonValue> observed;
    QHash<QString, QString> localToCid;
    QHash<QString, QJsonObject> books;   // library.json's books, by id here
    QStringList collections;
    QHash<QString, QJsonArray> notes;    // annotations as read, by id here
    QHash<QString, QJsonObject> cards;   // by card id
    QHash<QString, QJsonObject> workspaces;   // workspace.json as read (no id, no updated)
    QHash<QString, QJsonObject> outlines;     // by id here
    QSet<QString> busyOutlines;               // being made here
    QHash<QString, QString> uploads;          // blob → file here
    QHash<QString, QSet<QString>> unitKeys;   // unit → its keys
    bool fresh = false;
};

QString Round::hashOf(const QString &path) {
    const QFileInfo info(path);
    if (!info.isFile())
        return {};
    const QJsonArray cached = st.hashes.value(path);
    const double size = double(info.size()), modified = double(info.lastModified().toMSecsSinceEpoch());
    if (cached.size() == 3 && cached[0].toDouble() == size && cached[1].toDouble() == modified)
        return cached[2].toString();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    const QString hex = QString::fromLatin1(hash.result().toHex().left(20));
    st.hashes.insert(path, QJsonArray{size, modified, hex});
    return hex;
}

bool Round::copyVerified(const QString &from, const QString &to, const QString &hash) {
    QDir().mkpath(QFileInfo(to).absolutePath());
    const QString part = to + ".part";
    QFile::remove(part);
    if (!QFile::copy(from, part))
        return false;
    QFile::setPermissions(part, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup
                                    | QFileDevice::ReadOther);
    if (!hash.isEmpty()) {
        QFile file(part);
        QCryptographicHash h(QCryptographicHash::Sha256);
        if (!file.open(QIODevice::ReadOnly) || !h.addData(&file)
            || QString::fromLatin1(h.result().toHex().left(20)) != hash) {
            file.close();
            QFile::remove(part);
            return false;
        }
    }
    QFile::remove(to);
    if (!QFile::rename(part, to)) {
        QFile::remove(part);
        return false;
    }
    st.hashes.remove(to);
    return true;
}

void Round::run() {
    if (!QFileInfo(root).isDir()) {
        out.error = QCoreApplication::translate("Sync", "Can't reach the sync folder (%1).").arg(QDir::toNativeSeparators(root));
        return;
    }
    if (!QDir().mkpath(root + "/devices/" + me) || !QDir().mkpath(root + "/files")) {
        out.error = QCoreApplication::translate("Sync", "Can't write to the sync folder.");
        return;
    }
    fresh = st.seen.isEmpty() && st.merged.isEmpty();
    merged = st.merged;
    readRemote();
    if (!out.error.isEmpty())
        return;
    if (!readLocal())
        return;
    stamp();
    plan();
    if (transfers)
        upload();
    publish();
    st.merged = merged;
    if (transfers)
        collect();
    note();
}

void Round::readRemote() {
    static const QRegularExpression groupFile("^[a-z0-9-]{1,80}\\.json$");
    const QStringList devices = QDir(root + "/devices").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    QSet<QString> alive;
    for (const QString &device : devices) {
        if (!hexId().match(device).hasMatch())
            continue;
        const QString dir = root + "/devices/" + device;
        if (device != me) {
            QJsonDocument doc;
            if (readJson(dir + "/device.json", &doc) && doc.isObject()) {
                const QJsonObject d = doc.object();
                out.devices << QVariantMap{{"name", d.value("name").toString()},
                                           {"system", d.value("system").toString()},
                                           {"lastSync", d.value("lastSync").toDouble()}};
            }
        }
        for (const QFileInfo &info : QDir(dir).entryInfoList({"*.json"}, QDir::Files)) {
            if (info.fileName() == "device.json" || !groupFile.match(info.fileName()).hasMatch())
                continue;
            const QString path = info.absoluteFilePath();
            alive.insert(path);
            Cache::File &cached = out.cache.files[path];
            const qint64 modified = info.lastModified().toMSecsSinceEpoch();
            if (cached.modified != modified || cached.size != info.size()) {
                QJsonDocument doc;
                // Half-arrived or damaged: keep what was read before. Nothing
                // is ever deleted for being missing, so this is safe.
                if (readJson(path, &doc) && doc.isObject()) {
                    const QJsonObject root = doc.object();
                    if (root.value("format").toInt() > kFormat) {
                        out.error = QCoreApplication::translate(
                            "Sync", "Another computer has a newer Shelf. Update Shelf here to keep syncing.");
                        return;
                    }
                    cached.entries.clear();
                    const QJsonObject entries = root.value("entries").toObject();
                    for (auto it = entries.begin(); it != entries.end(); ++it)
                        if (parse(it.key()).valid)
                            cached.entries.insert(it.key(), entryFrom(it.value()));
                    cached.modified = modified;
                    cached.size = info.size();
                }
            }
            for (auto it = cached.entries.cbegin(); it != cached.entries.cend(); ++it) {
                const auto mine = merged.constFind(it.key());
                if (mine == merged.constEnd() || newer(it.value(), mine.value()))
                    merged.insert(it.key(), it.value());
            }
        }
    }
    for (auto it = out.cache.files.begin(); it != out.cache.files.end();)
        it = alive.contains(it.key()) ? std::next(it) : out.cache.files.erase(it);
}

QStringList Round::deckFiles(const QJsonObject &deck) {
    QStringList files;
    auto add = [&](const QString &rel) {
        if (safeRelative(rel) && !files.contains(rel))
            files << rel;
    };
    add(deck.value("file").toString());
    add(deck.value("pdf").toString());
    add(deck.value("ocr").toString());
    for (const QJsonValue &slide : deck.value("slides").toArray())
        for (const QJsonValue &image : slide.toObject().value("images").toArray())
            add(image.toString());
    return files;
}

// Book ids in a deck's links, between the ids here and sync ids.
QJsonObject Round::translateDeck(QJsonObject deck, bool outgoing) const {
    QJsonArray slides = deck.value("slides").toArray();
    bool touched = false;
    for (qsizetype i = 0; i < slides.size(); ++i) {
        QJsonObject slide = slides[i].toObject();
        if (!slide.contains("links"))
            continue;
        QJsonArray links = slide.value("links").toArray();
        for (qsizetype j = 0; j < links.size(); ++j) {
            QJsonObject link = links[j].toObject();
            const QString id = link.value("bookId").toString();
            if (!id.isEmpty())
                link["bookId"] = outgoing ? toSync(id) : toLocal(id);
            links[j] = link;
        }
        slide["links"] = links;
        slides[i] = slide;
        touched = true;
    }
    if (touched)
        deck["slides"] = slides;
    return deck;
}

bool Round::readLocal() {
    auto fail = [&](const QString &path) {
        out.error = QCoreApplication::translate("Sync", "Couldn't read %1, so nothing was synced.")
                        .arg(QDir::toNativeSeparators(path));
        return false;
    };

    // The library.
    QJsonDocument doc;
    if (!readJson(p.library, &doc))
        return fail(p.library);
    for (const QJsonValue &v : doc.object().value("books").toArray()) {
        const QJsonObject book = v.toObject();
        if (!book.value("id").toString().isEmpty())
            books.insert(book.value("id").toString(), book);
    }
    for (const QJsonValue &v : doc.object().value("collections").toArray())
        collections << v.toString();
    for (const QString &name : std::as_const(collections))
        observed.insert("c/" + name, true);

    for (auto it = st.books.cbegin(); it != st.books.cend(); ++it)
        localToCid.insert(it.value(), it.key());
    // Book ids in order, so which of two copies of one book wins is stable.
    QStringList ids = books.keys();
    ids.sort();
    for (const QString &lid : std::as_const(ids)) {
        const QJsonObject book = books.value(lid);
        const QString path = book.value("path").toString();
        const bool exists = QFileInfo(path).isFile();
        QString cid = localToCid.value(lid);
        if (cid.isEmpty()) {
            if (!exists)
                continue;
            const QString hash = hashOf(path);
            if (hash.isEmpty())
                continue;
            // The same book may already be in sync from another computer.
            cid = hash;
            if (!merged.contains("b/" + hash)) {
                for (auto it = merged.cbegin(); it != merged.cend(); ++it)
                    if (it.key().startsWith("bb/") && it->v.toObject().value("blob").toString().startsWith(hash + ".")) {
                        cid = it.key().mid(3);
                        break;
                    }
            }
            const QString other = st.books.value(cid);
            if (!other.isEmpty() && other != lid) {
                // A second copy of a book already synced stays out of it,
                // unless the first is only waiting for its file.
                if (books.contains(other) && QFileInfo(books[other].value("path").toString()).isFile())
                    continue;
                localToCid.remove(other);
                if (books.contains(other)) {
                    Unit drop{"book", other};
                    drop.before = books.value(other);
                    drop.remove = true;
                    out.units << drop;
                }
            }
            st.books.insert(cid, lid);
            localToCid.insert(lid, cid);
        }
        QJsonObject about{{"title", book.value("title")}, {"author", book.value("author")},
                          {"format", book.value("format")}, {"added", book.value("added")}};
        if (book.value("edited").toBool())
            about["edited"] = true;   // only when renamed, so older records stay as they were
        observed.insert("b/" + cid, about);
        const QString hash = exists ? hashOf(path) : QString();
        if (!hash.isEmpty()) {
            const QString blob = hash + "." + extensionOf(path);
            const QString name = book.value("syncName").toString().isEmpty() ? QFileInfo(path).fileName()
                                                                             : book.value("syncName").toString();
            observed.insert("bb/" + cid, QJsonObject{{"blob", blob}, {"name", name}});
            uploads.insert(blob, path);
        } else if (st.seen.contains("bb/" + cid)) {
            observed.insert("bb/" + cid, st.seen.value("bb/" + cid));   // not here now; no news
        }
        if (book.value("progress").toDouble() > 0 || !book.value("location").toString().isEmpty())
            observed.insert("bp/" + cid, QJsonObject{{"location", book.value("location").toString()},
                                                     {"progress", book.value("progress").toDouble()}});
        if (book.value("finished").toBool())
            observed.insert("bf/" + cid, true);
        if (book.value("lastOpened").toDouble() > 0)
            observed.insert("bo/" + cid, book.value("lastOpened").toDouble());
        QStringList in = book.value("collections").toVariant().toStringList();
        if (!in.isEmpty()) {
            in.sort();
            observed.insert("bc/" + cid, QJsonArray::fromStringList(in));
        }
    }

    // Highlights, notes and bookmarks, and outlines, for every book in
    // sync (even one taken off the shelf: its notes stay).
    for (auto it = st.books.cbegin(); it != st.books.cend(); ++it) {
        const QString cid = it.key(), lid = it.value();
        const QString notesPath = p.annotations + "/" + lid + ".json";
        bool missing = false;
        if (!readJson(notesPath, &doc, &missing))
            return fail(notesPath);
        QJsonArray items = missing ? QJsonArray() : doc.object().value("annotations").toArray();
        notes.insert(lid, items);
        for (const QJsonValue &v : std::as_const(items)) {
            const QString aid = v.toObject().value("id").toString();
            if (!aid.isEmpty() && !aid.contains('/'))
                observed.insert("n/" + cid + "/" + aid, v);
        }
        const QString outlinePath = p.outlines + "/" + lid + ".json";
        if (!readJson(outlinePath, &doc, &missing))
            return fail(outlinePath);
        if (!missing) {
            const QJsonObject outline = doc.object();
            outlines.insert(lid, outline);
            if (outline.value("complete").toBool())
                observed.insert("o/" + cid, outline);
            else {
                busyOutlines.insert(lid);   // being made: no news yet
                if (st.seen.contains("o/" + cid))
                    observed.insert("o/" + cid, st.seen.value("o/" + cid));
            }
        }
    }

    // Flashcards.
    bool missing = false;
    if (!readJson(p.cards, &doc, &missing))
        return fail(p.cards);
    for (const QJsonValue &v : doc.object().value("cards").toArray()) {
        QJsonObject card = v.toObject();
        const QString id = card.value("id").toString();
        if (id.isEmpty())
            continue;
        cards.insert(id, card);
        card["bookId"] = toSync(card.value("bookId").toString());
        observed.insert("k/" + id, card);
    }

    // Workspaces.
    static const QRegularExpression simple("^[0-9A-Za-z_-]{1,64}$");
    for (const QString &wid : QDir(p.workspaces).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString path = p.workspaces + "/" + wid + "/workspace.json";
        if (!simple.match(wid).hasMatch() || !QFileInfo::exists(path))
            continue;
        if (!readJson(path, &doc) || !doc.isObject())
            return fail(path);
        QJsonObject w = doc.object();
        w.remove("id");
        w.remove("updated");
        workspaces.insert(wid, w);
        QJsonObject meta = w;
        meta.remove("decks");
        meta.remove("plan");
        QJsonArray bookIds = meta.value("books").toArray();
        for (qsizetype i = 0; i < bookIds.size(); ++i)
            bookIds[i] = toSync(bookIds[i].toString());
        if (meta.contains("books"))
            meta["books"] = bookIds;
        observed.insert("w/" + wid, meta);
        if (!w.value("plan").toObject().isEmpty())
            observed.insert("wp/" + wid, w.value("plan"));
        QJsonArray order;
        for (const QJsonValue &v : w.value("decks").toArray()) {
            QJsonObject deck = v.toObject();
            const QString deckId = deck.value("id").toString();
            if (deckId.isEmpty() || deckId.contains('/'))
                continue;
            order << deckId;
            const QString key = "wd/" + wid + "/" + deckId;
            const QJsonObject seenBlobs = st.seen.value(key).toObject().value("_blobs").toObject();
            QJsonObject blobs;
            for (const QString &rel : deckFiles(deck)) {
                const QString file = p.workspaces + "/" + wid + "/" + rel;
                const QString hash = hashOf(file);
                if (!hash.isEmpty()) {
                    const QString blob = hash + "." + extensionOf(rel);
                    blobs[rel] = blob;
                    uploads.insert(blob, file);
                } else if (seenBlobs.contains(rel)) {
                    blobs[rel] = seenBlobs.value(rel);   // not here yet; no news
                }
            }
            deck = translateDeck(deck, true);
            deck["_blobs"] = blobs;
            observed.insert(key, deck);
        }
        observed.insert("wo/" + wid, order);
    }
    return true;
}

// This computer's own changes since last time become pieces, newer than
// whatever they replace. A computer's first round counts as old news, so
// joining a sync never overrules what the others already have.
void Round::stamp() {
    QSet<QString> keys(observed.keyBegin(), observed.keyEnd());
    for (auto it = st.seen.cbegin(); it != st.seen.cend(); ++it)
        keys.insert(it.key());
    for (const QString &key : std::as_const(keys)) {
        const QJsonValue mine = observed.value(key, QJsonValue(QJsonValue::Undefined));
        if (same(mine, st.seen.value(key, QJsonValue(QJsonValue::Undefined))))
            continue;
        if (!parse(key).valid)
            continue;
        Entry e{present(mine) ? mine : QJsonValue(QJsonValue::Null), fresh ? 1 : started, me};
        const auto had = merged.constFind(key);
        if (had != merged.constEnd()) {
            if (fresh && !newer(e, *had))
                continue;
            if (!fresh)
                e.t = std::max(started, had->t + 1);
        }
        merged.insert(key, e);
    }
}

void Round::plan() {
    for (auto it = merged.cbegin(); it != merged.cend(); ++it)
        unitKeys[parse(it.key()).unit()].insert(it.key());
    for (auto it = observed.cbegin(); it != observed.cend(); ++it)
        unitKeys[parse(it.key()).unit()].insert(it.key());

    // Books first: the others need their ids here.
    QStringList units = unitKeys.keys();
    std::stable_sort(units.begin(), units.end(), [](const QString &a, const QString &b) {
        return a.startsWith("book:") > b.startsWith("book:");
    });
    for (const QString &unit : std::as_const(units)) {
        const QString id = unit.section(':', 1);
        if (unit.startsWith("book:"))
            planBook(id);
        else if (unit == "collections")
            planCollections();
        else if (unit.startsWith("notes:"))
            planNotes(id);
        else if (unit.startsWith("card:"))
            planCard(id);
        else if (unit.startsWith("ws:"))
            planWorkspace(id);
        else if (unit.startsWith("outline:"))
            planOutline(id);
    }
}

void Round::planBook(const QString &cid) {
    const QSet<QString> keys = unitKeys.value("book:" + cid);
    bool differs = false;
    for (const QString &key : keys)
        differs = differs || !same(want(key), observed.value(key, QJsonValue(QJsonValue::Undefined)));
    const QJsonObject b = want("b/" + cid).toObject(), bb = want("bb/" + cid).toObject();
    QString lid = st.books.value(cid);
    const bool here = !lid.isEmpty() && books.contains(lid);
    const QString blob = bb.value("blob").toString();
    const bool blobOk = blobName().match(blob).hasMatch();

    if (b.isEmpty()) {
        if (here) {
            Unit unit{"book", lid};
            unit.before = books.value(lid);
            unit.remove = true;
            const QString path = books.value(lid).value("path").toString();
            if (st.created.contains(path))
                unit.dropFiles << path;
            for (const QString &key : keys)
                unit.seen.insert(key, QJsonValue::Undefined);
            out.units << unit;
        } else {
            for (const QString &key : keys)
                keep(key, observed.value(key, QJsonValue(QJsonValue::Undefined)));
        }
        return;
    }

    // Where its file is (or will be) here.
    QJsonObject book = here ? books.value(lid) : QJsonObject();
    QString path = book.value("path").toString();
    const QString format = b.value("format").toString();
    if (!here) {
        if (!QDir().mkpath(p.books))
            return;
        const QString dir = QFileInfo(p.books).canonicalFilePath();
        const QString name = safeFileName(bb.value("name").toString().isEmpty() ? b.value("title").toString()
                                                                                : bb.value("name").toString(),
                                          format);
        const QString base = QFileInfo(name).completeBaseName(), suffix = QFileInfo(name).suffix();
        path = dir + "/" + name;
        // A different file by that name already here: number this one.
        for (int n = 2; QFileInfo::exists(path) && (!blobOk || hashOf(path) != blob.left(20)); ++n)
            path = dir + "/" + base + " (" + QString::number(n) + ")" + (suffix.isEmpty() ? "" : "." + suffix);
        lid = Library::idForPath(QFileInfo::exists(path) ? QFileInfo(path).canonicalFilePath() : path);
        st.books.insert(cid, lid);
        localToCid.insert(lid, cid);
    }

    // Its file, when it isn't here or is an older copy sync made.
    bool fileArrived = false;
    bool fileMatches = blobOk && QFileInfo(path).isFile() && hashOf(path) == blob.left(20);
    if (blobOk && !fileMatches && (!QFileInfo::exists(path) || st.created.contains(path))) {
        const QString source = root + "/files/" + blob;
        if (transfers && QFileInfo(source).isFile() && copyVerified(source, path, blob.left(20))) {
            st.created.insert(path);
            fileArrived = fileMatches = true;
        } else {
            ++out.waiting;
        }
    }
    if (!differs && !fileArrived && here) {
        for (const QString &key : keys)
            keep(key, observed.value(key, QJsonValue(QJsonValue::Undefined)));
        return;
    }

    QJsonObject after = book;
    after["id"] = lid;
    after["path"] = path;
    for (const QString &field : {QStringLiteral("title"), QStringLiteral("author"), QStringLiteral("format"),
                                 QStringLiteral("added")})
        after[field] = b.value(field);
    if (b.value("edited").toBool())
        after["edited"] = true;
    else
        after.remove("edited");
    if (!bb.value("name").toString().isEmpty())
        after["syncName"] = bb.value("name");
    const QJsonObject bp = want("bp/" + cid).toObject();
    if (bp.isEmpty()) {
        after.remove("location");
        after.remove("progress");
    } else {
        after["location"] = bp.value("location");
        after["progress"] = bp.value("progress");
    }
    if (want("bf/" + cid).toBool())
        after["finished"] = true;
    else
        after.remove("finished");
    if (present(want("bo/" + cid)))
        after["lastOpened"] = want("bo/" + cid);
    else
        after.remove("lastOpened");
    if (present(want("bc/" + cid)))
        after["collections"] = want("bc/" + cid);
    else
        after.remove("collections");

    Unit unit{"book", lid};
    if (here)
        unit.before = book;
    unit.after = after;
    unit.refreshCover = fileArrived;
    for (const QString &key : keys) {
        // The file's piece is only as seen once the file here is that file.
        if (key.startsWith("bb/") && !fileMatches)
            continue;
        unit.seen.insert(key, want(key));
    }
    if (same(unit.before, unit.after) && !fileArrived) {
        for (auto it = unit.seen.cbegin(); it != unit.seen.cend(); ++it)
            keep(it.key(), it.value());
        return;
    }
    out.units << unit;
}

void Round::planCollections() {
    const QSet<QString> keys = unitKeys.value("collections");
    QStringList wanted;
    for (const QString &key : keys)
        if (present(want(key)))
            wanted << key.mid(2);
    wanted.sort(Qt::CaseInsensitive);
    QStringList have = collections;
    have.sort(Qt::CaseInsensitive);
    if (wanted == have) {
        for (const QString &key : keys)
            keep(key, want(key));
        return;
    }
    Unit unit{"collections", {}};
    unit.before = QJsonArray::fromStringList(collections);
    unit.after = QJsonArray::fromStringList(wanted);
    for (const QString &key : keys)
        unit.seen.insert(key, want(key));
    out.units << unit;
}

void Round::planNotes(const QString &cid) {
    const QSet<QString> keys = unitKeys.value("notes:" + cid);
    const QString lid = st.books.value(cid);
    if (lid.isEmpty())
        return;   // the book isn't here; they wait
    bool differs = false;
    for (const QString &key : keys)
        differs = differs || !same(want(key), observed.value(key, QJsonValue(QJsonValue::Undefined)));
    if (!differs) {
        for (const QString &key : keys)
            keep(key, want(key));
        return;
    }
    const QJsonArray before = notes.value(lid);
    const QString prefix = "n/" + cid + "/";
    QJsonArray after;
    QSet<QString> placed;
    for (const QJsonValue &v : before) {
        const QString aid = v.toObject().value("id").toString();
        const QJsonValue w = want(prefix + aid);
        placed.insert(aid);
        if (aid.isEmpty())
            after << v;
        else if (present(w))
            after << w;
    }
    QList<QJsonObject> added;
    for (const QString &key : keys) {
        const QString aid = key.mid(prefix.size());
        if (!placed.contains(aid) && present(want(key)))
            added << want(key).toObject();
    }
    std::sort(added.begin(), added.end(), [](const QJsonObject &a, const QJsonObject &b) {
        const double x = a.value("created").toDouble(), y = b.value("created").toDouble();
        return x != y ? x < y : a.value("id").toString() < b.value("id").toString();
    });
    for (const QJsonObject &a : std::as_const(added))
        after << a;
    Unit unit{"notes", lid};
    unit.before = before;
    unit.after = after;
    for (const QString &key : keys)
        unit.seen.insert(key, want(key));
    out.units << unit;
}

void Round::planCard(const QString &id) {
    const QString key = "k/" + id;
    const QJsonValue w = want(key);
    if (same(w, observed.value(key, QJsonValue(QJsonValue::Undefined)))) {
        keep(key, w);
        return;
    }
    Unit unit{"card", id};
    if (cards.contains(id))
        unit.before = cards.value(id);
    if (present(w)) {
        QJsonObject card = w.toObject();
        card["bookId"] = toLocal(card.value("bookId").toString());
        unit.after = card;
    } else {
        unit.remove = true;
    }
    unit.seen.insert(key, w);
    if (!unit.remove || cards.contains(id))
        out.units << unit;
    else
        keep(key, w);
}

void Round::planWorkspace(const QString &wid) {
    const QSet<QString> keys = unitKeys.value("ws:" + wid);
    const QString dir = p.workspaces + "/" + wid;
    const bool here = workspaces.contains(wid);
    const QJsonValue meta = want("w/" + wid);
    if (!present(meta)) {
        if (here) {
            Unit unit{"ws", wid};
            unit.before = workspaces.value(wid);
            unit.remove = true;
            for (const QString &key : keys)
                unit.seen.insert(key, QJsonValue::Undefined);
            out.units << unit;
        } else {
            for (const QString &key : keys)
                keep(key, want(key));
        }
        return;
    }
    bool differs = false;
    for (const QString &key : keys)
        differs = differs || !same(want(key), observed.value(key, QJsonValue(QJsonValue::Undefined)));
    if (!differs) {
        for (const QString &key : keys)
            keep(key, want(key));
        return;
    }

    QJsonObject w = meta.toObject();
    if (w.contains("books")) {
        QJsonArray ids = w.value("books").toArray();
        for (qsizetype i = 0; i < ids.size(); ++i)
            ids[i] = toLocal(ids[i].toString());
        w["books"] = ids;
    }
    if (present(want("wp/" + wid)))
        w["plan"] = want("wp/" + wid);
    QStringList deckIds;
    for (const QJsonValue &v : want("wo/" + wid).toArray())
        deckIds << v.toString();
    QStringList extra;
    const QString deckPrefix = "wd/" + wid + "/";
    for (const QString &key : keys)
        if (key.startsWith(deckPrefix) && present(want(key)) && !deckIds.contains(key.mid(deckPrefix.size())))
            extra << key.mid(deckPrefix.size());
    extra.sort();
    deckIds += extra;
    QJsonArray decks;
    QSet<QString> wantedFiles;
    for (const QString &deckId : std::as_const(deckIds)) {
        const QJsonValue v = want(deckPrefix + deckId);
        if (!present(v))
            continue;
        QJsonObject deck = v.toObject();
        const QJsonObject blobs = deck.take("_blobs").toObject();
        for (auto it = blobs.begin(); it != blobs.end(); ++it) {
            const QString rel = it.key(), blob = it.value().toString();
            if (!safeRelative(rel) || !blobName().match(blob).hasMatch())
                continue;
            wantedFiles.insert(rel);
            const QString file = dir + "/" + rel;
            if (hashOf(file) == blob.left(20))
                continue;
            const QString source = root + "/files/" + blob;
            if (!(transfers && QFileInfo(source).isFile() && copyVerified(source, file, blob.left(20))))
                ++out.waiting;
        }
        for (const QString &rel : deckFiles(deck))
            wantedFiles.insert(rel);
        decks << translateDeck(deck, false);
    }
    w["decks"] = decks;

    Unit unit{"ws", wid};
    if (here)
        unit.before = workspaces.value(wid);
    unit.after = w;
    for (const QString &key : keys)
        unit.seen.insert(key, want(key));
    // Files of decks that are gone.
    for (const QJsonValue &v : workspaces.value(wid).value("decks").toArray())
        for (const QString &rel : deckFiles(v.toObject()))
            if (!wantedFiles.contains(rel))
                unit.dropFiles << dir + "/" + rel;
    if (same(unit.before, unit.after) && unit.dropFiles.isEmpty()) {
        for (auto it = unit.seen.cbegin(); it != unit.seen.cend(); ++it)
            keep(it.key(), it.value());
        return;
    }
    out.units << unit;
}

void Round::planOutline(const QString &cid) {
    const QString key = "o/" + cid;
    const QString lid = st.books.value(cid);
    if (lid.isEmpty() || busyOutlines.contains(lid))
        return;
    const QJsonValue w = want(key);
    if (same(w, observed.value(key, QJsonValue(QJsonValue::Undefined)))) {
        keep(key, w);
        return;
    }
    Unit unit{"outline", lid};
    if (outlines.contains(lid))
        unit.before = outlines.value(lid);
    if (present(w))
        unit.after = w;
    else
        unit.remove = true;
    unit.seen.insert(key, w);
    out.units << unit;
}

void Round::upload() {
    for (auto it = uploads.cbegin(); it != uploads.cend(); ++it) {
        const QString target = root + "/files/" + it.key();
        if (QFileInfo::exists(target))
            continue;
        copyVerified(it.value(), target, {});
    }
}

void Round::publish() {
    QMap<QString, QJsonObject> groups;
    for (auto it = merged.cbegin(); it != merged.cend(); ++it)
        groups[parse(it.key()).group()].insert(it.key(), entryJson(it.value()));
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        const QByteArray bytes =
            QJsonDocument(QJsonObject{{"format", kFormat}, {"device", me}, {"entries", it.value()}})
                .toJson(QJsonDocument::Compact);
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
        const QString path = root + "/devices/" + me + "/" + it.key() + ".json";
        if (st.published.value(it.key()) == hash && QFileInfo::exists(path))
            continue;
        if (writeFile(path, bytes))
            st.published.insert(it.key(), hash);
        else
            out.error = QCoreApplication::translate("Sync", "Couldn't write to the sync folder.");
    }
}

// Books and slides nothing uses any more go a week after that's noticed
// (a computer may have put a file there before telling the others about it).
void Round::collect() {
    QSet<QString> used;
    for (auto it = merged.cbegin(); it != merged.cend(); ++it) {
        if (it.key().startsWith("bb/"))
            used.insert(it->v.toObject().value("blob").toString());
        else if (it.key().startsWith("wd/"))
            for (const QJsonValue &v : it->v.toObject().value("_blobs").toObject())
                used.insert(v.toString());
    }
    const qint64 week = 7LL * 24 * 3600 * 1000;
    QSet<QString> seenNow;
    for (const QFileInfo &info : QDir(root + "/files").entryInfoList(QDir::Files)) {
        const QString name = info.fileName();
        if (name.endsWith(".part")) {
            if (info.lastModified().toMSecsSinceEpoch() < started - 24 * 3600 * 1000)
                QFile::remove(info.absoluteFilePath());
            continue;
        }
        if (used.contains(name)) {
            out.usedBytes += double(info.size());
            continue;
        }
        if (!blobName().match(name).hasMatch())
            continue;
        seenNow.insert(name);
        const qint64 first = st.orphans.value(name, started);
        st.orphans.insert(name, first);
        if (started - first > week && QFile::remove(info.absoluteFilePath()))
            st.orphans.remove(name);
        else
            out.usedBytes += double(info.size());
    }
    for (auto it = st.orphans.begin(); it != st.orphans.end();)
        it = seenNow.contains(it.key()) ? std::next(it) : st.orphans.erase(it);
}

void Round::note() {
    if (started - st.noted < 10 * 60 * 1000 && QFileInfo::exists(root + "/devices/" + me + "/device.json"))
        return;
    const QJsonObject device{{"name", QSysInfo::machineHostName()},
                             {"system", QSysInfo::prettyProductName()},
                             {"version", QCoreApplication::applicationVersion()},
                             {"lastSync", double(started)}};
    if (writeFile(root + "/devices/" + me + "/device.json", QJsonDocument(device).toJson()))
        st.noted = started;
}

QJsonObject entriesJson(const Entries &entries) {
    QJsonObject o;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it)
        o.insert(it.key(), entryJson(it.value()));
    return o;
}

} // namespace

void loadState(State &st, const QString &path, const QString &device) {
    st = State{};
    st.loaded = true;
    st.device = device;
    QJsonDocument doc;
    if (!readJson(path, &doc) || !doc.isObject())
        return;
    const QJsonObject o = doc.object();
    // Hashes of files here hold whatever computer this is.
    const QJsonObject hashes = o.value("hashes").toObject();
    for (auto it = hashes.begin(); it != hashes.end(); ++it)
        st.hashes.insert(it.key(), it.value().toArray());
    // The rest belongs to one computer; another's (a backup restored here)
    // would mislead, so it starts over.
    if (o.value("device").toString() != device || o.value("format").toInt() != kFormat)
        return;
    const QJsonObject merged = o.value("merged").toObject();
    for (auto it = merged.begin(); it != merged.end(); ++it)
        st.merged.insert(it.key(), entryFrom(it.value()));
    const QJsonObject seen = o.value("seen").toObject();
    for (auto it = seen.begin(); it != seen.end(); ++it)
        st.seen.insert(it.key(), it.value());
    const QJsonObject books = o.value("books").toObject();
    for (auto it = books.begin(); it != books.end(); ++it)
        st.books.insert(it.key(), it.value().toString());
    for (const QJsonValue &v : o.value("created").toArray())
        st.created.insert(v.toString());
    const QJsonObject orphans = o.value("orphans").toObject();
    for (auto it = orphans.begin(); it != orphans.end(); ++it)
        st.orphans.insert(it.key(), qint64(it.value().toDouble()));
    const QJsonObject published = o.value("published").toObject();
    for (auto it = published.begin(); it != published.end(); ++it)
        st.published.insert(it.key(), it.value().toString());
    st.noted = qint64(o.value("noted").toDouble());
}

QByteArray stateBytes(const State &st) {
    QJsonObject seen, books, hashes, orphans, published;
    for (auto it = st.seen.cbegin(); it != st.seen.cend(); ++it)
        seen.insert(it.key(), it.value());
    for (auto it = st.books.cbegin(); it != st.books.cend(); ++it)
        books.insert(it.key(), it.value());
    for (auto it = st.hashes.cbegin(); it != st.hashes.cend(); ++it)
        if (QFileInfo::exists(it.key()))
            hashes.insert(it.key(), it.value());
    for (auto it = st.orphans.cbegin(); it != st.orphans.cend(); ++it)
        orphans.insert(it.key(), double(it.value()));
    for (auto it = st.published.cbegin(); it != st.published.cend(); ++it)
        published.insert(it.key(), it.value());
    QStringList created(st.created.cbegin(), st.created.cend());
    created.sort();
    const QJsonObject o{{"format", kFormat}, {"device", st.device}, {"merged", entriesJson(st.merged)},
                        {"seen", seen}, {"books", books}, {"hashes", hashes},
                        {"created", QJsonArray::fromStringList(created)}, {"orphans", orphans},
                        {"published", published}, {"noted", double(st.noted)}};
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

Output runRound(const Paths &paths, const QString &root, bool transfers, State state, Cache cache) {
    Output out;
    out.state = std::move(state);
    out.cache = std::move(cache);
    Round(paths, root, transfers, out).run();
    return out;
}

} // namespace SyncEngine

using namespace SyncEngine;

namespace {

Paths pathsFor(const QString &data) {
    return Paths{data, data + "/library.json", data + "/annotations", data + "/cards.json",
                 data + "/workspaces", data + "/outlines", data + "/books"};
}

QString stateFile(const QString &data) { return data + "/sync-state.json"; }

} // namespace

Sync::Sync(Library *library, Annotations *annotations, Cards *cards, Workspaces *workspaces, Outlines *outlines,
           FilePicker *picker, const QString &configFile, QObject *parent)
    : QObject(parent), m_library(library), m_annotations(annotations), m_cards(cards), m_workspaces(workspaces),
      m_outlines(outlines), m_picker(picker),
      m_configFile(!configFile.isEmpty() ? configFile
#ifdef Q_OS_WIN
                   // Beside the data folder, not in it (on Windows the config
                   // and data locations are one), so backups leave it out.
                   : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/shelf-sync.ini"),
#else
                   : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/shelf/sync.ini"),
#endif
      m_syncState(std::make_unique<State>()), m_cache(std::make_unique<Cache>()) {
    if (m_picker) {
        m_picker->kind = "folder";
        connect(m_picker, &FilePicker::picked, this, [this](const QStringList &paths) {
            if (!paths.isEmpty())
                setFolder(paths.first());
        });
        connect(m_picker, &FilePicker::failed, this, [this](const QString &why) { setStatus("failed", why); });
    }
    // A change here goes out a little later, gathered with the ones after it.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(8000);
    connect(&m_debounce, &QTimer::timeout, this, &Sync::syncNow);
    // And the other computers' changes are looked for every minute.
    m_poll.setInterval(60000);
    connect(&m_poll, &QTimer::timeout, this, &Sync::syncNow);

    if (m_library)
        connect(m_library, &Library::saved, this, &Sync::markDirty);
    if (m_annotations)
        connect(m_annotations, &Annotations::changed, this, &Sync::markDirty);
    if (m_cards)
        connect(m_cards, &Cards::changed, this, &Sync::markDirty);
    if (m_workspaces) {
        connect(m_workspaces, &Workspaces::changed, this, &Sync::markDirty);
        connect(m_workspaces, &Workspaces::listChanged, this, &Sync::markDirty);
    }
    if (m_outlines)
        connect(m_outlines, &Outlines::changed, this, &Sync::markDirty);
    if (QCoreApplication *app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, &Sync::quit);
    start();
}

Sync::~Sync() {
    if (m_worker) {
        m_worker->wait();
        delete m_worker;
    }
}

QString Sync::dataDir() const {
    return m_library ? m_library->dataDirectory()
                     : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/shelf";
}

QString Sync::folder() const { return QSettings(m_configFile, QSettings::IniFormat).value("folder").toString(); }

double Sync::lastSync() const { return QSettings(m_configFile, QSettings::IniFormat).value("lastSync", 0).toDouble(); }

QString Sync::deviceId() const {
    QSettings settings(m_configFile, QSettings::IniFormat);
    QString id = settings.value("device").toString();
    if (!hexId().match(id).hasMatch()) {
        id = QUuid::createUuid().toString(QUuid::Id128);
        settings.setValue("device", id);
    }
    return id;
}

QString Sync::rootFor(const QString &chosen) {
    const QFileInfo info(chosen);
    if (info.fileName().compare("Shelf", Qt::CaseInsensitive) == 0 || QFileInfo(chosen + "/devices").isDir())
        return info.absoluteFilePath();
    return info.absoluteFilePath() + "/Shelf";
}

void Sync::start() {
    if (folder().isEmpty()) {
        m_poll.stop();
        return;
    }
    m_poll.start();
    QTimer::singleShot(3000, this, &Sync::syncNow);
}

void Sync::chooseFolder() {
    if (m_picker)
        m_picker->pickBooks(tr("Choose a folder that OneDrive, Google Drive or Dropbox keeps in sync"));
}

void Sync::setFolder(const QString &chosen) {
    if (chosen.isEmpty())
        return;
    const QString root = rootFor(chosen);
    if (!QDir().mkpath(root)) {
        setStatus("failed", tr("Can't make a folder in %1.").arg(QDir::toNativeSeparators(chosen)));
        return;
    }
    QSettings(m_configFile, QSettings::IniFormat).setValue("folder", root);
    m_devices.clear();
    setStatus("idle");
    m_poll.start();
    syncNow();
}

void Sync::stop() {
    QSettings(m_configFile, QSettings::IniFormat).remove("folder");
    m_poll.stop();
    m_debounce.stop();
    m_devices.clear();
    setStatus("idle");
}

void Sync::openFolder() const {
    if (!folder().isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder()));
}

void Sync::markDirty() {
    if (!folder().isEmpty())
        m_debounce.start();
}

void Sync::setStatus(const QString &state, const QString &message) {
    m_state = state;
    m_message = message;
    emit changed();
}

void Sync::syncNow() {
    const QString root = folder();
    if (root.isEmpty())
        return;
    if (m_worker) {
        m_again = true;
        return;
    }
    m_debounce.stop();
    if (m_library)
        m_library->flush();
    setStatus("working", m_message);
    const Paths paths = pathsFor(dataDir());
    if (!m_syncState->loaded)
        loadState(*m_syncState, stateFile(paths.data), deviceId());
    // The state goes to the worker and comes back with the result.
    auto result = std::make_shared<Output>();
    State state = std::move(*m_syncState);
    Cache cache = std::move(*m_cache);
    m_worker = QThread::create([=, state = std::move(state), cache = std::move(cache)]() mutable {
        *result = runRound(paths, root, true, std::move(state), std::move(cache));
    });
    QPointer<Sync> self(this);
    connect(m_worker, &QThread::finished, this, [this, self, result]() {
        if (!self)
            return;
        m_worker->deleteLater();
        m_worker = nullptr;
        finish(*result, true);
        if (m_again) {
            m_again = false;
            QTimer::singleShot(500, this, &Sync::syncNow);
        }
    });
    m_worker->start(QThread::LowPriority);
}

bool Sync::syncBlocking(bool transfers, bool apply) {
    const QString root = folder();
    if (root.isEmpty())
        return false;
    if (m_worker) {
        m_worker->wait();
        QCoreApplication::sendPostedEvents(this);
        if (m_worker) {   // its finish didn't run (no event loop): do it here
            m_worker->deleteLater();
            m_worker = nullptr;
        }
    }
    if (m_library)
        m_library->flush();
    const Paths paths = pathsFor(dataDir());
    if (!m_syncState->loaded)
        loadState(*m_syncState, stateFile(paths.data), deviceId());
    Output out = runRound(paths, root, transfers, std::move(*m_syncState), std::move(*m_cache));
    const bool ok = out.error.isEmpty();
    finish(out, apply);
    return ok;
}

void Sync::finish(Output &out, bool apply) {
    if (apply && out.error.isEmpty())
        applyUnits(out);
    *m_syncState = std::move(out.state);
    *m_cache = std::move(out.cache);
    if (!out.error.isEmpty()) {
        setStatus("failed", out.error);
        return;
    }
    saveState();
    QSettings(m_configFile, QSettings::IniFormat).setValue("lastSync", double(QDateTime::currentMSecsSinceEpoch()));
    m_devices = out.devices;
    m_usedBytes = out.usedBytes;
    if (out.waiting > 0)
        setStatus("waiting", tr("Waiting for %n file(s) to arrive from the cloud.", "", out.waiting));
    else
        setStatus("idle");
}

void Sync::applyUnits(Output &out) {
    State &st = out.state;
    QList<QVariantMap> cardPuts;
    QStringList cardRemovals;
    QList<const Unit *> cardUnits;
    auto accept = [&](const Unit &unit) {
        for (auto it = unit.seen.cbegin(); it != unit.seen.cend(); ++it) {
            if (present(it.value()))
                st.seen.insert(it.key(), it.value());
            else
                st.seen.remove(it.key());
        }
    };
    auto removeFiles = [&](const Unit &unit, const QString &inside) {
        const QString base = QDir::cleanPath(inside) + "/";
        for (const QString &file : unit.dropFiles) {
            if (!QDir::cleanPath(file).startsWith(base))
                continue;
            QFile::remove(file);
            st.created.remove(file);
        }
    };

    for (const Unit &unit : std::as_const(out.units)) {
        if (unit.kind == "book" && m_library) {
            const QJsonObject current = m_library->record(unit.id);
            const QJsonValue now = current.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(current);
            if (!same(now, unit.before))
                continue;   // changed meanwhile: next round
            if (unit.remove) {
                m_library->dropRecord(unit.id);
                removeFiles(unit, dataDir() + "/books");
            } else {
                m_library->putRecord(unit.id, unit.after.toObject(), unit.refreshCover);
            }
            accept(unit);
        } else if (unit.kind == "collections" && m_library) {
            if (!same(QJsonArray::fromStringList(m_library->collections()), unit.before)) {
                QStringList a = m_library->collections(), b = unit.before.toVariant().toStringList();
                a.sort(Qt::CaseInsensitive);
                b.sort(Qt::CaseInsensitive);
                if (a != b)
                    continue;
            }
            m_library->setCollections(unit.after.toVariant().toStringList());
            accept(unit);
        } else if (unit.kind == "notes" && m_annotations) {
            if (!same(m_annotations->records(unit.id), unit.before))
                continue;
            m_annotations->putRecords(unit.id, unit.after.toArray());
            accept(unit);
        } else if (unit.kind == "card" && m_cards) {
            const QVariantMap current = m_cards->record(unit.id);
            const QJsonValue now =
                current.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(QJsonObject::fromVariantMap(current));
            if (!same(now, unit.before))
                continue;
            if (unit.remove)
                cardRemovals << unit.id;
            else
                cardPuts << unit.after.toObject().toVariantMap();
            cardUnits << &unit;
        } else if (unit.kind == "ws" && m_workspaces) {
            const QVariantMap current = m_workspaces->record(unit.id);
            const QJsonValue now =
                current.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(QJsonObject::fromVariantMap(current));
            if (!same(now, unit.before))
                continue;
            if (unit.remove) {
                m_workspaces->dropRecord(unit.id);
            } else {
                if (!same(unit.before, unit.after))
                    m_workspaces->putRecord(unit.id, unit.after.toObject().toVariantMap());
                removeFiles(unit, m_workspaces->folder(unit.id));
            }
            accept(unit);
        } else if (unit.kind == "outline") {
            const QString path = dataDir() + "/outlines/" + unit.id + ".json";
            QJsonDocument doc;
            bool missing = false;
            if (!readJson(path, &doc, &missing))
                continue;
            const QJsonValue now = missing ? QJsonValue(QJsonValue::Undefined) : QJsonValue(doc.object());
            if (!same(now, unit.before))
                continue;
            if (unit.remove)
                QFile::remove(path);
            else if (!writeFile(path, QJsonDocument(unit.after.toObject()).toJson()))
                continue;
            if (m_outlines)
                m_outlines->reloadSaved(unit.id);
            accept(unit);
        }
    }
    if (m_cards && !cardUnits.isEmpty()) {
        m_cards->putRecords(cardPuts, cardRemovals);
        for (const Unit *unit : std::as_const(cardUnits))
            accept(*unit);
    }
}

void Sync::saveState() {
    if (!writeFile(stateFile(dataDir()), stateBytes(*m_syncState)))
        qWarning("Sync: couldn't save the sync state");
}

void Sync::quit() {
    if (folder().isEmpty())
        return;
    // Whatever changed in the last few seconds still goes out.
    if (m_worker || m_debounce.isActive())
        syncBlocking(false, false);
}
