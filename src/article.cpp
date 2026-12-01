#include "article.h"

#include "bookmeta.h"
#include "library.h"

#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSaveFile>
#include <QStandardPaths>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>

namespace {

QString readResource(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// What a picture is, from its header or else its bytes.
QString mediaTypeOf(const QByteArray &data, const QString &header) {
    const QString type = header.section(';', 0, 0).trimmed().toLower();
    if (!ArticleBook::extensionFor(type).isEmpty())
        return type;
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    const QByteArray format = QImageReader::imageFormat(&buffer);
    static const QHash<QByteArray, QString> known{{"jpeg", "image/jpeg"}, {"jpg", "image/jpeg"}, {"png", "image/png"},
                                                  {"gif", "image/gif"}, {"webp", "image/webp"}, {"svg", "image/svg+xml"}};
    if (known.contains(format))
        return known.value(format);
    if (data.left(512).contains("<svg"))
        return QStringLiteral("image/svg+xml");
    return {};
}

} // namespace

ArticleSaver::ArticleSaver(Library *library, const QString &directory, QObject *parent)
    : QObject(parent),
      m_library(library),
      m_directory(directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/shelf/articles"
                                      : directory) {
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(45000);
    // Pages full of ads may never finish loading; what's there by then is
    // usually the article.
    connect(&m_timeout, &QTimer::timeout, this, [this]() {
        if (m_state == "loading")
            extract();
    });
}

ArticleSaver::~ArticleSaver() { cleanUp(); }

bool ArticleSaver::isWebLink(const QString &text) {
    const QUrl url(text.trimmed(), QUrl::StrictMode);
    return url.isValid() && (url.scheme() == "http" || url.scheme() == "https") && !url.host().isEmpty();
}

QString ArticleSaver::clipboardLink() const {
    const QString text = QGuiApplication::clipboard() ? QGuiApplication::clipboard()->text().trimmed() : QString();
    return isWebLink(text) ? text : QString();
}

QString ArticleSaver::indexFile() const { return m_directory + "/index.json"; }

void ArticleSaver::setState(const QString &state, const QString &error) {
    m_state = state;
    m_error = error;
    emit changed();
}

void ArticleSaver::fail(const QString &error) {
    cleanUp();
    setState("failed", error);
}

void ArticleSaver::reset() {
    if (m_state != "done" && m_state != "failed")
        return;
    setState("");
}

void ArticleSaver::cancel() {
    ++m_generation;
    cleanUp();
    setState("");
}

void ArticleSaver::cleanUp() {
    m_timeout.stop();
    if (m_page) {
        m_page->triggerAction(QWebEnginePage::Stop);
        m_page->deleteLater();
    }
    m_page = nullptr;
}

void ArticleSaver::save(const QString &link, const QString &collection) {
    if (m_state == "loading" || m_state == "extracting" || m_state == "pictures" || m_state == "saving")
        return;
    const QUrl url = QUrl::fromUserInput(link.trimmed());
    if (!isWebLink(url.toString())) {
        setState("failed", tr("That doesn't look like a web link."));
        return;
    }
    m_url = url.toString();
    m_collection = collection.trimmed();
    m_existing = false;

    // Saved before: open that one.
    QFile index(indexFile());
    if (index.open(QIODevice::ReadOnly)) {
        const QString file = QJsonDocument::fromJson(index.readAll()).object().value(m_url).toString();
        const QString path = m_directory + "/" + file;
        if (!file.isEmpty() && QFileInfo::exists(path)) {
            const QString id = m_library->addFile(path);
            if (!id.isEmpty()) {
                m_lastBookId = id;
                m_lastTitle = m_library->record(id).value("title").toString();
                m_existing = true;
                setState("done");
                emit saved(id, m_lastTitle);
                return;
            }
        }
    }

    m_article = Article();
    m_article.url = m_url;
    m_article.saved = QDateTime::currentDateTime();
    if (!m_profile) {
        m_profile = new QWebEngineProfile(this);   // off the record: nothing kept
        m_profile->setHttpCacheType(QWebEngineProfile::MemoryHttpCache);
    }
    cleanUp();
    m_page = new QWebEnginePage(m_profile, this);
    m_page->setAudioMuted(true);
    const int generation = ++m_generation;
    connect(m_page, &QWebEnginePage::loadFinished, this, [this, generation](bool ok) {
        if (generation != m_generation || m_state != "loading")
            return;
        if (!ok && m_page && m_page->title().isEmpty()) {
            fail(tr("The page didn't load. Check the link and your connection."));
            return;
        }
        // A moment for pages that fill themselves in with JavaScript.
        QTimer::singleShot(1500, this, [this, generation]() {
            if (generation == m_generation && m_state == "loading")
                extract();
        });
    });
    setState("loading");
    m_timeout.start();
    m_page->load(url);
}

void ArticleSaver::extract() {
    if (!m_page)
        return;
    m_timeout.stop();
    setState("extracting");
    static const QString script = readResource(":/web/vendor/readability/Readability.js") + "\n;\n"
                                  + readResource(":/web/extract.js");
    const int generation = m_generation;
    // An isolated world: the page's own scripts can't see or change ours.
    m_page->runJavaScript(script, QWebEngineScript::ApplicationWorld, [this, generation](const QVariant &result) {
        if (generation == m_generation)
            received(result.toString());
    });
}

void ArticleSaver::received(const QString &json) {
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    if (o.isEmpty() || o.value("error").toString() == "noarticle") {
        fail(tr("Couldn't find an article on that page. It may need you to sign in, or not be an article."));
        return;
    }
    m_article.url = o.value("url").toString(m_url);
    m_article.title = o.value("title").toString();
    m_article.byline = o.value("byline").toString();
    m_article.siteName = o.value("siteName").toString();
    m_article.published = o.value("published").toString();
    m_article.lang = o.value("lang").toString();
    m_article.excerpt = o.value("excerpt").toString();
    m_article.html = o.value("html").toString();
    m_article.pictures.clear();
    m_pictureUrls.clear();
    for (const QJsonValue &v : o.value("pictures").toArray()) {
        if (m_article.pictures.size() >= maxPictures)
            break;
        m_article.pictures.append(Article::Picture{v.toObject().value("name").toString(), {}, {}});
        m_pictureUrls << QUrl(v.toObject().value("url").toString());
    }
    // The page has done its part.
    if (m_page)
        m_page->deleteLater();
    m_page = nullptr;
    fetchPictures();
}

void ArticleSaver::fetchPictures() {
    if (m_article.pictures.isEmpty()) {
        finish();
        return;
    }
    setState("pictures");
    m_pending = int(m_article.pictures.size());
    const int generation = m_generation;
    const QByteArray agent = m_profile ? m_profile->httpUserAgent().toUtf8() : QByteArray();
    for (int i = 0; i < m_article.pictures.size(); ++i) {
        QNetworkRequest request(m_pictureUrls[i]);
        request.setRawHeader("Referer", m_article.url.toUtf8());
        if (!agent.isEmpty())
            request.setHeader(QNetworkRequest::UserAgentHeader, agent);
        request.setTransferTimeout(20000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        QNetworkReply *reply = m_network.get(request);
        connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64 total) {
            if (got > maxPictureBytes || total > maxPictureBytes)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, i, generation]() {
            reply->deleteLater();
            if (generation != m_generation)
                return;
            if (reply->error() == QNetworkReply::NoError && i < m_article.pictures.size()) {
                const QByteArray data = reply->readAll();
                const QString type = mediaTypeOf(data, reply->header(QNetworkRequest::ContentTypeHeader).toString());
                if (!type.isEmpty() && data.size() <= maxPictureBytes) {
                    m_article.pictures[i].data = data;
                    m_article.pictures[i].mediaType = type;
                }
            }
            if (--m_pending == 0)
                finish();
        });
    }
}

