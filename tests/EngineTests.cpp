// Checks the measurements that were verified against the real device.
//
// The crux is font scaling: Qt converts point sizes against the device DPI. Scaling
// the coordinate system on top of that (600 dpi PDF) makes the text come out DPI/72
// too large while every other measurement looks right. So this does not merely do
// arithmetic — it rasterises the produced PDF and measures the ink.
#include "Engine.h"
#include "Graphics.h"
#include "Template.h"
#include "Sdp.h"
#include "Status.h"

#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <cerrno>
#include <cmath>
#include <utility>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace ptouch;

namespace {

int failures = 0;

void check(bool condition, const QString &what)
{
    std::printf("%s  %s\n", condition ? "ok  " : "FAIL", qPrintable(what));
    if (!condition)
        ++failures;
}

void checkNear(double actual, double expected, double tolerance, const QString &what)
{
    const bool ok = std::fabs(actual - expected) <= tolerance;
    std::printf("%s  %s (%.2f, expected %.2f ± %.2f)\n",
                ok ? "ok  " : "FAIL", qPrintable(what), actual, expected, tolerance);
    if (!ok)
        ++failures;
}

// Rasterises the PDF at 10 pixels per millimetre and measures the actual ink.
struct Ink {
    bool valid = false;
    double pageWidthMm = 0, pageHeightMm = 0;
    double acrossMm = 0, alongMm = 0;
    double marginTopMm = 0, marginBottomMm = 0;
    double marginLeadMm = 0, marginTrailMm = 0;
};

Ink measurePdf(const QString &pdfPath, const QString &workDir)
{
    Ink ink;
    const QString stem = workDir + QStringLiteral("/raster");
    QProcess pdftoppm;
    pdftoppm.start(QStringLiteral("pdftoppm"),
                   {QStringLiteral("-r"), QStringLiteral("254"), QStringLiteral("-gray"),
                    QStringLiteral("-png"), pdfPath, stem});
    if (!pdftoppm.waitForFinished(30000) || pdftoppm.exitCode() != 0)
        return ink;   // without poppler-utils this part is skipped

    QImage image(stem + QStringLiteral("-1.png"));
    if (image.isNull())
        image = QImage(stem + QStringLiteral("-01.png"));
    if (image.isNull())
        return ink;

    image = image.convertToFormat(QImage::Format_Grayscale8);
    const int w = image.width(), h = image.height();
    int minX = w, maxX = -1, minY = h, maxY = -1;
    for (int y = 0; y < h; ++y) {
        const uchar *line = image.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (line[x] < 128) {
                minX = std::min(minX, x); maxX = std::max(maxX, x);
                minY = std::min(minY, y); maxY = std::max(maxY, y);
            }
        }
    }
    if (maxX < 0)
        return ink;

    ink.valid = true;
    ink.pageWidthMm = w / 10.0;
    ink.pageHeightMm = h / 10.0;
    ink.acrossMm = (maxX - minX + 1) / 10.0;
    ink.alongMm = (maxY - minY + 1) / 10.0;
    ink.marginTopMm = minX / 10.0;
    ink.marginBottomMm = (w - 1 - maxX) / 10.0;
    ink.marginLeadMm = minY / 10.0;
    ink.marginTrailMm = (h - 1 - maxY) / 10.0;
    return ink;
}

void testTapeTable()
{
    check(tapes().size() == 8, "eight tape widths known");
    check(tapeFor(12.0) != nullptr, "12 mm is a known tape width");
    check(tapeFor(13.0) == nullptr, "13 mm is not a known tape width");
    check(tapeIndex(24.0) == 6, "24 mm sits between 21 and 36 mm");

    Spec s;
    s.tapeMm = 12.0;
    checkNear(s.tapePt(), 34.0, 0.01, "12 mm tape is 34 pt wide");
    checkNear(s.printablePt() / PtPerMm, 10.73, 0.05, "12 mm tape: printable height");
    s.tapeMm = 24.0;
    checkNear(s.printablePt() / PtPerMm, 18.06, 0.05, "24 mm tape: printable height");

    // The head is the limit whenever the tape could take more: 36 mm tape would
    // allow 192 dots, but a 128 dot head reaches only 18.06 mm of it.
    s.tapeMm = 36.0;
    s.model = QStringLiteral("PT-P710BT");
    checkNear(s.printablePt() / PtPerMm, 18.06, 0.05, "128 dot head limits wide tape");
    s.model = QStringLiteral("PT-P900Wc");
    checkNear(s.printablePt() / PtPerMm, 32.0, 0.6, "360 dpi head prints wider");
    s.tapeMm = 12.0;
    s.model = QStringLiteral("PT-2300");           // 112 dot head
    checkNear(s.printablePt() / PtPerMm, 10.73, 0.05, "narrow head, narrow tape unaffected");
}

