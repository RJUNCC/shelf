#include "asker.h"

#include "library.h"
#include "ollama.h"
#include "slides.h"
#include "workspaces.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QPointer>
#include <QThread>
#include <QUrlQuery>

#ifndef SHELF_VERSION
#define SHELF_VERSION "dev"
#endif

Asker::Asker(Library *library, Workspaces *workspaces, Ollama *ollama, QObject *parent)
    : QObject(parent), m_library(library), m_workspaces(workspaces), m_ollama(ollama) {}

Asker::~Asker() {
    if (m_cancel)
        *m_cancel = true;
}

void Asker::setState(const QString &state, const QString &error) {
    m_state = state;
    m_error = error;
    emit changed();
}

void Asker::cancel() {
    ++m_generation;
    if (m_cancel)
        *m_cancel = true;
    if (!m_history.isEmpty() && m_history.last().toMap().value("pending").toBool())
        m_history.removeLast();
    setState("");
}

void Asker::clear() {
    cancel();
    m_history.clear();
    emit changed();
}

QString Asker::scopeName(const QString &scope) const {
    if (scope.startsWith("workspace:"))
        return m_workspaces ? m_workspaces->workspace(scope.mid(10)).value("name").toString() : QString();
    if (scope.startsWith("book:"))
        return m_library ? m_library->record(scope.mid(5)).value("title").toString() : QString();
    return tr("Everything");
}

QVariantList Asker::pick(const QList<BookSearch::Unit> &units, const QList<Source> &sources, const QString &question,
                         int count, int cap) {
    QVariantList out;
    QHash<QString, int> taken;
    for (const auto &[score, index] : BookSearch::rank(units, question)) {
        Q_UNUSED(score);
        const Source &s = sources[index];
        const QString key = s.kind + ':' + s.id + ':' + s.deckId;
        if (taken.value(key) >= cap)
            continue;
        ++taken[key];
        const BookSearch::Unit &u = units[index];
        out << QVariantMap{{"n", int(out.size()) + 1}, {"kind", s.kind}, {"id", s.id}, {"title", s.title},
                           {"deckId", s.deckId}, {"format", s.format}, {"label", u.label}, {"target", u.target},
                           {"text", u.text.simplified().left(1500)}};
        if (out.size() >= count)
            break;
    }
    return out;
}

QString Asker::searchQuery(const QString &question) {
    static const QSet<QString> asking{
        "i", "im", "me", "my", "you", "your", "it", "its", "this", "that", "these", "those", "some", "something", "any",
        "anything", "really", "dont", "don't", "do", "does", "did", "not", "understand", "understanding", "get", "got",
        "explain", "explaining", "explanation", "help", "helps", "helped", "highlight", "highlights", "text", "resource",
        "resources", "give", "show", "tell", "better", "know", "mean", "means", "meaning", "learn", "study", "please",
        "can", "could", "would", "should", "will", "ll", "idk", "confused", "confusing", "about", "more", "what", "whats",
        "how", "why", "is", "are", "was", "the", "a", "an", "and", "or", "of", "to", "in", "on", "for", "with", "be",
        "just", "kind", "kinda", "like", "stuff", "thing", "things", "make", "sense", "bit", "little", "simple", "simply"};
    QStringList kept;
    static const QRegularExpression split(R"([^\p{L}\p{N}'+#-]+)");
    for (const QString &raw : question.split(split, Qt::SkipEmptyParts)) {
        // "that'll" → "that", "don't" → "do", "what's" → "what".
        static const QRegularExpression contraction(R"((n't|'ll|'s|'re|'ve|'d|'m|’ll|’s|’re|’ve|’d|’m|n’t)$)");
        QString w = raw.toLower();
        w.remove(contraction);
        w.remove('\'');
        if (!asking.contains(w))
            kept << raw;
    }
    // A question made only of asking words keeps them all.
    return kept.isEmpty() ? question : kept.join(' ');
}

