#include "Engine.h"

#include <QCoreApplication>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QRawFont>
#include <QRegularExpression>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QSizeF>

#include <algorithm>
#include <cmath>

namespace ptouch {

const QList<Tape> &tapes()
{
    // widthMm, page width in pt, printable dots at 180 dpi, at 360 dpi
    static const QList<Tape> list = {
        {3.5, 10, 24, 48},
        {6.0, 17, 32, 64},
        {9.0, 26, 52, 106},
        {12.0, 34, 76, 150},
        {18.0, 51, 120, 234},
        {21.0, 60, 124, 248},
        {24.0, 68, 128, 320},
        {36.0, 102, 192, 454},
    };
    return list;
}

const QList<PrinterModel> &printerModels()
{
    static const QList<PrinterModel> list = {
        {QStringLiteral("PT-1230PC"), 128, 180},
        {QStringLiteral("PT-1950"), 112, 180},
        {QStringLiteral("PT-2300"), 112, 180},
        {QStringLiteral("PT-2420PC"), 128, 180},
        {QStringLiteral("PT-2430PC"), 128, 180},
        {QStringLiteral("PT-2450PC"), 128, 180},
        {QStringLiteral("PT-2700"), 128, 180},
        {QStringLiteral("PT-2730"), 128, 180},
        {QStringLiteral("PT-3600"), 384, 360},
        {QStringLiteral("PT-9200DX"), 384, 360},
        {QStringLiteral("PT-D410"), 128, 180},
        {QStringLiteral("PT-D450"), 128, 180},
        {QStringLiteral("PT-D460BT"), 128, 180},
        {QStringLiteral("PT-D600"), 128, 180},
        {QStringLiteral("PT-D610BT"), 128, 180},
        {QStringLiteral("PT-E310BT"), 128, 180},
        {QStringLiteral("PT-E500"), 128, 180},
        {QStringLiteral("PT-E550W"), 128, 180},
        {QStringLiteral("PT-E560BT"), 128, 180},
        {QStringLiteral("PT-H500"), 128, 180},
        {QStringLiteral("PT-P700"), 128, 180},
        {QStringLiteral("PT-P710BT"), 128, 180},
        {QStringLiteral("PT-P750W"), 128, 180},
        {QStringLiteral("PT-P900Wc"), 560, 360},
    };
    return list;
}

const PrinterModel *modelFor(const QString &deviceName)
{
    const QString needle = QString(deviceName).remove(QLatin1Char(' ')).toUpper();
    const PrinterModel *best = nullptr;
    for (const PrinterModel &m : printerModels()) {
        if (needle.startsWith(m.name.toUpper())
            && (!best || m.name.size() > best->name.size()))
            best = &m;
    }
    return best;
}

const Tape *tapeFor(double widthMm)
{
    for (const Tape &t : tapes()) {
        if (qFuzzyCompare(t.widthMm, widthMm))
            return &t;
    }
    return nullptr;
}

int tapeIndex(double widthMm)
{
    const QList<Tape> &list = tapes();
    for (int i = 0; i < list.size(); ++i) {
        if (qFuzzyCompare(list.at(i).widthMm, widthMm))
            return i;
    }
    return -1;
}

QStringList Spec::lines() const
{
    QStringList l = text.split(QLatin1Char('\n'));
    if (l.isEmpty())
        l << QString();
    return l;
}

double Spec::lineScale(int line) const
{
    if (lineScales.isEmpty())
        return 1.0;
    const double v = lineScales.at(std::min<qsizetype>(line, lineScales.size() - 1));
    return std::clamp(v, 0.05, 1.0);
}

double Spec::tapePt() const
{
    const Tape *t = tapeFor(tapeMm);
    return t ? t->pageWidthPt : 34;
}

double Spec::printablePt() const
{
    const Tape *tape = tapeFor(tapeMm);
    if (!tape)
        return 76 / double(DefaultDpi) * 72.0;

    const PrinterModel *printer = modelFor(model);
    const int dpi = printer ? printer->dpi : DefaultDpi;
    const int headDots = printer ? printer->headDots : DefaultHeadDots;

    // Whichever is narrower: what fits on the tape, or what the head can reach.
    const int dots = std::min(dpi >= 360 ? tape->dots360 : tape->dots180, headDots);
    return dots / double(dpi) * 72.0;
}

double Spec::headPt() const
{
    const PrinterModel *printer = modelFor(model);
    const int dots = printer ? printer->headDots : DefaultHeadDots;
    const int dpi = printer ? printer->dpi : DefaultDpi;
    return dots / double(dpi) * 72.0;
}

double Spec::pagePt() const
{
    return std::min(tapePt(), headPt());
}

QList<Artwork> Spec::artworkItems() const
{
    QList<Artwork> items;
    if (!picturePath.isEmpty() || !pictureData.isEmpty()) {
        Artwork a;
        a.picturePath = picturePath;
        a.pictureData = pictureData;
        a.pictureFormat = pictureFormat;
        a.side = pictureSide;
        a.scale = std::clamp(pictureScale, 0.1, 1.0);
        items << a;
    }
    if (codeType != CodeType::None) {
        Artwork a;
        a.codeType = codeType;
        a.codeData = codeData;
        a.side = artworkSide;
        items << a;
    }
    for (const Artwork &a : extraArtwork) {
        if (!a.isEmpty())
            items << a;
    }
    return items;
}

QList<double> parseLineScales(const QString &text)
{
    QList<double> scales;
    static const QRegularExpression separators(QStringLiteral("[,;\\s%]+"));
    for (const QString &part : text.split(separators, Qt::SkipEmptyParts)) {
        bool ok = false;
        const double percent = part.toDouble(&ok);
        if (ok && percent > 0)
            scales << std::clamp(percent / 100.0, 0.05, 1.0);
    }
    return scales;
}

QString formatLineScales(const QList<double> &scales)
{
    QStringList parts;
    for (double s : scales)
        parts << QString::number(qRound(s * 100));
    return parts.join(QStringLiteral(", "));
}

QFont buildFont(const Spec &spec, double sizePt)
{
    QFont f;
    // Fall back to symbol and emoji families for anything the chosen font lacks.
    // Outline fonts come first: their glyphs survive the trip through the PDF.
    f.setFamilies({spec.family,
                   QStringLiteral("Noto Sans Symbols2"),
                   QStringLiteral("Symbola"),
                   QStringLiteral("Noto Emoji"),
                   QStringLiteral("Noto Color Emoji")});
    f.setPixelSize(std::max(1, int(qRound(sizePt * UnitsPerPt))));
    f.setBold(spec.bold);
    f.setItalic(spec.italic);
    return f;
}

bool needsRasterGlyphs(const Spec &spec)
{
    // Guessing by code point does not work: ⚡ (U+26A1) sits well below the
    // pictograph blocks yet still comes from the colour font, while ★ (U+2605) is
    // a plain outline. So ask the fonts instead — if no outline family can draw a
    // character, only the colour bitmap font is left and the PDF would lose it.
    static QHash<QString, QRawFont> cache;
    const QStringList families = {spec.family,
                                  QStringLiteral("Noto Sans Symbols2"),
                                  QStringLiteral("Symbola"),
                                  QStringLiteral("Noto Emoji"),
                                  QStringLiteral("DejaVu Sans")};
    const QStringList installed = QFontDatabase::families();

    for (const uint ucs4 : spec.text.toUcs4()) {
        if (ucs4 < 0x80 || QChar::isSpace(ucs4))
            continue;
        bool drawable = false;
        for (const QString &family : families) {
            if (family.isEmpty() || !installed.contains(family))
                continue;
            QRawFont &raw = cache[family];
            if (!raw.isValid())
                raw = QRawFont::fromFont(QFont(family));
            if (raw.isValid() && raw.supportsCharacter(ucs4)) {
                drawable = true;
                break;
            }
        }
        if (!drawable)
            return true;
    }
    return false;
}

namespace {

struct Measurement {
    double lineHeight = 0;
    double inkHeight = 0;
    double inkTop = 0;      // relative to the first baseline
    double textWidth = 0;
    QList<double> widths;
    QList<double> offsets;  // baseline of each line below the first one
};

int dpiOf(const Spec &spec)
{
    const PrinterModel *printer = modelFor(spec.model);
    return printer ? printer->dpi : DefaultDpi;
}

double dotPtOf(const Spec &spec)
{
    return 72.0 / dpiOf(spec);
}

// A QR or Data Matrix code is printed with every module a whole number of printer dots, on
// the head's dot grid and without smoothing. Squeezed to fit, modules come out
// a dot narrower or wider at random and their edges grey, which the monochrome
// head then thresholds one way or the other; both cost more reading distance
// than a slightly smaller, even module does.
//
// The module is the largest whole number of dots that leaves at least
// codeMinQuietModules() of blank above and below the code. That blank is the
// head rows the code does not use plus the blank tape edge the head cannot
// reach (none with a frame, which runs along the printable strip). Along the
// tape the side margin gives the blank; where it is too short the image gets
// white columns. For QR the standard asks for four modules; readers manage with
// less, and on 24 mm tape the fourth would cost a whole dot per module.
//
// `code` is renderCode()'s image: one pixel per module, with its quiet zone.
// The result is one pixel per printer dot, without the quiet zone.
QImage fitCodeToDots(const QImage &code, CodeType type, const Spec &spec, double marginPt,
                     double scale, double *widthPt)
{
    const int quiet = codeQuietModules(type);
    const int minQuiet = codeMinQuietModules(type);
    const int modules = code.height() - 2 * quiet;
    const double dotPt = dotPtOf(spec);
    const int headDots = int(std::lround(spec.printablePt() / dotPt));
    const int budget = std::max(modules, int(std::floor(headDots * scale + 1e-6)));
    const double edgePt = spec.frame ? 0.0 : (spec.tapePt() - spec.printablePt()) / 2;

    int dots = std::max(1, budget / modules);
    for (; dots > 1; --dots) {
        const double blankPt = (headDots - dots * modules) / 2.0 * dotPt + edgePt;
        if (blankPt + 1e-6 >= minQuiet * dots * dotPt)
            break;
    }
    const double needPt = minQuiet * dots * dotPt;
    const int pad = marginPt + 1e-6 >= needPt ? 0 : int(std::ceil((needPt - marginPt) / dotPt - 1e-6));

    const QImage bare = code.copy(quiet, quiet, modules, modules);
    const QImage scaled = bare.scaled(modules * dots, modules * dots, Qt::IgnoreAspectRatio,
                                      Qt::FastTransformation);
    QImage out(scaled.width() + 2 * pad, scaled.height(), QImage::Format_Grayscale8);
    out.fill(0xff);
    for (int y = 0; y < scaled.height(); ++y)
        std::copy_n(scaled.constScanLine(y), scaled.width(), out.scanLine(y) + pad);
    *widthPt = out.width() * dotPt;
    return out;
}

double snapToDots(double pt, double dotPt)
{
    return std::round(pt / dotPt) * dotPt;
}

Measurement measure(const Spec &spec, double sizePt)
{
    const QStringList lines = spec.lines();
    const double u = UnitsPerPt;

    Measurement m;
    // Each line may have its own size. The step from one baseline to the next
    // is the previous line's descent plus this line's ascent, times the line
    // spacing — for equal sizes that is the familiar font height × spacing.
    double offset = 0, prevDescent = 0;
    QList<QFontMetricsF> metrics;
    for (int i = 0; i < lines.size(); ++i) {
        metrics << QFontMetricsF(buildFont(spec, sizePt * spec.lineScale(i)));
        if (i > 0)
            offset += (prevDescent + metrics.last().ascent()) / u * spec.lineSpacing;
        m.offsets << offset;
        prevDescent = metrics.last().descent();
    }
    m.lineHeight = metrics.first().height() / u * spec.lineSpacing;

    // Blank lines carry no ink. A blank line at the start or end (typically a
    // stray trailing newline) must not count towards the ink box, or the visible
    // text is shrunk and pushed off-centre. Blank lines between text still take
    // their place through the line offsets. Only an all-blank text falls back to
    // font metrics.
    bool anyInk = false;
    for (const QString &line : lines)
        anyInk = anyInk || !line.trimmed().isEmpty();

    double top = 0, bottom = 0;
    bool first = true;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        const QFontMetricsF &fm = metrics.at(i);
        const double advance = fm.horizontalAdvance(line) / u;
        m.widths << advance;
        m.textWidth = std::max(m.textWidth, advance);

        if (anyInk && line.trimmed().isEmpty())
            continue;

        double lineTop, lineBottom;
        const QRectF tight = line.trimmed().isEmpty() ? QRectF() : fm.tightBoundingRect(line);
        if (tight.height() <= 0) {           // empty line: fall back to font metrics
            lineTop = -fm.ascent() / u * 0.72;
            lineBottom = 0.0;
        } else {
            lineTop = tight.top() / u;
            lineBottom = tight.bottom() / u;
        }
        lineTop += m.offsets.at(i);
        lineBottom += m.offsets.at(i);

        top = first ? lineTop : std::min(top, lineTop);
        bottom = first ? lineBottom : std::max(bottom, lineBottom);
        first = false;
    }
    m.inkTop = top;
    m.inkHeight = bottom - top;
    return m;
}

} // namespace