void testAutoSizeFillsTape()
{
    // Automatic sizing has to use the printable height rather than the font
    // metrics, otherwise the text stays noticeably smaller than it could be.
    for (const double width : {12.0, 24.0}) {
        Spec s;
        s.tapeMm = width;
        s.text = QStringLiteral("Workshop");
        const Layout l = computeLayout(s);
        checkNear(l.inkHeight, s.printablePt(), 0.6,
                  QStringLiteral("%1 mm: text fills the printable height").arg(width));
        check(l.warnings.isEmpty(), QStringLiteral("%1 mm: no warning").arg(width));
    }
}

void testMultiLineShrinks()
{
    Spec one, two;
    one.text = QStringLiteral("Fuse box");
    two.text = QStringLiteral("Fuse box\nF3 16A");
    const Layout l1 = computeLayout(one);
    const Layout l2 = computeLayout(two);
    check(l2.sizePt < l1.sizePt, "two lines yield a smaller font");
    checkNear(l2.inkHeight, two.printablePt(), 0.6, "two lines fill the tape height");
}

void testFixedLength()
{
    Spec s;
    s.text = QStringLiteral("Left");
    s.autoLength = false;
    s.lengthMm = 60;
    const Layout l = computeLayout(s);
    checkNear(l.lengthPt / PtPerMm, 60.0, 0.01, "fixed length is honoured");
    check(!l.overflow, "short text fits the fixed length");
}

void testOverflowDetected()
{
    Spec s;
    s.text = QStringLiteral("A very long text that will not fit");
    s.autoLength = false;
    s.autoSize = false;
    s.sizePt = 30;
    s.lengthMm = 20;
    const Layout l = computeLayout(s);
    check(l.overflow, "overlong text is detected");
    check(!l.warnings.isEmpty(), "overlong text produces a warning");
}

void testPdfGeometry(const QString &workDir)
{
    Spec s;
    s.tapeMm = 12.0;
    s.text = QStringLiteral("Workshop");
    const Layout l = computeLayout(s);

    const QString pdf = workDir + QStringLiteral("/label.pdf");
    const PageSize page = writePdf(pdf, s, l);
    check(page.widthPt == 34, "PDF page is 34 pt wide");
    checkNear(page.heightPt / PtPerMm, l.lengthPt / PtPerMm, 0.5,
              "PDF page length matches the layout");

    const Ink ink = measurePdf(pdf, workDir);
    if (!ink.valid) {
        std::printf("skipped: pdftoppm not available\n");
        return;
    }
    checkNear(ink.pageWidthMm, 12.0, 0.15, "rasterised page is 12 mm wide");
    checkNear(ink.acrossMm, 10.6, 0.8, "ink uses the printable tape height");
    checkNear(ink.marginTopMm, ink.marginBottomMm, 0.5, "text is centred on the tape");
    // The measured margin is the configured one plus the glyph's side bearing,
    // which depends on the first and last letter — hence the generous tolerance.
    checkNear(ink.marginLeadMm, s.marginMm, 1.0, "leading side margin as configured");
    checkNear(ink.marginTrailMm, s.marginMm, 1.0, "trailing side margin as configured");
}

void testGlyphDetection()
{
    // Plain text and outline symbols draw as vectors; anything only the colour
    // bitmap font provides has to take the image path or the PDF loses it.
    Spec plain;
    plain.text = QStringLiteral("Workshop 12");
    check(!needsRasterGlyphs(plain), "plain text draws as outlines");

    Spec star;
    star.text = QStringLiteral("★ Shelf");
    check(!needsRasterGlyphs(star), "outline symbols draw as outlines");

    Spec emoji;
    emoji.text = QStringLiteral("🔧 Tool");
    check(needsRasterGlyphs(emoji), "pictographs need the image path");

    // The image has to carry actual ink, otherwise the emoji silently vanishes.
    const Layout l = computeLayout(emoji);
    const QImage image = renderToImage(emoji, l, 300);
    int dark = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qGray(image.pixel(x, y)) < 200)
                ++dark;
    check(dark > 500, "rendered image contains the pictograph");
    check(image.format() == QImage::Format_Grayscale8, "image is greyscale for the tape");
}