QString Asker::prompt(const QString &question, const QVariantList &passages, const QVariantList &earlier) {
    QString text;
    if (!earlier.isEmpty()) {
        text += "Earlier in this conversation:\n";
        for (const QVariant &v : earlier) {
            const QVariantMap e = v.toMap();
            text += "Q: " + e.value("question").toString() + "\nA: " + e.value("answer").toString().left(700) + "\n";
        }
        text += "\n";
    }
    text += "The student asks: " + question + "\n\n";
    if (passages.isEmpty()) {
        text += "Nothing in the student's books or slides matched. Explain from general knowledge, simply, and say "
                "that their own material didn't cover it.\n";
    } else {
        text += "Passages from the student's own books and slides:\n";
        for (const QVariant &v : passages) {
            const QVariantMap p = v.toMap();
            text += QStringLiteral("[%1] (%2: %3, %4) %5\n")
                        .arg(p.value("n").toInt())
                        .arg(p.value("kind").toString() == "slide" ? "Slides" : "Book", p.value("title").toString(),
                             p.value("label").toString(), p.value("text").toString());
        }
        text += "\nExplain the answer simply, for a student, in Markdown with short paragraphs or bullets and an "
                "everyday example if it helps. Base it on the passages and cite them like [2]. If they don't cover "
                "something, say so briefly and explain it from general knowledge.\n"
                "Then pick the 2 to 4 passages most worth reading next, and say in a few words why each helps.\n";
    }
    text += "Finally, in learnMore, give 1 to 3 encyclopedia topic names that would help, one to four words each "
            "(like \"MapReduce\" or \"Hadoop Distributed File System\"), not descriptions of the passages.";
    return text;
}

QJsonObject Asker::schema() {
    const QJsonObject read{{"type", "object"},
                           {"properties", QJsonObject{{"n", QJsonObject{{"type", "integer"}}}, {"why", QJsonObject{{"type", "string"}}}}},
                           {"required", QJsonArray{"n", "why"}}};
    return QJsonObject{{"type", "object"},
                       {"properties", QJsonObject{{"answer", QJsonObject{{"type", "string"}}},
                                                  {"read", QJsonObject{{"type", "array"}, {"items", read}}},
                                                  {"learnMore", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}}}}},
                       {"required", QJsonArray{"answer", "read", "learnMore"}}};
}

QVariantMap Asker::parseAnswer(const QString &json, const QVariantList &passages) {
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    QVariantMap out;
    QString answer = Ollama::repairLatex(o.value("answer").toString()).trimmed();
    // Citations of passages that weren't given are dropped.
    static const QRegularExpression cite(R"(\[(\d+)\])");
    for (auto it = cite.globalMatch(answer); it.hasNext();) {
        const auto m = it.next();
        const int n = m.captured(1).toInt();
        if (n < 1 || n > passages.size())
            answer.replace(m.captured(0), QString());
    }
    out["answer"] = answer;
    QVariantList read;
    QSet<int> seen;
    for (const QJsonValue &v : o.value("read").toArray()) {
        const int n = v.toObject().value("n").toInt();
        if (n < 1 || n > passages.size() || seen.contains(n))
            continue;
        seen.insert(n);
        read << QVariantMap{{"n", n}, {"why", v.toObject().value("why").toString().trimmed()}, {"passage", passages[n - 1]}};
        if (read.size() >= 4)
            break;
    }
    out["read"] = read;
    QStringList terms;
    for (const QJsonValue &v : o.value("learnMore").toArray()) {
        // Topic names only ("MapReduce", "Hadoop Distributed File System"),
        // not sentences about the passages.
        QString t = v.toString().simplified();
        t.remove('*');
        static const QRegularExpression notATopic(R"(slide|\bp\.\s*\d|[:\[\]]|\d+\s*$)", QRegularExpression::CaseInsensitiveOption);
        if (t.isEmpty() || t.size() > 48 || t.count(' ') > 4 || notATopic.match(t).hasMatch())
            continue;
        if (!terms.contains(t, Qt::CaseInsensitive))
            terms << t;
    }
    out["terms"] = terms.mid(0, 3);
    return out;
}

