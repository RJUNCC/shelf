#include "articlebook.h"

#include "zipwriter.h"

#include <QBuffer>
#include <QFont>
#include <QLocale>
#include <QPainter>
#include <QRegularExpression>
#include <QTextOption>
#include <QUuid>

namespace {

QString esc(const QString &text) { return text.toHtmlEscaped(); }

// Words that mark a byline as a group rather than people.
bool looksLikeOrganisation(const QString &name) {
    static const QRegularExpression words(
        R"(\b(staff|team|editors?|editorial|news|desk|press|agency|reuters|associated|wire|contributors?|board|inc|ltd|llc|university|institute|foundation|wikipedia)\b)",
        QRegularExpression::CaseInsensitiveOption);
    return words.match(name).hasMatch() || !name.contains(' ');
}

// "Jane A. Smith" → "Smith, J. A."
QString apaPerson(QString name) {
    name = name.simplified();
    if (name.contains(','))   // already "Smith, Jane"
        name = name.section(',', 1).trimmed() + ' ' + name.section(',', 0, 0).trimmed();
    QStringList parts = name.split(' ', Qt::SkipEmptyParts);
    // Suffixes stay after the initials: "King, M. L., Jr."
    QString suffix;
    static const QRegularExpression suffixes(R"(^(jr|sr|ii|iii|iv)\.?$)", QRegularExpression::CaseInsensitiveOption);
    if (parts.size() > 2 && suffixes.match(parts.last()).hasMatch())
        suffix = parts.takeLast();
    if (parts.size() < 2)
        return name;
    QString surname = parts.takeLast();
    // "Simone de Beauvoir" → "de Beauvoir, S.": particles go with the surname.
    static const QStringList particles{"de", "da", "di", "du", "del", "della", "der", "van", "von", "la", "le", "dos", "das", "bin", "al"};
    while (parts.size() > 1 && particles.contains(parts.last()))
        surname = parts.takeLast() + ' ' + surname;
    QStringList initials;
    for (const QString &p : std::as_const(parts)) {
        // "Jean-Paul" → "J.-P."
        QStringList pieces;
        for (const QString &piece : p.split('-', Qt::SkipEmptyParts))
            pieces << QString(piece.at(0).toUpper()) + '.';
        initials << pieces.join('-');
    }
    return surname + ", " + initials.join(' ') + (suffix.isEmpty() ? QString() : ", " + suffix);
}

const QStringList kColors{"#3b4a6b", "#5b3b6b", "#6b3b4a", "#3b6b5b", "#6b5b3b", "#3b5b6b", "#4a6b3b", "#6b4a3b"};

int hashOf(const QString &text) {
    int h = 0;
    for (const QChar c : text)
        h = h * 31 + c.unicode();
    return h < 0 ? -h : h;
}

} // namespace