void testArtwork()
{
    // A barcode has to be sized by module width, not by available space: below
    // roughly a quarter millimetre per bar no scanner reads it.
    Spec bc;
    bc.tapeMm = 12.0;
    bc.text = QStringLiteral("Stock");
    bc.codeType = CodeType::Code128;
    bc.codeData = QStringLiteral("ABC-12345");
    const Layout lbc = computeLayout(bc);
    check(!lbc.artwork.isNull(), "barcode is rendered");
    const double moduleMm = lbc.artworkWidth / std::max(1, lbc.artwork.width()) / PtPerMm;
    checkNear(moduleMm, 0.28, 0.05, "barcode modules are wide enough to scan");
    check(lbc.lengthPt > bc.marginMm * 2 * PtPerMm + lbc.artworkWidth,
          "label grew to hold barcode and text");

    // Code 128 set B is ASCII only; anything else has to be refused rather than
    // silently mangled.
    QString error;
    check(renderCode(CodeType::Code128, QStringLiteral("Grüße"), &error).isNull()
              && !error.isEmpty(), "non-ASCII is rejected for Code 128");

    if (qrAvailable()) {
        Spec qr;
        qr.tapeMm = 24.0;
        qr.codeType = CodeType::Qr;
        qr.codeData = QStringLiteral("https://example.org");
        const Layout lqr = computeLayout(qr);
        check(!lqr.artwork.isNull(), "QR code is rendered");
        check(lqr.artwork.width() == lqr.artwork.height(), "QR code is square");

        // Every module is a whole number of printer dots, the image one pixel
        // per dot and pure black and white, so nothing is smoothed or squeezed.
        const double dotPt = 72.0 / 180.0;
        const QImage raw = renderCode(CodeType::Qr, qr.codeData);
        const int modules = raw.height() - 2 * QrQuietModules;   // 25: a version 2 code
        const auto dotsPerModule = [&](const Layout &l) {
            return l.artwork.height() % modules == 0 ? l.artwork.height() / modules : -1;
        };
        const auto pureBlackAndWhite = [](const QImage &image) {
            const QImage g = image.convertToFormat(QImage::Format_Grayscale8);
            for (int y = 0; y < g.height(); ++y)
                for (int x = 0; x < g.width(); ++x)
                    if (g.constScanLine(y)[x] != 0 && g.constScanLine(y)[x] != 0xff)
                        return false;
            return true;
        };
        check(dotsPerModule(lqr) == 5, "24 mm: a 25-module code gets 5 dots per module (125 of 128)");
        check(pureBlackAndWhite(lqr.artwork), "QR image is pure black and white");
        checkNear(lqr.artworkWidth, lqr.artwork.width() * dotPt, 1e-6, "QR image is one pixel per dot");

        // The Stocker case: a short code is a 21-module version 1, 6 dots a
        // module (126 of 128). Above and below that leaves 1 dot plus the
        // 21-dot blank tape edge, 22 dots: more than 3 modules, less than 4.
        Spec shortCode = qr;
        shortCode.codeData = QStringLiteral("TUB-0027");
        const Layout ls = computeLayout(shortCode);
        check(ls.artwork.height() == 126, "24 mm: a version 1 code gets 6 dots per module");
        check(ls.artwork.width() == 126, "the 3 mm side margin is blank enough, no padding");

        // On 12 mm tape the blank edge is thin, so modules shrink until the
        // unused head rows make up the blank.
        Spec narrow = qr;
        narrow.tapeMm = 12.0;
        const Layout ln = computeLayout(narrow);
        check(dotsPerModule(ln) == 2, "12 mm: 2 dots per module keep 3 modules of blank");

        // A frame runs along the printable strip, so the tape edge does not count.
        Spec framed = shortCode;
        framed.frame = true;
        const Layout lf = computeLayout(framed);
        check(lf.artwork.height() == 21 * 4, "with a frame: 4 dots per module, 22 dots blank each side");

        // A side margin too short for the blank is made up with white columns.
        Spec tight = shortCode;
        tight.marginMm = 1.0;
        const Layout lt = computeLayout(tight);
        check(lt.artwork.height() == 126 && lt.artwork.width() == 126 + 2 * 11,
              "1 mm margin: 11 white columns each side make 18 dots of blank");
    } else {
        std::printf("skipped: built without libqrencode\n");
    }
}

void testDataMatrix()
{
    if (!dataMatrixAvailable()) {
        std::printf("skipped: built without libdmtx\n");
        return;
    }
    // A container code is 14×14 modules: up to eight codewords, and digit
    // pairs take one each. renderCode() adds a two-module quiet zone.
    const QImage raw = renderCode(CodeType::DataMatrix, QStringLiteral("TUB-0027"));
    check(raw.width() == 14 + 2 * DataMatrixQuietModules && raw.height() == raw.width(),
          "TUB-0027 is a 14x14 Data Matrix");
    check(renderCode(CodeType::DataMatrix, QStringLiteral("CTRXX-0001")).width() == 18,
          "a five-letter prefix and four digits still fit 14x14");
    check(renderCode(CodeType::DataMatrix, QStringLiteral("CTRXX-99999")).width() == 20,
          "five digits need 16x16");

    // The solid finder edges are the left column and the bottom row.
    const auto dark = [&](int x, int y) {
        return raw.pixelColor(x + DataMatrixQuietModules, y + DataMatrixQuietModules).lightness() < 128;
    };
    bool left = true, bottom = true;
    for (int i = 0; i < 14; ++i) {
        left = left && dark(0, i);
        bottom = bottom && dark(i, 13);
    }
    check(left && bottom, "Data Matrix finder L is on the left and bottom");
    bool alternates = true;
    for (int x = 0; x < 14; ++x)
        alternates = alternates && dark(x, 0) == (x % 2 == 0);
    check(alternates, "Data Matrix top edge alternates (so it is not upside down)");

    // On 24 mm tape: 9 dots a module (126 of 128); above and below 1 dot plus
    // the 21-dot tape edge, more than two modules.
    Spec dm;
    dm.tapeMm = 24.0;
    dm.codeType = CodeType::DataMatrix;
    dm.codeData = QStringLiteral("TUB-0027");
    const Layout l = computeLayout(dm);
    check(l.artwork.height() == 126 && l.artwork.width() == 126,
          "24 mm: a 14x14 Data Matrix gets 9 dots per module");
    checkNear(l.artworkWidth, 126 * 72.0 / 180.0, 1e-6, "Data Matrix image is one pixel per dot");

    QString error;
    check(renderCode(CodeType::DataMatrix, QString(), &error).isNull(), "empty data gives no code");
}