QVariantList Asker::parseWikipedia(const QByteArray &json) {
    QVariantList out;
    for (const QJsonValue &v : QJsonDocument::fromJson(json).object().value("pages").toArray()) {
        const QJsonObject p = v.toObject();
        const QString key = p.value("key").toString();
        if (key.isEmpty())
            continue;
        out << QVariantMap{{"title", p.value("title").toString()},
                           {"description", p.value("description").toString()},
                           {"url", "https://en.wikipedia.org/wiki/" + QString::fromUtf8(QUrl::toPercentEncoding(key, "_()"))}};
    }
    return out;
}

void Asker::ask(const QString &question, const QString &scope) {
    const QString q = question.simplified();
    if (q.isEmpty() || m_state == "finding" || m_state == "thinking")
        return;
    // What to look through, gathered here; read on a worker thread.
    QList<BookSearch::Book> books;
    QList<BookSearch::Unit> slideUnits;
    QList<Source> slideSources;
    QSet<QString> bookIds;
    const auto addBook = [&](const QString &id) {
        const QJsonObject b = m_library->record(id);
        if (b.isEmpty() || bookIds.contains(id) || !QFileInfo::exists(b.value("path").toString()))
            return;
        bookIds.insert(id);
        books << BookSearch::Book{id, b.value("title").toString(), b.value("path").toString(), b.value("format").toString()};
    };
    const auto addWorkspace = [&](const QString &wid) {
        const QVariantMap w = m_workspaces->workspace(wid);
        for (const QVariant &d : w.value("decks").toList()) {
            const QVariantMap deck = d.toMap();
            const QVariantList slides = deck.value("slides").toList();
            for (int i = 0; i < slides.size(); ++i) {
                const Slides::Slide s = Slides::Slide::fromMap(slides[i].toMap());
                const QString text = (s.text() + "\n" + s.notes).trimmed();
                if (text.isEmpty())
                    continue;
                // The deck's name counts too: a slide in "mapreduce" is about it.
                slideUnits << BookSearch::Unit{i, tr("slide %1").arg(i + 1), deck.value("title").toString() + "\n" + text, {}};
                slideSources << Source{"slide", wid, deck.value("title").toString(), deck.value("id").toString(), {}};
            }
        }
        return w;
    };
    if (scope.startsWith("book:")) {
        addBook(scope.mid(5));
    } else if (scope.startsWith("workspace:")) {
        const QVariantMap w = addWorkspace(scope.mid(10));
        for (const QVariant &id : w.value("books").toList())
            addBook(id.toString());
    } else {
        for (const auto &b : m_library->records().keys())
            addBook(b);
        for (const QVariant &w : m_workspaces->list())
            addWorkspace(w.toMap().value("id").toString());
    }

    m_history << QVariantMap{{"question", q}, {"scope", scope}, {"pending", true}};
    setState("finding");
    if (m_cancel)
        *m_cancel = true;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const auto cancel = m_cancel;
    const int generation = ++m_generation;
    auto result = std::make_shared<QVariantList>();
    QThread *worker = QThread::create([=]() {
        QList<BookSearch::Unit> units = slideUnits;
        QList<Source> sources = slideSources;
        BookSearch search;   // its own, on this thread; the text is cached on disk
        for (const BookSearch::Book &b : books) {
            if (*cancel)
                return;
            for (const BookSearch::Unit &u : search.units(b, *cancel)) {
                units << u;
                sources << Source{"book", b.id, b.title, {}, b.format};
            }
        }
        *result = pick(units, sources, searchQuery(q));
    });
    QPointer<Asker> self(this);
    connect(worker, &QThread::finished, this, [self, worker, result, generation, q, scope]() {
        worker->deleteLater();
        if (self && generation == self->m_generation)
            self->think(q, scope, *result);
    });
    worker->start(QThread::LowPriority);
}

