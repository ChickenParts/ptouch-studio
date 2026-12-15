// Layout and rendering of a single label.
//
// Everything is measured in PostScript points (1 pt = 1/72 inch) because that is
// how CUPS takes page sizes. Preview, PDF export and printing share the same
// functions, so what you see on screen is what ends up on the tape.
#pragma once

#include <QFont>
#include <QImage>

#include "Graphics.h"
#include <QList>
#include <QString>
#include <QStringList>

class QPainter;

namespace ptouch {

constexpr double PtPerMm = 72.0 / 25.4;

// Fonts are sized in pixels rather than points: Qt converts point sizes against
// the device DPI, which makes the on-screen preview and the 600 dpi PDF diverge
// by a factor of DPI/72. One unit = 1/UnitsPerPt point.
constexpr int UnitsPerPt = 10;

// Resolution assumed when no model is known — nearly every P-touch prints at 180 dpi.
constexpr int HeadDpiDefault = 180;


struct Tape {
    double widthMm;
    int pageWidthPt;   // page width for CUPS
    int dots180;       // printable dots on a 180 dpi head
    int dots360;       // printable dots on a 360 dpi head
};

struct PrinterModel {
    QString name;      // as Brother writes it, e.g. "PT-P710BT"
    int headDots;      // width of the print head
    int dpi;
};

// The head never reaches the full tape width — a margin stays blank along both
// edges. These figures, and the head widths below, are taken from ptouch-print
// by Dominic Radermacher (GPL-3.0, https://dominic.familie-radermacher.ch/
// projekte/ptouch-print/), which maintains them against real hardware. Only the
// numbers are used here; none of its code is.
const QList<Tape> &tapes();
const Tape *tapeFor(double widthMm);
int tapeIndex(double widthMm);   // position in tapes(), -1 if unknown

const QList<PrinterModel> &printerModels();
// Longest model whose name the given device name starts with — Bluetooth names
// carry a serial number ("PT-P710BT3015"), so an exact match will not do.
const PrinterModel *modelFor(const QString &deviceName);
constexpr int DefaultHeadDots = 128;   // what nearly every P-touch has
constexpr int DefaultDpi = 180;

enum class Align { Left, Center, Right };
// Placement of the text block across the tape, within the printable strip.
enum class VAlign { Top, Center, Bottom };

// Which end of the label an artwork element is packed against.
enum class ArtSide { Left, Right };

// One artwork element beside the text: an imported picture or a code. A label
// can carry several (e.g. a logo and a QR code); elements on the same side are
// packed outward-in in list order, each separated by the side margin.
struct Artwork {
    QString picturePath;              // set for a picture (file) …
    QByteArray pictureData;           // … or picture bytes held in memory
    QByteArray pictureFormat;         //     Qt format of those bytes, e.g. "SVG"
    CodeType codeType = CodeType::None; // … or a code type with data
    QString codeData;
    ArtSide side = ArtSide::Left;
    double scale = 1.0;               // share of the printable height, 0.1 … 1
    bool isPicture() const { return !picturePath.isEmpty() || !pictureData.isEmpty(); }
    bool isEmpty() const { return !isPicture() && codeType == CodeType::None; }
};

struct Spec {
    QString text = QStringLiteral("Example");
    double tapeMm = 12.0;
    QString family = QStringLiteral("DejaVu Sans");
    bool bold = true;
    bool italic = false;
    bool autoSize = true;
    double sizePt = 20.0;
    Align align = Align::Center;
    VAlign valign = VAlign::Center;
    bool autoLength = true;
    double lengthMm = 50.0;
    double marginMm = 3.0;
    double lineSpacing = 1.1;
    // Size of each line relative to the computed font size (1.0 = full). Lines
    // past the end repeat the last value; empty means every line at 1.0. Auto
    // size scales the whole stack, so the ratios between lines are kept.
    QList<double> lineScales;
    bool frame = false;
    bool mirror = false;
    bool autocut = true;
    int copies = 1;
    QString model;     // empty means "assume a 128 dot, 180 dpi head"