void testBlankLinesDoNotShiftText()
{
    // A stray newline before or after the text must neither shrink it nor push
    // it off-centre: the ink stays centred in the printable strip.
    Spec plain;
    plain.tapeMm = 24.0;
    plain.text = QStringLiteral("Example\nasdfasfd\nasdfasdf");
    const Layout lp = computeLayout(plain);
    for (const QString &text : {plain.text + QStringLiteral("\n"),
                                QStringLiteral("\n") + plain.text}) {
        Spec s = plain;
        s.text = text;
        const Layout l = computeLayout(s);
        checkNear(l.sizePt, lp.sizePt, 0.2, "blank edge line keeps the font size");
        const QImage img = renderToImage(s, l, 360);
        int top = -1, bottom = -1;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (qGray(img.pixel(x, y)) < 128) {
                    if (top < 0) top = y;
                    bottom = y;
                    break;
                }
        const double safeTop = (s.pagePt() - s.printablePt()) / 2 * 5.0;   // 360/72
        const double safeBottom = img.height() - safeTop;
        checkNear(top - safeTop, safeBottom - 1 - bottom, 6.0,
                  "text with a blank edge line is centred vertically");
    }
}

void testLineSizes()
{
    // A half-size second line: the stack still fills the strip, the second line
    // is drawn at half the first line's size, and the first line can be larger
    // than it would be with two equal lines.
    check(parseLineScales(QStringLiteral("100, 50")) == QList<double>({1.0, 0.5}),
          "line sizes are parsed from percentages");
    check(parseLineScales(QString()).isEmpty(), "no line sizes means all equal");

    Spec equal;
    equal.tapeMm = 24.0;
    equal.text = QStringLiteral("USB CABLES\nTUB-0027 desk shelf");
    Spec mixed = equal;
    mixed.lineScales = {1.0, 0.5};
    const Layout le = computeLayout(equal);
    const Layout lm = computeLayout(mixed);
    check(lm.lineFonts.size() == 2, "each line has its own font");
    checkNear(lm.lineFonts.at(1).pixelSize(), lm.lineFonts.at(0).pixelSize() / 2.0, 1.0,
              "second line is half the size of the first");
    check(lm.sizePt > le.sizePt * 1.15, "big line grows when the second line is small");
    checkNear(lm.inkHeight, mixed.printablePt(), 1.0, "mixed sizes still fill the strip");
    check(lm.lineOffsets.at(1) < le.lineOffsets.at(1) * 1.2 && lm.lineOffsets.at(1) > 0,
          "second baseline sits below the first");

    // Repeat-last: a third line takes the last given size.
    Spec three = mixed;
    three.text += QStringLiteral("\nthird");
    check(qFuzzyCompare(three.lineScale(2), 0.5), "lines past the list repeat the last size");
}

void testVerticalAlignment()
{
    // Top/bottom put the ink against that edge of the printable strip, centre
    // splits the gap. A fixed small size leaves room to see the difference.
    auto inkRows = [](const Spec &s) {
        const QImage img = renderToImage(s, computeLayout(s), 360);
        int top = -1, bottom = -1;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (qGray(img.pixel(x, y)) < 128) {
                    if (top < 0) top = y;
                    bottom = y;
                    break;
                }
        const double safeTop = (s.pagePt() - s.printablePt()) / 2 * 5.0;   // 360/72
        return std::pair<double, double>(top - safeTop,
                                         img.height() - safeTop - 1 - bottom);
    };
    Spec s;
    s.tapeMm = 24.0;
    s.text = QStringLiteral("TUB");
    s.autoSize = false;
    s.sizePt = 12.0;
    s.valign = VAlign::Top;
    auto [tTop, tBottom] = inkRows(s);
    s.valign = VAlign::Bottom;
    auto [bTop, bBottom] = inkRows(s);
    s.valign = VAlign::Center;
    auto [cTop, cBottom] = inkRows(s);
    checkNear(tTop, 0, 3, "top alignment puts ink at the top of the strip");
    checkNear(bBottom, 0, 3, "bottom alignment puts ink at the bottom of the strip");
    checkNear(cTop, cBottom, 4, "centre alignment splits the gap");
    check(tBottom > 40 && bTop > 40, "small text leaves a visible gap on the other side");
}

