#pragma once

#include "slides.h"

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QRectF>
#include <QString>
#include <atomic>
#include <functional>

// Text for slides that are only pictures (photographed or scanned pages),
// read with tesseract, word by word with where each word is, so the slides
// can be searched, explained, matched to a study plan, and selected.
namespace SlideOcr {

struct Word {
    QString text;
    QRectF box;     // PDF points
    int line = 0;   // lines numbered through the page, in reading order
};

// tesseract's TSV (word rows, level 5) → words, boxes divided by `scale`
// (pixels per point), in reading order.
QList<Word> parseTsv(const QByteArray &tsv, double scale);

// A slide from its words: the title is the first line printed noticeably
// larger than the rest (else the first line), the rest are paragraphs.
Slides::Slide toSlide(const QList<Word> &words);

// [[text, x, y, w, h, line], …] and back.
QJsonArray toJson(const QList<Word> &words);
QList<Word> fromJson(const QJsonArray &array);

// tesseract, or empty when it isn't installed.
QString findTesseract();

// Reads these pages (indexes) of a PDF; blocking, for a worker thread.
// `progress(done, total)` after each page.
QHash<int, QList<Word>> read(const QString &pdf, const QList<int> &pages, const QString &tesseract,
                             const std::atomic_bool &cancel, const std::function<void(int, int)> &progress = {});

} // namespace SlideOcr