    // Optional artwork beside the text. The single picture/code fields are the
    // original interface and remain supported; when both a picture and a code
    // are set, both are drawn (picture outermost). `extraArtwork` adds further
    // independent elements. Everything is scaled to the printable height.
    using Side = ArtSide;
    QString picturePath;
    QByteArray pictureData;           // embedded picture; wins over picturePath
    QByteArray pictureFormat;
    CodeType codeType = CodeType::None;
    QString codeData;
    Side artworkSide = Side::Left;    // side of the code
    Side pictureSide = Side::Left;    // side of the picture
    double pictureScale = 1.0;        // picture height as a share of the printable height
    QList<Artwork> extraArtwork;

    // All artwork elements in drawing order: picture, code, then extraArtwork.
    QList<Artwork> artworkItems() const;
    bool rotated = false;   // text and artwork turned 90°, for wide tape

    QStringList lines() const;
    double lineScale(int line) const;
    double tapePt() const;        // physical tape width
    double printablePt() const;   // height the print head can blacken

    // Width of the page handed to CUPS. Never wider than the print head: the
    // driver drops whatever exceeds it, and from one side only, which shifts the
    // whole label. On tape narrower than the head this is the tape width, so
    // nothing changes there — the clamp only bites on 24 mm and wider.
    double pagePt() const;
    double headPt() const;   // width of the print head
};

// An artwork element after layout: monochrome image plus the length it takes.
struct PlacedArtwork {
    QImage image;
    double width = 0;          // along the tape, in points
    ArtSide side = ArtSide::Left;
    bool onDotGrid = false;    // a QR code: one pixel per printer dot, drawn unsmoothed
};

struct Layout {
    QFont font;
    QList<PlacedArtwork> artworks;   // every element, in drawing order
    QImage artwork;        // first element (kept for existing callers)
    double artworkWidth = 0;   // width of the first element, in points
    double artworkSpace = 0;   // total length taken by all elements incl. gaps
    QString artworkError;
    double sizePt = 0;
    double lengthPt = 0;
    double lineHeight = 0;
    double inkHeight = 0;      // height of the actual glyphs, not of the font metrics
    double firstBaseline = 0;  // tape edge -> baseline of the first line
    double textWidth = 0;
    QList<double> lineWidths;
    QList<QFont> lineFonts;      // font of each line (sizes may differ)
    QList<double> lineOffsets;   // baseline of each line below the first one
    bool overflow = false;
    QStringList warnings;
};

// Line sizes as typed by people: percentages separated by commas or spaces,
// e.g. "100, 50". Invalid entries are skipped; empty text gives an empty list.
QList<double> parseLineScales(const QString &text);
QString formatLineScales(const QList<double> &scales);

QFont buildFont(const Spec &spec, double sizePt);
Layout computeLayout(const Spec &spec);

// True when the text needs glyphs that only a colour bitmap font provides.
// Those cannot be embedded into a PDF — such labels are rendered as an image.
bool needsRasterGlyphs(const Spec &spec);

// Draws the label lying down: x runs along the tape, y across it, origin top left.
void render(QPainter &painter, const Spec &spec, const Layout &layout);

// Same, but falls back to an image where glyphs cannot be drawn as outlines.
// `dpi` controls the resolution of that fallback.
void paintLabel(QPainter &painter, const Spec &spec, const Layout &layout, int dpi);

// Renders the label into a greyscale image — what a monochrome printer will get.
QImage renderToImage(const Spec &spec, const Layout &layout, int dpi);

// Writes a PDF whose page size matches the label exactly; returns it in points.
struct PageSize { int widthPt; int heightPt; };
PageSize writePdf(const QString &path, const Spec &spec, const Layout &layout);

// One PDF with a page per label, each page sized to its own label. Returns
// false if the file cannot be written.
bool writePdfPages(const QString &path, const QList<Spec> &specs, const QList<Layout> &layouts);

} // namespace ptouch