void testLogoAndQr(const QString &workDir)
{
    // A logo and a QR code are independent elements and both land on the label.
    if (!qrAvailable()) {
        std::printf("skipped: built without libqrencode\n");
        return;
    }
    QImage logo(64, 64, QImage::Format_RGB32);
    logo.fill(Qt::black);
    const QString logoPath = workDir + QStringLiteral("/logo.png");
    logo.save(logoPath);

    Spec qrOnly;
    qrOnly.tapeMm = 24.0;
    qrOnly.text = QStringLiteral("TUB-0027");
    qrOnly.codeType = CodeType::Qr;
    qrOnly.codeData = QStringLiteral("stocker:container:TUB-0027");
    const Layout lq = computeLayout(qrOnly);

    Spec both = qrOnly;
    both.picturePath = logoPath;
    const Layout lb = computeLayout(both);
    check(lb.artworks.size() == 2, "picture and QR code are both laid out");
    check(lb.lengthPt > lq.lengthPt + lb.artworks.at(0).width,
          "label grew to hold the logo as well as the QR code");

    // A scaled-down picture takes proportionally less length.
    Spec half = both;
    half.pictureScale = 0.5;
    const Layout lh = computeLayout(half);
    checkNear(lh.artworks.at(0).width, lb.artworks.at(0).width / 2, 0.5,
              "picture at 50 % takes half the length");

    // Logo left, QR right, via an extra element: ink at both ends, text between.
    Spec split = qrOnly;
    split.codeType = CodeType::None;
    split.picturePath = logoPath;
    Artwork rightQr;
    rightQr.codeType = CodeType::Qr;
    rightQr.codeData = QStringLiteral("stocker:container:TUB-0027");
    rightQr.side = ArtSide::Right;
    split.extraArtwork << rightQr;
    const Layout ls = computeLayout(split);
    check(ls.artworks.size() == 2 && ls.artworks.at(1).side == ArtSide::Right,
          "extra QR element is placed on the right");
    const QImage img = renderToImage(split, ls, 180);
    auto inkInColumns = [&img](int from, int to) {
        for (int x = std::max(0, from); x < std::min(img.width(), to); ++x)
            for (int y = 0; y < img.height(); ++y)
                if (qGray(img.pixel(x, y)) < 64)
                    return true;
        return false;
    };
    const double dotsPerPt = 180 / 72.0;
    const int m = int(split.marginMm * PtPerMm * dotsPerPt);
    const int logoW = int(ls.artworks.at(0).width * dotsPerPt);
    const int qrW = int(ls.artworks.at(1).width * dotsPerPt);
    check(inkInColumns(m + 2, m + logoW - 2), "logo is drawn at the left end");
    check(inkInColumns(img.width() - m - qrW + 2, img.width() - m - 2),
          "QR code is drawn at the right end");
    check(renderCode(CodeType::Qr, QStringLiteral("x")).isNull() == false, "QR encoder works");
}

void testTemplateFields()
{
    const Record r{{QStringLiteral("code"), QStringLiteral("TUB-0027")},
                   {QStringLiteral("category"), QStringLiteral("USB CABLES")},
                   {QStringLiteral("hint"), QString()},
                   {QStringLiteral("evil"), QStringLiteral("{code}")},
                   {QStringLiteral("multi"), QStringLiteral("a\nb")}};
    QStringList missing;
    check(substituteFields(QStringLiteral("{category} / {code}"), r, &missing)
              == QStringLiteral("USB CABLES / TUB-0027") && missing.isEmpty(),
          "fields are substituted");
    check(substituteFields(QStringLiteral("{{code}} {{ }}"), r) == QStringLiteral("{code} { }"),
          "doubled braces give literal braces");
    check(substituteFields(QStringLiteral("{evil}"), r) == QStringLiteral("{code}"),
          "values are not expanded again");
    check(substituteFields(QStringLiteral("{multi}"), r) == QStringLiteral("a b"),
          "line breaks in values become spaces");
    check(substituteFields(QStringLiteral("{1x} {not a field}"), r)
              == QStringLiteral("{1x} {not a field}"), "non-names in braces are kept");
    substituteFields(QStringLiteral("{code} {nope}"), r, &missing);
    check(missing == QStringList{QStringLiteral("nope")}, "missing fields are reported");

    Spec t;
    t.tapeMm = 24.0;
    t.text = QStringLiteral("{category}\n{code}\n{hint}");
    t.codeType = CodeType::Qr;
    t.codeData = QStringLiteral("stocker:container:{code}");
    check(templateFields(t) == QStringList({QStringLiteral("category"), QStringLiteral("code"),
                                            QStringLiteral("hint")}),
          "template fields are listed in order");
    Spec filled;
    QString error;
    check(fillTemplate(t, r, &filled, &error) && filled.codeData
              == QStringLiteral("stocker:container:TUB-0027"), "codes are filled too");
    check(!fillTemplate(t, Record{{QStringLiteral("code"), QStringLiteral("X")}}, &filled, &error)
              && error.contains(QStringLiteral("category")), "a missing field is an error");

    // An empty optional hint on its own line disappears and the stack regrows.
    Spec twoLines = t;
    twoLines.text = QStringLiteral("{category}\n{code}");
    Spec a, b;
    fillTemplate(t, r, &a);
    fillTemplate(twoLines, r, &b);
    checkNear(computeLayout(a).sizePt, computeLayout(b).sizePt, 0.2,
              "an empty last-line hint does not shrink the text");
}