Layout computeLayout(const Spec &spec)
{
    const double margin = spec.marginMm * PtPerMm;
    const double safeHeight = spec.printablePt();

    Layout layout;

    // Artwork first: it takes its share of the length, and the text has to make
    // do with the rest.
    QStringList errors;
    for (const Artwork &item : spec.artworkItems()) {
        QString error;
        const QImage image = !item.pictureData.isEmpty()
                                 ? loadPictureData(item.pictureData, item.pictureFormat, &error)
                             : !item.picturePath.isEmpty()
                                 ? loadPicture(item.picturePath, &error)
                                 : renderCode(item.codeType, item.codeData, &error);
        if (!error.isEmpty())
            errors << error;
        if (image.isNull())
            continue;

        PlacedArtwork placed;
        placed.image = image;
        double qrWidth = 0;
        if (isMatrixCode(item.codeType) && image.height() > 2 * codeQuietModules(item.codeType)) {
            placed.image = fitCodeToDots(image, item.codeType, spec, margin,
                                         std::clamp(item.scale, 0.1, 1.0), &qrWidth);
            placed.onDotGrid = true;
        }
        placed.side = item.side;
        const double aspect = double(placed.image.width()) / std::max(1, placed.image.height());

        if (placed.image.height() == 1) {
            // A barcode is one pixel per module. Its width must follow from the
            // module width, not from the space available: squeezed below roughly
            // a quarter millimetre per bar, no scanner reads it. Two printer dots
            // give 0.28 mm at 180 dpi, which is the practical minimum.
            const double dotsPerModule = 2.0;
            placed.width = placed.image.width() * dotsPerModule / HeadDpiDefault * 72.0;
            const double moduleMm = placed.width / placed.image.width() / PtPerMm;
            if (moduleMm < 0.25) {
                layout.warnings << QCoreApplication::translate("Label",
                                    "barcode bars are %1 mm wide — most scanners need 0.25 mm")
                                       .arg(moduleMm, 0, 'f', 2);
            }
        } else {
            const double height = placed.onDotGrid ? placed.image.height() * dotPtOf(spec)
                                                   : safeHeight * std::clamp(item.scale, 0.1, 1.0);
            placed.width = placed.onDotGrid ? qrWidth : height * aspect;
            // Same concern for QR: below about 0.4 mm per module reading gets
            // unreliable, and on narrow tape that happens quickly.
            const double moduleMm = height / placed.image.height() / PtPerMm;
            if (isMatrixCode(item.codeType) && moduleMm < 0.4) {
                layout.warnings << QCoreApplication::translate("Label",
                                    "code modules are %1 mm — use wider tape or less content")
                                       .arg(moduleMm, 0, 'f', 2);
            }
        }
        if (!placed.onDotGrid)
            placed.width = std::max(placed.width, 3.0);
        layout.artworkSpace += placed.width + margin;
        layout.artworks << placed;
    }
    if (!layout.artworks.isEmpty()) {
        layout.artwork = layout.artworks.first().image;
        layout.artworkWidth = layout.artworks.first().width;
    }
    layout.artworkError = errors.join(QStringLiteral("; "));
    if (!layout.artworkError.isEmpty())
        layout.warnings << layout.artworkError;

    const double artworkSpace = layout.artworkSpace;

    double size = spec.sizePt;

    if (spec.autoSize) {
        // Find the largest size whose glyphs still fit the printable tape height …
        double lo = 2.0, hi = 400.0;
        for (int i = 0; i < 40; ++i) {
            const double mid = (lo + hi) / 2;
            const Measurement m = measure(spec, mid);
            bool fits = m.inkHeight <= safeHeight;
            if (fits && !spec.autoLength) {
                const double usable = std::max(1.0, spec.lengthMm * PtPerMm
                                                        - 2 * margin - artworkSpace);
                fits = m.textWidth <= usable;   // … and the width too, at a fixed length
            }
            if (fits)
                lo = mid;
            else
                hi = mid;
        }
        size = lo;
    }

    const Measurement m = measure(spec, size);
    if (m.inkHeight > safeHeight + 0.5) {
        layout.warnings << QCoreApplication::translate("Label", "Text is %1 mm tall, only %2 mm are printable")
                               .arg(m.inkHeight / PtPerMm, 0, 'f', 1)
                               .arg(safeHeight / PtPerMm, 0, 'f', 1);
    }

    const double length = spec.autoLength
                              ? std::max(m.textWidth + 2 * margin + artworkSpace, 8 * PtPerMm)
                              : spec.lengthMm * PtPerMm;

    if (m.textWidth > length - 2 * margin - artworkSpace + 0.5) {
        layout.overflow = true;
        layout.warnings << QCoreApplication::translate("Label", "Text needs %1 mm of length")
                               .arg((m.textWidth + 2 * margin + artworkSpace) / PtPerMm,
                                    0, 'f', 0);
    }

    // Place the ink inside the printable strip, not on the tape as a whole.
    const double safeTop = (spec.pagePt() - safeHeight) / 2;
    double inkOffset = (safeHeight - m.inkHeight) / 2;
    if (spec.valign == VAlign::Top)
        inkOffset = 0;
    else if (spec.valign == VAlign::Bottom)
        inkOffset = safeHeight - m.inkHeight;

    layout.font = buildFont(spec, size);
    layout.sizePt = size;
    layout.lengthPt = length;
    layout.lineHeight = m.lineHeight;
    layout.inkHeight = m.inkHeight;
    layout.firstBaseline = safeTop + inkOffset - m.inkTop;
    layout.textWidth = m.textWidth;
    layout.lineWidths = m.widths;
    layout.lineOffsets = m.offsets;
    for (int i = 0; i < m.widths.size(); ++i)
        layout.lineFonts << buildFont(spec, size * spec.lineScale(i));
    return layout;
}

