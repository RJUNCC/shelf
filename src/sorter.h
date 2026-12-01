#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QVariant>
#include <functional>

class Library;
class Ollama;

// Puts books into collections with the local model. The user names the
// collections; each book goes into the one it fits best, and books that fit
// none go to "Unsorted" or into collections the model names, as the user
// chooses. A sort is shown for review before anything changes, and can be
// undone after. New books can also be sorted as they are added (the
// "sort:newBooks" setting), straight away, with a toast to undo.
class Sorter : public QObject {
    Q_OBJECT
    // "", "sorting", "review" or "failed".
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(int done READ done NOTIFY changed)
    Q_PROPERTY(int total READ total NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // What the model suggests: [{id, title, author, collection, isNew}],
    // by collection, then title.
    Q_PROPERTY(QVariantList proposal READ proposal NOTIFY changed)
    // Every collection a book in the proposal can be moved to.
    Q_PROPERTY(QStringList targets READ targets NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)

public:
    using Reply = std::function<void(const QString &answer, const QString &error)>;
    using Ask = std::function<void(const QString &system, const QString &prompt, const QJsonObject &schema,
                                   const Reply &done)>;

    static constexpr int batchSize = 15;

    explicit Sorter(Library *library, QObject *parent = nullptr);
    ~Sorter() override;

    void setOllama(Ollama *ollama) { m_ollama = ollama; }
    // For tests: answers in place of the model. Also skips the check that
    // the model is ready.
    void setAsk(const Ask &ask) { m_ask = ask; }

    // The collection for books that fit nowhere.
    static QString unsortedName();

    QString state() const { return m_state; }
    int done() const { return m_done; }
    int total() const { return m_total; }
    QString error() const { return m_error; }
    QVariantList proposal() const { return m_proposal; }
    QStringList targets() const { return m_targets; }
    bool canUndo() const { return !m_undo.isEmpty(); }

    // The ids of every book, or only of those in no collection.
    Q_INVOKABLE QStringList bookIds(bool onlyUnsorted) const;
    // Whether the model can be asked now.
    Q_INVOKABLE bool ready() const;

    // Sorts these books into `collections`; `leftovers` is "unsorted" or
    // "invent". With no collections, the model names them all.
    Q_INVOKABLE void start(const QStringList &collections, const QStringList &ids, const QString &leftovers);
    // Stops a sort, or leaves the review without changing anything.
    Q_INVOKABLE void cancel();
    // Makes the change: [{id, collection}], a book with an empty collection
    // is left as it is. Each book keeps the collections that weren't part
    // of the sort. Returns how many books moved.
    Q_INVOKABLE int apply(const QVariantList &assignments);
    // Puts every book back where it was before the last apply or
    // automatic sort, and drops collections that made and left empty.
    Q_INVOKABLE void undo();

    // Pure helpers, for tests.
    static QString prompt(const QStringList &collections, const QString &leftovers, const QList<QVariantMap> &books);
    static QJsonObject schema(const QStringList &collections, const QString &leftovers);
    // Matches a name the model gave to one already known, whatever its
    // case and spacing; returns empty when there's none.
    static QString match(const QString &name, const QStringList &known);

signals:
    void changed();
    // New books were sorted on their own: how many, and the first one's
    // title and collection (undo() takes them all back).
    void autoSorted(int count, const QString &title, const QString &collection);

private:
    struct Run {
        QStringList collections;   // what the user gave, then any the model named
        QStringList given;
        QString leftovers;
        QList<QVariantMap> books;   // {id, title, author, about}
        QHash<QString, QString> answers;   // id → collection
        int next = 0;
        bool automatic = false;
        int generation = 0;
    };

    void gather(Run run);
    void askNext(Run run);
    void finishRun(const Run &run);
    void setState(const QString &state, const QString &error = {});
    void onBookAdded(const QString &id);
    void startAutomatic();
    void call(const QString &system, const QString &prompt, const QJsonObject &schema, const Reply &done);
    // Sets books' collections, remembering what they were for undo().
    int change(const QHash<QString, QString> &collectionById, const QStringList &sortedInto);

    Library *m_library;
    Ollama *m_ollama = nullptr;
    Ask m_ask;
    QString m_state, m_error;
    int m_done = 0, m_total = 0;
    int m_generation = 0;
    QVariantList m_proposal;
    QStringList m_targets, m_sortedInto;
    QVariantMap m_undo;   // id → collections before
    QStringList m_created;   // collections the last change made
    QStringList m_autoQueue;
    bool m_autoRunning = false;
};