void testTemplateRoundTrip(const QString &workDir)
{
    QImage logo(32, 16, QImage::Format_RGB32);
    logo.fill(Qt::black);
    const QString logoPath = workDir + QStringLiteral("/tpl-logo.png");
    logo.save(logoPath);

    Template tpl;
    tpl.name = QStringLiteral("Stocker container");
    tpl.sample = {{QStringLiteral("code"), QStringLiteral("TUB-0001")},
                  {QStringLiteral("category"), QStringLiteral("SAMPLE")}};
    Spec &s = tpl.spec;
    s.tapeMm = 24.0;
    s.text = QStringLiteral("{category}\n{code}");
    s.family = QStringLiteral("DejaVu Sans");
    s.bold = false;
    s.italic = true;
    s.autoSize = false;
    s.sizePt = 17.5;
    s.align = Align::Right;
    s.valign = VAlign::Bottom;
    s.lineSpacing = 1.25;
    s.lineScales = {1.0, 0.45};
    s.autoLength = false;
    s.lengthMm = 70;
    s.marginMm = 2.5;
    s.frame = true;
    s.mirror = true;
    s.autocut = false;
    s.picturePath = logoPath;
    s.pictureSide = ArtSide::Left;
    s.pictureScale = 0.6;
    s.codeType = CodeType::Qr;
    s.codeData = QStringLiteral("stocker:container:{code}");
    s.artworkSide = ArtSide::Right;
    Artwork bar;
    bar.codeType = CodeType::Code128;
    bar.codeData = QStringLiteral("{code}");
    bar.side = ArtSide::Right;
    bar.scale = 0.5;
    s.extraArtwork << bar;

    const QString path = workDir + QStringLiteral("/t.") + QString::fromLatin1(TemplateSuffix);
    QString error;
    check(saveTemplateFile(path, tpl, &error), "template is saved: " + error);
    QFile::remove(logoPath);   // the file must not depend on the original picture

    Template back;
    check(loadTemplateFile(path, &back, &error), "template is loaded: " + error);
    const Spec &b = back.spec;
    check(back.name == tpl.name && back.sample == tpl.sample, "name and sample survive");
    check(b.text == s.text && b.tapeMm == s.tapeMm && b.family == s.family
              && b.bold == s.bold && b.italic == s.italic && b.autoSize == s.autoSize
              && qFuzzyCompare(b.sizePt, s.sizePt) && b.align == s.align
              && b.valign == s.valign && qFuzzyCompare(b.lineSpacing, s.lineSpacing)
              && b.lineScales == s.lineScales && b.autoLength == s.autoLength
              && qFuzzyCompare(b.lengthMm, s.lengthMm) && qFuzzyCompare(b.marginMm, s.marginMm)
              && b.frame == s.frame && b.mirror == s.mirror && b.autocut == s.autocut,
          "every layout setting survives the round trip");
    check(!b.pictureData.isEmpty() && b.pictureSide == ArtSide::Left
              && qFuzzyCompare(b.pictureScale, 0.6), "picture is embedded with side and size");
    check(b.codeType == CodeType::Qr && b.codeData == s.codeData
              && b.artworkSide == ArtSide::Right, "code survives");
    check(b.extraArtwork.size() == 1 && b.extraArtwork.at(0).codeType == CodeType::Code128
              && qFuzzyCompare(b.extraArtwork.at(0).scale, 0.5), "extra artwork survives");
    check(computeLayout(b).artworks.size() == 3, "embedded picture renders without the file");

    // A second save of the loaded template is byte-identical (stable format).
    QFile f(path);
    f.open(QIODevice::ReadOnly);
    QByteArray json = f.readAll();
    f.close();
    check(templateToJson(back) == json, "saving a loaded template gives the same file");

    // Damage the picture: the checksum catches it.
    const int at = json.indexOf("\"data_base64\": \"") + 16;
    json[at] = json[at] == 'A' ? 'B' : 'A';
    check(!templateFromJson(json, &back, &error) && error.contains(QStringLiteral("sha256")),
          "a damaged embedded picture is refused");
    check(!templateFromJson(QByteArray("{\"format\":\"ptouch-studio-template\",\"version\":99}"),
                            &back, &error), "an unknown version is refused");
}