void render(QPainter &painter, const Spec &spec, const Layout &layout)
{
    const double margin = spec.marginMm * PtPerMm;
    const double safeTop = (spec.pagePt() - spec.printablePt()) / 2;

    painter.setPen(QPen(Qt::black));

    // Artwork elements are packed against their side of the label, outermost
    // first, vertically centred in the strip the head can reach; the text keeps
    // the width that remains between them.
    double textLeft = margin;
    double textRight = layout.lengthPt - margin;
    for (const PlacedArtwork &art : layout.artworks) {
        const double aspect = double(art.image.width()) / std::max(1, art.image.height());
        const double height = art.image.height() == 1
                                  ? spec.printablePt() * 0.75
                                  : std::min(spec.printablePt(), art.width / aspect);
        const double width = art.width;
        double y = safeTop + (spec.printablePt() - height) / 2;
        double x = art.side == ArtSide::Left ? textLeft : textRight - width;
        if (art.onDotGrid) {
            // One image pixel per printer dot, so it must start on a dot.
            y = snapToDots(y, dotPtOf(spec));
            x = art.side == ArtSide::Left ? std::ceil(x / dotPtOf(spec) - 1e-6) * dotPtOf(spec)
                                          : std::floor(x / dotPtOf(spec) + 1e-6) * dotPtOf(spec);
        }

        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform,
                              art.image.height() > 1 && !art.onDotGrid);
        painter.drawImage(QRectF(x, y, width, height), art.image);
        painter.restore();

        if (art.side == ArtSide::Left)
            textLeft += width + margin;
        else
            textRight -= width + margin;
    }

    if (spec.frame) {
        const double inset = 1.0;
        painter.save();
        painter.setPen(QPen(Qt::black, 1.2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(QRectF(inset, safeTop + inset,
                                layout.lengthPt - 2 * inset,
                                spec.printablePt() - 2 * inset));
        painter.restore();
    }

    // The font is defined in units, so the coordinate system is scaled down for
    // the text output to keep one unit at 1/10 pt.
    painter.save();
    painter.scale(1.0 / UnitsPerPt, 1.0 / UnitsPerPt);
    const QStringList lines = spec.lines();
    for (int i = 0; i < lines.size(); ++i) {
        painter.setFont(i < layout.lineFonts.size() ? layout.lineFonts.at(i) : layout.font);
        const double y = layout.firstBaseline
                         + (i < layout.lineOffsets.size() ? layout.lineOffsets.at(i)
                                                          : i * layout.lineHeight);
        const double w = i < layout.lineWidths.size() ? layout.lineWidths.at(i) : 0.0;
        double x;
        switch (spec.align) {
        case Align::Left:  x = textLeft; break;
        case Align::Right: x = textRight - w; break;
        default:           x = textLeft + (textRight - textLeft - w) / 2; break;
        }
        painter.drawText(QPointF(x * UnitsPerPt, y * UnitsPerPt), lines.at(i));
    }
    painter.restore();
}

QImage renderToImage(const Spec &spec, const Layout &layout, int dpi)
{
    const double scale = dpi / 72.0;
    const int w = std::max(1, int(qRound(layout.lengthPt * scale)));
    const int h = std::max(1, int(qRound(spec.pagePt() * scale)));

    QImage image(w, h, QImage::Format_RGB32);
    image.fill(Qt::white);

    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.scale(scale, scale);
    render(p, spec, layout);
    p.end();

    // The printer is monochrome, so grey is closer to the result than colour.
    QImage grey = image.convertToFormat(QImage::Format_Grayscale8);

    // Emoji artwork lives mostly in the middle greys, which a monochrome tape
    // dithers away to almost nothing. Stretching the range keeps the shapes
    // legible without turning them into black blobs.
    uchar curve[256];
    for (int i = 0; i < 256; ++i) {
        const double v = std::clamp((i / 255.0 - 0.12) / 0.76, 0.0, 1.0);
        curve[i] = uchar(qRound(v * 255));
    }
    for (int y = 0; y < grey.height(); ++y) {
        uchar *line = grey.scanLine(y);
        for (int x = 0; x < grey.width(); ++x)
            line[x] = curve[line[x]];
    }
    return grey;
}

void paintLabel(QPainter &painter, const Spec &spec, const Layout &layout, int dpi)
{
    if (!needsRasterGlyphs(spec)) {
        render(painter, spec, layout);
        return;
    }
    const QImage image = renderToImage(spec, layout, dpi);
    painter.drawImage(QRectF(0, 0, layout.lengthPt, spec.pagePt()), image);
}

namespace {

QPageSize labelPageSize(const Spec &spec, const Layout &layout)
{
    return QPageSize(QSizeF(spec.pagePt(), layout.lengthPt), QPageSize::Point,
                     QStringLiteral("label"), QPageSize::ExactMatch);
}

// Paints one label onto the current PDF page: the tape runs across the page.
void paintPdfPage(QPainter &p, double resolution, const Spec &spec, const Layout &layout)
{
    p.save();
    const double s = resolution / 72.0;
    p.scale(s, s);
    p.translate(spec.pagePt(), 0);
    p.rotate(90);
    if (spec.mirror) {
        p.translate(layout.lengthPt, 0);
        p.scale(-1, 1);
    }
    paintLabel(p, spec, layout, int(resolution));
    p.restore();
}

} // namespace

bool writePdfPages(const QString &path, const QList<Spec> &specs, const QList<Layout> &layouts)
{
    if (specs.isEmpty() || specs.size() != layouts.size())
        return false;
    QPdfWriter writer(path);
    writer.setResolution(600);
    writer.setPageSize(labelPageSize(specs.first(), layouts.first()));
    writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);

    QPainter p;
    if (!p.begin(&writer))
        return false;
    for (int i = 0; i < specs.size(); ++i) {
        if (i > 0) {
            // The size has to be set before newPage() for it to apply to it.
            writer.setPageSize(labelPageSize(specs.at(i), layouts.at(i)));
            writer.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
            writer.newPage();
        }
        paintPdfPage(p, writer.resolution(), specs.at(i), layouts.at(i));
    }
    return p.end();
}

PageSize writePdf(const QString &path, const Spec &spec, const Layout &layout)
{
    writePdfPages(path, {spec}, {layout});
    return {int(qRound(spec.pagePt())), int(qRound(layout.lengthPt))};
}

} // namespace ptouch