namespace ArticleBook {

QString apaDate(const QString &published) {
    const QString text = published.trimmed();
    if (text.isEmpty())
        return {};
    QDate date = QDateTime::fromString(text, Qt::ISODate).date();
    if (!date.isValid())
        date = QDate::fromString(text.left(10), Qt::ISODate);
    if (!date.isValid())
        date = QDateTime::fromString(text, Qt::RFC2822Date).date();
    if (!date.isValid()) {
        // A year alone still counts.
        static const QRegularExpression year(R"(\b(19|20)\d\d\b)");
        const auto m = year.match(text);
        return m.hasMatch() ? m.captured(0) : QString();
    }
    return QLocale::c().toString(date, "yyyy, MMMM d");
}

QString apaAuthors(const QString &byline) {
    QString text = byline.simplified();
    static const QRegularExpression by(R"(^(by|written by|words by)\s+)", QRegularExpression::CaseInsensitiveOption);
    text.remove(by);
    if (text.isEmpty())
        return {};
    if (looksLikeOrganisation(text) && !text.contains(QRegularExpression(R"(,| and |&)")))
        return text;
    QStringList names = text.split(QRegularExpression(R"(\s*(?:,|;|\band\b|&)\s*)"), Qt::SkipEmptyParts);
    // "Smith, Jane" was one name, not two.
    if (names.size() == 2 && !names[0].contains(' ') && !names[1].contains(' ') && text.contains(','))
        names = {names[1] + ' ' + names[0]};
    QStringList out;
    for (const QString &n : std::as_const(names))
        out << (looksLikeOrganisation(n) ? n.simplified() : apaPerson(n));
    if (out.size() == 1)
        return out[0];
    if (out.size() > 20)   // APA: the first 19, an ellipsis, the last
        out = out.mid(0, 19) + QStringList{QStringLiteral("…"), out.last()};
    const QString last = out.takeLast();
    return out.join(", ") + ", & " + last;
}

QString apaCitation(const QString &byline, const QString &published, const QString &title,
                    const QString &siteName, const QString &url, bool html) {
    const QString date = apaDate(published);
    const QString when = "(" + (date.isEmpty() ? QStringLiteral("n.d.") : date) + ").";
    QString authors = apaAuthors(byline);
    QString name = title.trimmed();
    if (!name.isEmpty() && !QString(".?!").contains(name.back()))
        name += '.';
    const QString shownTitle = html ? "<i>" + esc(name) + "</i>" : name;
    const auto e = [html](const QString &s) { return html ? esc(s) : s; };
    QStringList parts;
    if (!authors.isEmpty()) {
        if (!authors.endsWith('.'))
            authors += '.';
        parts << e(authors) << when << shownTitle;
    } else {
        parts << shownTitle << when;
    }
    // The site, unless it is the author.
    if (!siteName.trimmed().isEmpty() && siteName.trimmed().compare(apaAuthors(byline), Qt::CaseInsensitive) != 0)
        parts << e(siteName.trimmed().endsWith('.') ? siteName.trimmed() : siteName.trimmed() + ".");
    if (!url.isEmpty())
        parts << (html ? "<a href=\"" + esc(url) + "\">" + esc(url) + "</a>" : url);
    return parts.join(' ');
}

QImage cover(const Article &article) {
    QImage image(600, 900, QImage::Format_RGB32);
    image.fill(QColor(kColors[hashOf(article.title) % kColors.size()]));
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    const QRect area(56, 70, 488, 760);
    QFont small("Sans");
    small.setPixelSize(26);
    small.setBold(true);
    p.setFont(small);
    p.setPen(QColor(255, 255, 255, 190));
    p.drawText(QRect(area.left(), area.top(), area.width(), 40), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(small).elidedText(article.siteName.toUpper(), Qt::ElideRight, area.width()));
    p.fillRect(QRect(area.left(), area.top() + 54, 72, 5), QColor("#FFD60A"));
    QFont big("Serif");
    big.setPixelSize(article.title.size() > 90 ? 40 : article.title.size() > 50 ? 48 : 56);
    big.setBold(true);
    p.setFont(big);
    p.setPen(Qt::white);
    QTextOption wrap(Qt::AlignLeft | Qt::AlignTop);
    wrap.setWrapMode(QTextOption::WordWrap);
    p.drawText(QRectF(area.left(), area.top() + 90, area.width(), 520), article.title, wrap);
    QFont foot("Sans");
    foot.setPixelSize(26);
    p.setFont(foot);
    p.setPen(QColor(255, 255, 255, 200));
    const QString date = apaDate(article.published);
    const QString line = article.byline.isEmpty() ? date : date.isEmpty() ? article.byline : article.byline + " · " + date;
    // Above the bottom corner, where the library puts its format badge.
    p.drawText(QRect(area.left(), area.bottom() - 130, area.width(), 60), Qt::AlignLeft | Qt::AlignBottom,
               QFontMetrics(foot).elidedText(line, Qt::ElideRight, area.width()));
    p.end();
    return image;
}

QString extensionFor(const QString &mediaType) {
    static const QHash<QString, QString> known{{"image/jpeg", "jpg"}, {"image/png", "png"}, {"image/gif", "gif"},
                                               {"image/webp", "webp"}, {"image/svg+xml", "svg"}};
    return known.value(mediaType.section(';', 0, 0).trimmed().toLower());
}

QString fileName(const Article &article) {
    QString name = (article.siteName.isEmpty() ? QString() : article.siteName + " - ") + article.title;
    name.replace(QRegularExpression(R"re([/\\:*?"<>|\x00-\x1f])re"), " ");
    name = name.simplified().left(140).trimmed();
    return name.isEmpty() ? QStringLiteral("Article") : name;
}

QByteArray buildEpub(const Article &a) {
    const QString lang = a.lang.isEmpty() ? QStringLiteral("en") : a.lang.section('-', 0, 0).left(8);
    const QString title = a.title.isEmpty() ? a.url : a.title;
    const QString creator = a.byline.isEmpty() ? a.siteName : a.byline;
    const QString date = apaDate(a.published);
    const QDateTime saved = a.saved.isValid() ? a.saved : QDateTime::currentDateTime();
    const auto page = [&](const QString &pageTitle, const QString &body) {
        return QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
                              "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" "
                              "xml:lang=\"%1\" lang=\"%1\">\n<head><meta charset=\"utf-8\"/><title>%2</title>"
                              "<link rel=\"stylesheet\" href=\"style.css\"/></head>\n<body>\n%3\n</body></html>\n")
            .arg(esc(lang), esc(pageTitle), body)
            .toUtf8();
    };

