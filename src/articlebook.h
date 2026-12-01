#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QString>

// A web article, as Shelf keeps it: pulled out of its page (src/article.h),
// then written as an EPUB whose first page cites it in APA style.
struct Article {
    struct Picture {
        QString name;        // "pic-3": what the article's <img src="images/pic-3"> points at
        QByteArray data;     // empty when it couldn't be downloaded
        QString mediaType;   // "image/png", …
    };
    QString url;
    QString title;
    QString byline;          // "Jane Smith", "Jane Smith and Ali Khan", or empty
    QString siteName;
    QString published;       // as the page gave it (ISO, mostly), or empty
    QString lang;
    QString excerpt;
    QString html;            // XHTML body content, pictures as images/pic-N
    QList<Picture> pictures;
    QDateTime saved;
};

namespace ArticleBook {

// The date as APA writes it: "2024, May 3", or empty when there's none.
QString apaDate(const QString &published);
// "Smith, J. A., & Khan, A." from a byline; organisations stay as they are.
QString apaAuthors(const QString &byline);
// The reference: Author. (Date). Title. Site. URL — the title in italics
// when `html` (else plain, for pasting).
QString apaCitation(const QString &byline, const QString &published, const QString &title,
                    const QString &siteName, const QString &url, bool html = false);
inline QString apaCitation(const Article &a, bool html = false) {
    return apaCitation(a.byline, a.published, a.title, a.siteName, a.url, html);
}

QImage cover(const Article &article);
QByteArray buildEpub(const Article &article);
// "Site - Title", safe as a file name.
QString fileName(const Article &article);
// The extension for a picture's media type, or empty when EPUB readers
// can't be expected to show it.
QString extensionFor(const QString &mediaType);

} // namespace ArticleBook