void testBatchPdf(const QString &workDir)
{
    Spec t;
    t.tapeMm = 12.0;
    t.text = QStringLiteral("{category}");
    const QList<Record> records = {{{QStringLiteral("category"), QStringLiteral("USB")}},
                                   {{QStringLiteral("category"), QStringLiteral("SCREWS AND NUTS")}}};
    QList<Spec> specs;
    QList<Layout> layouts;
    for (const Record &r : records) {
        Spec s;
        fillTemplate(t, r, &s);
        specs << s;
        layouts << computeLayout(s);
    }
    const QString batch = workDir + QStringLiteral("/batch.pdf");
    check(writePdfPages(batch, specs, layouts), "batch PDF is written");

    QProcess info;
    info.start(QStringLiteral("pdfinfo"), {QStringLiteral("-f"), QStringLiteral("1"),
                                           QStringLiteral("-l"), QStringLiteral("2"), batch});
    if (!info.waitForFinished(10000) || info.exitCode() != 0) {
        std::printf("skipped: pdfinfo not available\n");
        return;
    }
    const QString out = QString::fromUtf8(info.readAllStandardOutput());
    QList<double> lengths;
    static const QRegularExpression re(QStringLiteral("Page\\s+\\d+ size:\\s+([\\d.]+) x ([\\d.]+)"));
    for (auto it = re.globalMatch(out); it.hasNext();)
        lengths << it.next().captured(2).toDouble();
    check(lengths.size() == 2, "batch PDF has one page per record");
    if (lengths.size() == 2) {
        checkNear(lengths.at(0), layouts.at(0).lengthPt, 1.0, "page 1 has its own length");
        checkNear(lengths.at(1), layouts.at(1).lengthPt, 1.0, "page 2 has its own length");
    }

    // Page 2 of the batch rasterises exactly like a single PDF of that label.
    const QString single = workDir + QStringLiteral("/single.pdf");
    writePdf(single, specs.at(1), layouts.at(1));
    auto raster = [&workDir](const QString &pdf, int page, const QString &stem) {
        QProcess::execute(QStringLiteral("pdftoppm"),
                          {QStringLiteral("-r"), QStringLiteral("180"), QStringLiteral("-gray"),
                           QStringLiteral("-f"), QString::number(page), QStringLiteral("-l"),
                           QString::number(page), QStringLiteral("-singlefile"), pdf,
                           workDir + QLatin1Char('/') + stem});
        return QImage(workDir + QLatin1Char('/') + stem + QStringLiteral(".pgm"));
    };
    const QImage fromBatch = raster(batch, 2, QStringLiteral("b2"));
    const QImage fromSingle = raster(single, 1, QStringLiteral("s1"));
    check(!fromBatch.isNull() && fromBatch == fromSingle,
          "batch page is identical to the single-label PDF");
}

void testStatusDecoding()
{
    QByteArray frame(StatusLength, '\0');
    frame[10] = 12;      // tape width
    frame[11] = 0x01;    // laminated
    Status s = decodeStatus(frame);
    check(s.ok, "clean status counts as ready");
    check(s.tapeMm == 12, "tape width is read from byte 10");
    check(s.mediaType == QStringLiteral("laminated"), "media type is recognised");

    frame[8] = 0x01;     // no tape
    s = decodeStatus(frame);
    check(!s.ok, "an error bit invalidates the status");
    check(s.errors.contains(QStringLiteral("no tape inserted")), "error text recognised");

    s = decodeStatus(QByteArray(8, '\0'));
    check(!s.error.isEmpty(), "a short reply is rejected");
}

// SDP data elements, built by hand the way a printer sends them.
QByteArray sdpSeq(const QByteArray &content)
{
    return QByteArray(1, char(0x35)) + char(content.size()) + content;
}
QByteArray sdpUInt8(quint8 v) { return QByteArray::fromHex("08") + char(v); }
QByteArray sdpUInt16(quint16 v) { return QByteArray::fromHex("09") + char(v >> 8) + char(v & 0xff); }
QByteArray sdpUuid16(quint16 v) { return QByteArray::fromHex("19") + char(v >> 8) + char(v & 0xff); }
QByteArray sdpUuid128(const char *hex) { return QByteArray::fromHex("1c") + QByteArray::fromHex(hex); }
QByteArray sdpText(const QByteArray &s) { return QByteArray::fromHex("25") + char(s.size()) + s; }

QByteArray sdpRecord(const QByteArray &serviceClass, int channel, const QByteArray &name)
{
    QByteArray attributes = sdpUInt16(0x0001) + sdpSeq(serviceClass);
    if (channel > 0)
        attributes += sdpUInt16(0x0004)
                      + sdpSeq(sdpSeq(sdpUuid16(0x0100))
                               + sdpSeq(sdpUuid16(0x0003) + sdpUInt8(quint8(channel))));
    attributes += sdpUInt16(0x0100) + sdpText(name);
    return sdpSeq(attributes);
}

// The outer list with a two-byte length, as longer replies use.
QByteArray sdpLists(const QByteArray &records)
{
    return QByteArray::fromHex("36") + char(records.size() >> 8) + char(records.size() & 0xff)
           + records;
}

