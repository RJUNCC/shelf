#pragma once

#include "articlebook.h"

#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>

class Library;
class QWebEnginePage;
class QWebEngineProfile;

// "Save a web article": loads a page in a hidden browser (so pages that
// build themselves with JavaScript work too), pulls the article out with
// Mozilla's Readability (as Firefox's Reader View does), downloads its
// pictures, and saves it as an EPUB in <data>/articles that starts with an
// APA citation, then adds it to the library (and to "Further reading").
// Nothing is kept of the visit: the browser has no cookies or history.
class ArticleSaver : public QObject {
    Q_OBJECT
    // "", "loading", "extracting", "pictures", "saving", "done", "failed".
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // The book saved (or found already saved) last.
    Q_PROPERTY(QString lastBookId READ lastBookId NOTIFY changed)
    Q_PROPERTY(QString lastTitle READ lastTitle NOTIFY changed)
    // True when the link had been saved before, so nothing new was made.
    Q_PROPERTY(bool existing READ existing NOTIFY changed)

public:
    static constexpr int maxPictures = 40;
    static constexpr qint64 maxPictureBytes = 8 * 1024 * 1024;

    explicit ArticleSaver(Library *library, const QString &directory = {}, QObject *parent = nullptr);
    ~ArticleSaver() override;

    QString state() const { return m_state; }
    QString error() const { return m_error; }
    QString lastBookId() const { return m_lastBookId; }
    QString lastTitle() const { return m_lastTitle; }
    bool existing() const { return m_existing; }

    // `collection` is where the book goes too ("" for none).
    Q_INVOKABLE void save(const QString &url, const QString &collection);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reset();
    // The clipboard's text when it is a web link, for the dialog.
    Q_INVOKABLE QString clipboardLink() const;
    // The APA reference of a saved article in the library, or "".
    Q_INVOKABLE QString citation(const QString &bookId) const;
    // Whether text is a web link Shelf could save.
    static bool isWebLink(const QString &text);
    Q_INVOKABLE bool isLink(const QString &text) const { return isWebLink(text); }

signals:
    void changed();
    void saved(const QString &bookId, const QString &title);

private:
    void setState(const QString &state, const QString &error = {});
    void fail(const QString &error);
    void extract();
    void received(const QString &json);
    void fetchPictures();
    void finish();
    void cleanUp();
    QString indexFile() const;

    Library *m_library;
    QString m_directory;
    QNetworkAccessManager m_network;
    QWebEngineProfile *m_profile = nullptr;
    QPointer<QWebEnginePage> m_page;
    QTimer m_timeout;
    QString m_state, m_error, m_lastBookId, m_lastTitle, m_collection, m_url;
    bool m_existing = false;
    int m_generation = 0;
    Article m_article;
    QList<QUrl> m_pictureUrls;
    int m_pending = 0;
};
