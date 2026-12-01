#pragma once

#include <QImage>
#include <QString>

// What the library shows for a book before it is opened.
struct BookMeta {
    QString format;  // "epub" or "pdf"; empty when the file is neither
    QString title;   // empty when the book does not name itself
    QString author;
    // For articles saved from the web (dc:source, dc:publisher, dc:date).
    QString source;
    QString publisher;
    QString published;
    QImage cover;    // null when the book has no usable cover
    QString error;   // why the file could not be read, for the window
};

namespace BookMetaReader {

// The format from the file's contents, not its name, so a mislabelled file
// still opens in the right reader.
QString detectFormat(const QString &path);

BookMeta read(const QString &path);
BookMeta readEpub(const QString &path);
BookMeta readPdf(const QString &path);

// A few hundred characters about what a book is, for sorting it: an EPUB's
// description and subjects, or a PDF's subject and keywords and the start
// of its text. Empty when there is nothing to go by. Safe off the main
// thread.
QString about(const QString &path, int chars = 400);

} // namespace BookMetaReader