void ArticleSaver::finish() {
    setState("saving");
    QDir().mkpath(m_directory);
    const QString base = ArticleBook::fileName(m_article);
    QString file = base + ".epub";
    for (int n = 2; QFileInfo::exists(m_directory + "/" + file); ++n)
        file = QStringLiteral("%1 (%2).epub").arg(base).arg(n);
    const QString path = m_directory + "/" + file;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(ArticleBook::buildEpub(m_article)) < 0 || !out.commit()) {
        fail(tr("Couldn't save the article: %1").arg(out.errorString()));
        return;
    }
    const QString id = m_library->addFile(path);
    if (id.isEmpty()) {
        fail(m_library->message());
        return;
    }
    // Into "Further reading" (a book already in a collection isn't sorted
    // again by the AI).
    if (!m_collection.isEmpty())
        m_library->addToCollection({id}, m_collection);

    QJsonObject index;
    {
        QFile f(indexFile());
        if (f.open(QIODevice::ReadOnly))
            index = QJsonDocument::fromJson(f.readAll()).object();
    }
    index.insert(m_url, file);
    if (m_article.url != m_url)
        index.insert(m_article.url, file);
    QSaveFile f(indexFile());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(index).toJson());
        f.commit();
    }

    m_lastBookId = id;
    m_lastTitle = m_library->record(id).value("title").toString();
    setState("done");
    emit saved(id, m_lastTitle);
}

QString ArticleSaver::citation(const QString &bookId) const {
    const QString path = m_library->record(bookId).value("path").toString();
    const BookMeta meta = BookMetaReader::read(path);
    if (!meta.error.isEmpty() || !meta.source.startsWith("http"))
        return {};
    // The creator is the site when the article named no author.
    const QString byline = meta.author == meta.publisher ? QString() : meta.author;
    return ArticleBook::apaCitation(byline, meta.published, meta.title, meta.publisher, meta.source);
}