void Asker::think(const QString &question, const QString &scope, const QVariantList &passages) {
    QVariantMap entry = m_history.last().toMap();
    entry["passages"] = passages;
    m_history.last() = entry;
    if (!m_ask && (!m_ollama || m_ollama->status() != "ready")) {
        // No AI: what the books and slides say is still worth showing.
        entry.remove("pending");
        entry["answer"] = QString();
        entry["noAi"] = true;
        QVariantList read;
        for (int i = 0; i < std::min<int>(4, int(passages.size())); ++i)
            read << QVariantMap{{"n", i + 1}, {"why", QString()}, {"passage", passages[i]}};
        entry["read"] = read;
        m_history.last() = entry;
        setState("done");
        lookUp(int(m_history.size()) - 1, {searchQuery(question).left(60)});
        return;
    }
    setState("thinking");
    QVariantList earlier;
    for (int i = std::max(0, int(m_history.size()) - 3); i < m_history.size() - 1; ++i)
        earlier << m_history[i];
    const int generation = m_generation;
    QPointer<Asker> self(this);
    const Reply done = [self, generation, passages, question](const QString &answer, const QString &error) {
        if (!self || generation != self->m_generation)
            return;
        if (!error.isEmpty()) {
            self->m_history.removeLast();
            self->setState("failed", error);
            return;
        }
        QVariantMap e = self->m_history.last().toMap();
        const QVariantMap parsed = parseAnswer(answer, passages);
        e.remove("pending");
        e["answer"] = parsed.value("answer");
        e["read"] = parsed.value("read");
        e["general"] = passages.isEmpty();
        self->m_history.last() = e;
        self->setState("done");
        // The question's own subject first (when it is a few words), then the model's.
        QStringList terms = parsed.value("terms").toStringList();
        const QString subject = searchQuery(question);
        if (subject.count(' ') < 4 && !terms.contains(subject, Qt::CaseInsensitive))
            terms.prepend(subject);
        terms = terms.mid(0, 3);
        self->lookUp(int(self->m_history.size()) - 1, terms);
    };
    const QString system = QStringLiteral("You are a patient tutor helping a university student understand their course "
                                          "material. Answer only with JSON in the requested shape.");
    if (m_ask)
        m_ask(system, prompt(question, passages, earlier), schema(), done);
    else
        m_ollama->ask(system, prompt(question, passages, earlier), schema(), done);
}

// Further reading: articles already saved that match, then Wikipedia's.
void Asker::lookUp(int index, const QStringList &terms) {
    if (index < 0 || index >= m_history.size() || terms.isEmpty())
        return;
    QVariantList found;
    QSet<QString> urls;
    const auto records = m_library->records();
    for (auto it = records.begin(); it != records.end(); ++it) {
        const QString source = it.value().value("source").toString();
        const QString title = it.value().value("title").toString();
        if (source.isEmpty())
            continue;
        for (const QString &t : terms)
            if (title.contains(t, Qt::CaseInsensitive)) {
                found << QVariantMap{{"title", title}, {"description", tr("Saved in your library")}, {"url", source},
                                     {"bookId", it.key()}};
                urls.insert(source);
                break;
            }
    }
    auto pending = std::make_shared<int>(int(terms.size()));
    auto results = std::make_shared<QVariantList>(found);
    auto seen = std::make_shared<QSet<QString>>(urls);
    const int generation = m_generation;
    QPointer<Asker> self(this);
    const auto finish = [self, index, generation, pending, results]() {
        if (--*pending > 0 || !self || index >= self->m_history.size())
            return;
        QVariantMap e = self->m_history[index].toMap();
        e["learnMore"] = results->mid(0, 6);
        self->m_history[index] = e;
        emit self->changed();
    };
    for (const QString &term : terms) {
        QUrl url("https://en.wikipedia.org/w/rest.php/v1/search/page");
        url.setQuery(QUrlQuery{{"q", term}, {"limit", "3"}});
        const auto take = [results, seen, finish](const QByteArray &json) {
            for (const QVariant &v : parseWikipedia(json)) {
                const QString u = v.toMap().value("url").toString();
                if (!seen->contains(u)) {
                    seen->insert(u);
                    results->append(v);
                }
            }
            finish();
        };
        if (m_fetch) {
            m_fetch(url, take);
            continue;
        }
        QNetworkRequest request(url);
        // Wikimedia asks automated clients to name themselves.
        request.setHeader(QNetworkRequest::UserAgentHeader, QByteArray("Shelf/" SHELF_VERSION " (reader app)"));
        request.setTransferTimeout(15000);
        QNetworkReply *reply = m_network.get(request);
        connect(reply, &QNetworkReply::finished, this, [reply, take]() {
            reply->deleteLater();
            take(reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray());
        });
    }
}
