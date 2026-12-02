#include "slideocr.h"

#include <QDir>
#include <QImage>
#include <QPainter>
#include <QPdfDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QFile>
#include <algorithm>
#include <cmath>

namespace SlideOcr {

QList<Word> parseTsv(const QByteArray &tsv, double scale) {
    QList<Word> words;
    QHash<QString, int> lineNumbers;   // "block.par.line" → line in reading order
    const QList<QByteArray> rows = tsv.split('\n');
    for (int i = 1; i < rows.size(); ++i) {   // the first row names the columns
        const QList<QByteArray> c = rows[i].split('\t');
        if (c.size() < 12 || c[0].trimmed() != "5")
            continue;
        const QString text = QString::fromUtf8(c[11]).trimmed();
        if (text.isEmpty() || c[10].toDouble() < 0)
            continue;
        const QString key = QString::fromLatin1(c[2] + "." + c[3] + "." + c[4]);
        if (!lineNumbers.contains(key))
            lineNumbers.insert(key, int(lineNumbers.size()));
        const double s = scale > 0 ? scale : 1;
        words.append(Word{text, QRectF(c[6].toDouble() / s, c[7].toDouble() / s, c[8].toDouble() / s, c[9].toDouble() / s),
                          lineNumbers.value(key)});
    }
    return words;
}

Slides::Slide toSlide(const QList<Word> &words) {
    Slides::Slide slide;
    // Lines, with their height.
    struct Line { QString text; double height = 0; };
    QList<Line> lines;
    int current = -1;
    for (const Word &w : words) {
        if (w.line != current) {
            lines.append(Line{});
            current = w.line;
        }
        Line &l = lines.last();
        l.text += (l.text.isEmpty() ? QString() : QStringLiteral(" ")) + w.text;
        l.height = std::max(l.height, w.box.height());
    }
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const Line &l) { return l.text.simplified().size() < 2; }),
                lines.end());
    if (lines.isEmpty())
        return slide;
    QList<double> heights;
    for (const Line &l : std::as_const(lines))
        heights << l.height;
    std::sort(heights.begin(), heights.end());
    const double median = heights[heights.size() / 2];
    int title = 0;
    for (int i = 0; i < std::min<qsizetype>(lines.size(), 6); ++i)
        if (lines[i].height >= median * 1.3 && lines[i].text.size() <= 120) {
            title = i;
            break;
        }
    slide.title = lines[title].text.simplified();
    // Lines run together into paragraphs until one ends a sentence.
    QString paragraph;
    for (int i = 0; i < lines.size(); ++i) {
        if (i == title)
            continue;
        paragraph += (paragraph.isEmpty() ? QString() : QStringLiteral(" ")) + lines[i].text.simplified();
        if (paragraph.endsWith('.') || paragraph.endsWith(':') || paragraph.endsWith('?') || i + 1 == lines.size()) {
            slide.paragraphs.append(Slides::Paragraph{paragraph, 0});
            paragraph.clear();
        }
    }
    if (!paragraph.isEmpty())
        slide.paragraphs.append(Slides::Paragraph{paragraph, 0});
    return slide;
}

QJsonArray toJson(const QList<Word> &words) {
    QJsonArray out;
    const auto r = [](double v) { return std::round(v * 10) / 10; };
    for (const Word &w : words)
        out.append(QJsonArray{w.text, r(w.box.x()), r(w.box.y()), r(w.box.width()), r(w.box.height()), w.line});
    return out;
}

QList<Word> fromJson(const QJsonArray &array) {
    QList<Word> words;
    for (const QJsonValue &v : array) {
        const QJsonArray a = v.toArray();
        if (a.size() >= 6)
            words.append(Word{a[0].toString(), QRectF(a[1].toDouble(), a[2].toDouble(), a[3].toDouble(), a[4].toDouble()),
                              a[5].toInt()});
    }
    return words;
}

QString findTesseract() {
    QString path = QStandardPaths::findExecutable("tesseract");
    if (path.isEmpty())
        path = QStandardPaths::findExecutable("tesseract", {QStringLiteral("C:/Program Files/Tesseract-OCR"),
                                                            QStringLiteral("C:/Program Files (x86)/Tesseract-OCR")});
    return path;
}

QHash<int, QList<Word>> read(const QString &pdf, const QList<int> &pages, const QString &tesseract,
                             const std::atomic_bool &cancel, const std::function<void(int, int)> &progress) {
    QHash<int, QList<Word>> out;
    QPdfDocument doc;
    QTemporaryDir scratch;
    if (tesseract.isEmpty() || !scratch.isValid() || doc.load(pdf) != QPdfDocument::Error::None)
        return out;
    const double scale = 200.0 / 72.0;   // 200 dpi reads small print well
    int done = 0;
    for (int page : pages) {
        if (cancel)
            break;
        if (page < 0 || page >= doc.pageCount())
            continue;
        const QSizeF points = doc.pagePointSize(page);
        const QImage rendered = doc.render(page, (points * scale).toSize());
        QImage image(rendered.size(), QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.drawImage(0, 0, rendered);
        painter.end();
        const QString png = scratch.filePath(QStringLiteral("page%1.png").arg(page));
        if (!image.save(png))
            continue;
        QProcess process;
        process.start(tesseract, {png, "-", "--psm", "3", "tsv"});
        if (process.waitForFinished(120000) && process.exitCode() == 0)
            out.insert(page, parseTsv(process.readAllStandardOutput(), scale));
        QFile::remove(png);
        if (progress)
            progress(++done, int(pages.size()));
    }
    return out;
}

} // namespace SlideOcr
