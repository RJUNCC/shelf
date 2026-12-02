#pragma once

#include "booksearch.h"

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QVariant>
#include <atomic>
#include <functional>
#include <memory>

class Library;
class Ollama;
class Workspaces;

// "Ask Shelf": a question about anything being studied. Finds the passages
// of the books and slides in scope that best answer it (BM25 over all of
// them together, so they compete fairly, at most a few from one source),
// asks the local model to explain with citations and to pick what is worth
// reading, and looks up encyclopedia articles for further reading.
class Asker : public QObject {
    Q_OBJECT
    // "", "finding", "thinking", "done" or "failed".
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // The questions so far, oldest first: [{question, scope, answer, passages,
    // read: [{n, why, passage}], learnMore: [{title, description, url, bookId}],
    // general (bool: the passages didn't cover it)}].
    Q_PROPERTY(QVariantList history READ history NOTIFY changed)

public:
    using Reply = std::function<void(const QString &answer, const QString &error)>;
    using Ask = std::function<void(const QString &system, const QString &prompt, const QJsonObject &schema, const Reply &done)>;
    using Fetch = std::function<void(const QUrl &url, const std::function<void(const QByteArray &)> &done)>;

    // Where a unit came from.
    struct Source {
        QString kind;        // "book" or "slide"
        QString id;          // the book, or the workspace
        QString title;       // the book's, or the deck's
        QString deckId;
        QString format;
    };

    static constexpr int passageCount = 8;
    static constexpr int perSource = 3;

    Asker(Library *library, Workspaces *workspaces, Ollama *ollama, QObject *parent = nullptr);
    ~Asker() override;

    void setAsk(const Ask &ask) { m_ask = ask; }
    void setFetch(const Fetch &fetch) { m_fetch = fetch; }

    QString state() const { return m_state; }
    QString error() const { return m_error; }
    QVariantList history() const { return m_history; }

    // `scope`: "all", "workspace:<id>" or "book:<id>".
    Q_INVOKABLE void ask(const QString &question, const QString &scope);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clear();
    // What a scope is called ("Everything", the workspace's or book's name).
    Q_INVOKABLE QString scopeName(const QString &scope) const;

    // The pieces, for tests.
    static QVariantList pick(const QList<BookSearch::Unit> &units, const QList<Source> &sources, const QString &question,
                             int count = passageCount, int cap = perSource);
    static QString prompt(const QString &question, const QVariantList &passages, const QVariantList &earlier);
    // The question without the words of asking ("I don't really understand
    // …, can you give me a resource"), for finding passages.
    static QString searchQuery(const QString &question);
    static QJsonObject schema();
    // The model's JSON, checked against the passages it was given.
    static QVariantMap parseAnswer(const QString &json, const QVariantList &passages);
    // Wikipedia's search API → [{title, description, url}].
    static QVariantList parseWikipedia(const QByteArray &json);

signals:
    void changed();

private:
    void setState(const QString &state, const QString &error = {});
    void think(const QString &question, const QString &scope, const QVariantList &passages);
    void lookUp(int index, const QStringList &terms);

    Library *m_library;
    Workspaces *m_workspaces;
    Ollama *m_ollama;
    Ask m_ask;
    Fetch m_fetch;
    QNetworkAccessManager m_network;
    QString m_state, m_error;
    QVariantList m_history;
    int m_generation = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;
};