    // Pictures: the ones that came get their file name; the others leave
    // their alt text behind.
    QString html = a.html;
    QStringList manifest;
    QList<QPair<QString, QByteArray>> files;
    for (const Article::Picture &pic : a.pictures) {
        const QString ext = extensionFor(pic.mediaType);
        const QRegularExpression img(QStringLiteral(R"re(<img\b[^>]*?src="images/%1"[^>]*?/?>(?:</img>)?)re")
                                         .arg(QRegularExpression::escape(pic.name)));
        if (pic.data.isEmpty() || ext.isEmpty()) {
            for (auto m = img.match(html); m.hasMatch(); m = img.match(html)) {
                static const QRegularExpression alt(R"re(alt="([^"]*)")re");
                const QString text = alt.match(m.captured(0)).captured(1);
                html.replace(m.capturedStart(), m.capturedLength(),
                             text.isEmpty() ? QString() : "<span class=\"missing\">[" + text + "]</span>");
            }
            continue;
        }
        const QString file = "images/" + pic.name + "." + ext;
        html.replace("src=\"images/" + pic.name + "\"", "src=\"" + file + "\"");
        manifest << QStringLiteral("<item id=\"%1\" href=\"%2\" media-type=\"%3\"/>")
                        .arg(pic.name, file, esc(pic.mediaType.section(';', 0, 0).trimmed().toLower()));
        files.append(qMakePair(file, pic.data));
    }

    const QString citation = apaCitation(a, true);
    QString about = "<section epub:type=\"frontmatter\" class=\"about\">\n<p class=\"site\">" + esc(a.siteName) + "</p>\n<h1>"
                    + esc(title) + "</h1>\n";
    if (!a.byline.isEmpty())
        about += "<p class=\"byline\">" + esc(a.byline) + "</p>\n";
    about += "<dl>\n";
    if (!date.isEmpty())
        about += "<dt>Published</dt><dd>" + esc(QDate::fromString(a.published.left(10), Qt::ISODate).isValid()
                                                    ? QLocale::c().toString(QDate::fromString(a.published.left(10), Qt::ISODate), "MMMM d, yyyy")
                                                    : date) + "</dd>\n";
    about += "<dt>Saved</dt><dd>" + esc(QLocale::c().toString(saved.date(), "MMMM d, yyyy")) + "</dd>\n";
    about += "<dt>From</dt><dd><a href=\"" + esc(a.url) + "\">" + esc(a.url) + "</a></dd>\n</dl>\n";
    about += "<h2>Cite it (APA)</h2>\n<p class=\"citation\">" + citation + "</p>\n";
    if (!a.excerpt.isEmpty())
        about += "<p class=\"excerpt\">" + esc(a.excerpt) + "</p>\n";
    about += "<p class=\"note\">Saved with Shelf for your own reading. The article belongs to its authors and "
             + esc(a.siteName.isEmpty() ? QStringLiteral("its site") : a.siteName) + ".</p>\n</section>";

    const QString article = "<article>\n<h1>" + esc(title) + "</h1>\n" + html
                            + "\n<p class=\"source\">From <a href=\"" + esc(a.url) + "\">" + esc(a.siteName.isEmpty() ? a.url : a.siteName)
                            + "</a>" + (date.isEmpty() ? QString() : ", " + esc(date)) + ".</p>\n</article>";

    QByteArray coverJpg;
    {
        QBuffer buffer(&coverJpg);
        buffer.open(QIODevice::WriteOnly);
        cover(a).save(&buffer, "JPG", 88);
    }

    const QString id = "urn:uuid:" + QUuid::createUuidV5(QUuid(), a.url).toString(QUuid::WithoutBraces);
    QString opf = QStringLiteral(
                      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                      "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\" xml:lang=\"%1\">\n"
                      "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
                      "<dc:identifier id=\"id\">%2</dc:identifier>\n<dc:title>%3</dc:title>\n<dc:language>%1</dc:language>\n")
                      .arg(esc(lang), esc(id), esc(title));
    if (!creator.isEmpty())
        opf += "<dc:creator>" + esc(creator) + "</dc:creator>\n";
    if (!a.siteName.isEmpty())
        opf += "<dc:publisher>" + esc(a.siteName) + "</dc:publisher>\n";
    if (!a.published.isEmpty())
        opf += "<dc:date>" + esc(a.published) + "</dc:date>\n";
    opf += "<dc:source>" + esc(a.url) + "</dc:source>\n";
    if (!a.excerpt.isEmpty())
        opf += "<dc:description>" + esc(a.excerpt) + "</dc:description>\n";
    opf += "<meta property=\"dcterms:modified\">" + saved.toUTC().toString("yyyy-MM-ddThh:mm:ssZ") + "</meta>\n"
           "<meta name=\"cover\" content=\"cover\"/>\n</metadata>\n<manifest>\n"
           "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
           "<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>\n"
           "<item id=\"cover\" href=\"cover.jpg\" media-type=\"image/jpeg\" properties=\"cover-image\"/>\n"
           "<item id=\"about\" href=\"about.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
           "<item id=\"article\" href=\"article.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
           + manifest.join('\n') + "\n</manifest>\n<spine>\n<itemref idref=\"about\"/>\n<itemref idref=\"article\"/>\n</spine>\n</package>\n";

    const QString nav = "<nav epub:type=\"toc\"><h1>Contents</h1><ol>\n<li><a href=\"about.xhtml\">About this article</a></li>\n"
                        "<li><a href=\"article.xhtml\">" + esc(title) + "</a></li>\n</ol></nav>";

    ZipWriter zip;
    zip.add("mimetype", "application/epub+zip", false);
    zip.add("META-INF/container.xml", "<?xml version=\"1.0\"?>\n<container version=\"1.0\" "
                                      "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
                                      "<rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
                                      "</rootfiles></container>");
    zip.add("OEBPS/content.opf", opf.toUtf8());
    zip.add("OEBPS/nav.xhtml", page(title, nav));
    zip.add("OEBPS/style.css", R"(body { margin: 0 4%; line-height: 1.55; }
h1 { font-size: 1.6em; line-height: 1.25; margin: 0.6em 0 0.5em; }
h2 { font-size: 1.25em; margin: 1.4em 0 0.5em; }
p { margin: 0 0 0.85em; }
img { max-width: 100%; height: auto; }
figure { margin: 1.2em 0; text-align: center; }
figcaption { font-size: 0.85em; opacity: 0.75; margin-top: 0.4em; }
blockquote { margin: 1em 0; padding-left: 1em; border-left: 3px solid rgba(128,128,128,0.5); }
pre, code { white-space: pre-wrap; font-size: 0.9em; }
table { border-collapse: collapse; } td, th { border: 1px solid rgba(128,128,128,0.4); padding: 0.2em 0.5em; }
.about .site { text-transform: uppercase; letter-spacing: 0.06em; font-size: 0.8em; opacity: 0.7; margin-top: 2em; }
.about .byline { font-style: italic; }
.about dl { margin: 1.5em 0; } .about dt { font-weight: bold; font-size: 0.85em; opacity: 0.7; margin-top: 0.6em; }
.about dd { margin: 0; word-break: break-all; }
.citation { padding-left: 2em; text-indent: -2em; }
.excerpt { margin-top: 1.5em; opacity: 0.85; }
.note { font-size: 0.8em; opacity: 0.6; margin-top: 2em; }
.source { font-size: 0.85em; opacity: 0.7; margin-top: 2em; }
.missing { opacity: 0.6; font-style: italic; })");
    zip.add("OEBPS/cover.jpg", coverJpg, false);
    zip.add("OEBPS/about.xhtml", page(QStringLiteral("About this article"), about));
    zip.add("OEBPS/article.xhtml", page(title, article));
    for (const auto &f : std::as_const(files))
        zip.add("OEBPS/" + f.first, f.second, false);
    return zip.finish();
}

} // namespace ArticleBook