void testSdpChannel()
{
    const QByteArray iap2 = sdpUuid128("00000000decafadedecadeafdecacaff");
    const QByteArray serialPort = sdpUuid16(0x1101);

    // Issue #3: PT-P710BT with iAP2 on channel 1 and the serial port on 2.
    QList<SdpService> services = parseSdpAttributeLists(
        sdpLists(sdpRecord(iap2, 1, "iAP2") + sdpRecord(serialPort, 2, "SPP SERVER")));
    check(services.size() == 2, "SDP: both records are decoded");
    check(services.value(0).isIap2() && services.value(0).channel == 1,
          "SDP: the iAP2 record on channel 1 is recognised");
    check(services.value(1).isSerialPort() && services.value(1).name == QStringLiteral("SPP SERVER"),
          "SDP: the serial port record and its name are read");
    check(pickSerialChannel(services) == 2, "SDP: channel 2 is chosen past iAP2 on channel 1");

    // Older firmware: the serial port alone, on channel 1.
    services = parseSdpAttributeLists(sdpLists(sdpRecord(serialPort, 1, "SPP")));
    check(pickSerialChannel(services) == 1, "SDP: a lone serial port on channel 1 is chosen");

    // The Serial Port class spelled as a full 128-bit UUID, name NUL-terminated.
    services = parseSdpAttributeLists(sdpLists(
        sdpRecord(sdpUuid128("0000110100001000800000805f9b34fb"), 3,
                  QByteArray("Serial\0", 7))));
    check(services.size() == 1 && services.first().isSerialPort(),
          "SDP: a 128-bit Serial Port UUID counts as serial port");
    check(services.value(0).name == QStringLiteral("Serial"), "SDP: trailing NUL is dropped");
    check(pickSerialChannel(services) == 3, "SDP: its channel is chosen");

    // No Serial Port class at all: one RFCOMM service is taken, two are not guessed at.
    const QByteArray other = sdpUuid16(0x1234);
    services = parseSdpAttributeLists(sdpLists(sdpRecord(other, 4, "Printer")
                                               + sdpRecord(other, 0, "no RFCOMM")));
    check(pickSerialChannel(services) == 4, "SDP: the only RFCOMM service is taken");
    services = parseSdpAttributeLists(sdpLists(sdpRecord(other, 4, "A") + sdpRecord(other, 5, "B")));
    check(pickSerialChannel(services) == 0, "SDP: no guess between two unknown services");
    services = parseSdpAttributeLists(sdpLists(sdpRecord(iap2, 1, "iAP2")));
    check(pickSerialChannel(services) == 0, "SDP: iAP2 alone is never chosen");

    // Truncated reply: nothing, and no crash.
    const QByteArray full = sdpLists(sdpRecord(serialPort, 2, "SPP SERVER"));
    check(parseSdpAttributeLists(full.left(full.size() - 3)).isEmpty(),
          "SDP: a truncated reply is rejected");
    check(parseSdpAttributeLists(QByteArray()).isEmpty(), "SDP: an empty reply is rejected");

    // What the reporter read from channel 1, and what a status frame looks like.
    check(looksLikeIap2(QByteArray::fromHex("ff550200ee10ff550200ee10ff550200ee10ff550200ee10")),
          "iAP2 packets on the port are recognised");
    check(looksLikeIap2(QByteArray::fromHex("0200ee10ff550200ee10")),
          "iAP2 packets are recognised mid-packet too");
    QByteArray frame(StatusLength, '\0');
    frame[0] = char(0x80);
    frame[1] = 0x20;
    frame[2] = 'B';
    frame[10] = char(0xff);
    frame[11] = 0x55;
    check(!looksLikeIap2(frame), "a status frame is never taken for iAP2");
}

// A FIFO opened for writing blocks until someone reads — the same way an RFCOMM
// port blocks while the printer is switched off.
void testOpenTimeout(const QString &workDir)
{
    const QByteArray fifo = (workDir + QStringLiteral("/fifo")).toLocal8Bit();
    if (::mkfifo(fifo.constData(), 0600) != 0) {
        std::printf("skipped: cannot create a FIFO\n");
        return;
    }
    QElapsedTimer timer;
    timer.start();
    int error = 0;
    int fd = openWithTimeout(fifo, O_WRONLY, 300, &error);
    const qint64 took = timer.elapsed();
    check(fd < 0 && error == ETIMEDOUT, "a hanging open() is given up with ETIMEDOUT");
    checkNear(double(took), 300, 250, "it is given up after the timeout (ms)");
    if (fd >= 0)
        ::close(fd);

    // The interrupt is aimed at that one call: a second one right after works.
    const QByteArray file = (workDir + QStringLiteral("/plain")).toLocal8Bit();
    QFile plain(QString::fromLocal8Bit(file));
    check(plain.open(QIODevice::WriteOnly), "test file created");
    plain.close();
    timer.restart();
    fd = openWithTimeout(file, O_RDWR, 300, &error);
    check(fd >= 0 && timer.elapsed() < 100, "an open() that does not block returns at once");
    if (fd >= 0)
        ::close(fd);

    fd = openWithTimeout(QByteArray("/nonexistent/rfcomm0"), O_RDWR, 300, &error);
    check(fd < 0 && error == ENOENT, "other errors are passed through");
}

} // namespace

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    QTemporaryDir dir;
    testTapeTable();
    testAutoSizeFillsTape();
    testMultiLineShrinks();
    testFixedLength();
    testOverflowDetected();
    testPdfGeometry(dir.path());
    testGlyphDetection();
    testArtwork();
    testLogoAndQr(dir.path());
    testBlankLinesDoNotShiftText();
    testDataMatrix();
    testVerticalAlignment();
    testLineSizes();
    testTemplateFields();
    testTemplateRoundTrip(dir.path());
    testBatchPdf(dir.path());
    testStatusDecoding();
    testSdpChannel();
    testOpenTimeout(dir.path());

    std::printf("\n%s\n", failures == 0 ? "all checks passed"
                                        : qPrintable(QStringLiteral("%1 check(s) failed").arg(failures)));
    return failures == 0 ? 0 : 1;
}
