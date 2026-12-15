#include "Cli.h"

#include "Config.h"
#include "Engine.h"
#include "Log.h"
#include "Printer.h"
#include "MainWindow.h"
#include "Provision.h"
#include "SetupHelper.h"
#include "Sdp.h"
#include "Status.h"
#include "Template.h"
#include "Version.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QApplication>
#include <QPixmap>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTextStream>
#include <QThread>

#include <iostream>
#include <unistd.h>

namespace ptouch {
namespace {

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &err()
{
    static QTextStream stream(stderr);
    return stream;
}

Align alignFromString(const QString &value)
{
    if (value.startsWith(QStringLiteral("l"), Qt::CaseInsensitive)) return Align::Left;
    if (value.startsWith(QStringLiteral("r"), Qt::CaseInsensitive)) return Align::Right;
    return Align::Center;
}

VAlign valignFromString(const QString &value)
{
    if (value.startsWith(QStringLiteral("t"), Qt::CaseInsensitive)) return VAlign::Top;
    if (value.startsWith(QStringLiteral("b"), Qt::CaseInsensitive)) return VAlign::Bottom;
    return VAlign::Center;
}

int cmdStatus(const QStringList &args)
{
    QCommandLineParser p;
    p.addOption({{QStringLiteral("j"), QStringLiteral("json")},
                 QStringLiteral("print as JSON")});
    p.addOption({{QStringLiteral("d"), QStringLiteral("device")},
                 QStringLiteral("RFCOMM port"), QStringLiteral("path")});
    p.addHelpOption();
    p.process(args);

    const Config cfg = Config::load();
    const QString device = p.isSet(QStringLiteral("device"))
                               ? p.value(QStringLiteral("device")) : cfg.device;
    const Status s = queryStatusRetry(device);

    if (p.isSet(QStringLiteral("json"))) {
        QJsonObject o;
        o[QStringLiteral("ok")] = s.ok;
        o[QStringLiteral("tape_mm")] = s.tapeMm;
        o[QStringLiteral("media_type")] = s.mediaType;
        o[QStringLiteral("phase")] = s.phase;
        o[QStringLiteral("status_type")] = s.statusType;
        if (!s.error.isEmpty())
            o[QStringLiteral("error")] = s.error;
        o[QStringLiteral("errors")] = QJsonArray::fromStringList(s.errors);
        out() << QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)) << Qt::endl;
        return s.ok ? 0 : 1;
    }

    if (!s.error.isEmpty()) {
        err() << QStringLiteral("Error: ") << s.error << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("Tape   : %1 mm").arg(s.tapeMm) << Qt::endl;
    out() << QStringLiteral("Media  : %1").arg(s.mediaType) << Qt::endl;
    out() << QStringLiteral("Status : %1")
                 .arg(s.ok ? QStringLiteral("ready")
                           : (s.errors.isEmpty() ? QStringLiteral("not ready")
                                                 : s.errors.join(QStringLiteral(", "))))
          << Qt::endl;
    return s.ok ? 0 : 1;
}

int cmdPrint(const QStringList &args)
{
    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral("Print a label"));
    p.addPositionalArgument(QStringLiteral("text"),
                            QStringLiteral("text; each argument becomes one line"),
                            QStringLiteral("[text …]"));
    p.addOption({{QStringLiteral("w"), QStringLiteral("width")},
                 QStringLiteral("tape width in mm (default: ask the printer)"),
                 QStringLiteral("mm")});
    p.addOption({{QStringLiteral("s"), QStringLiteral("size")},
                 QStringLiteral("font size in pt (default: fill the tape height)"),
                 QStringLiteral("pt")});
    p.addOption({{QStringLiteral("l"), QStringLiteral("length")},
                 QStringLiteral("fixed label length in mm"), QStringLiteral("mm")});
    p.addOption({{QStringLiteral("a"), QStringLiteral("align")},
                 QStringLiteral("left | center | right"), QStringLiteral("value"),
                 QStringLiteral("center")});
    p.addOption({QStringLiteral("image-size"),
                 QStringLiteral("picture height in % of the printable height (10-100)"),
                 QStringLiteral("percent"), QStringLiteral("100")});
    p.addOption({QStringLiteral("line-sizes"),
                 QStringLiteral("size of each line in %, e.g. \"100,50\"; later lines repeat the last"),
                 QStringLiteral("list")});
    p.addOption({QStringLiteral("valign"),
                 QStringLiteral("top | center | bottom"), QStringLiteral("value"),
                 QStringLiteral("center")});
    p.addOption({{QStringLiteral("m"), QStringLiteral("margin")},
                 QStringLiteral("side margin in mm"), QStringLiteral("mm"),
                 QStringLiteral("3")});
    p.addOption({{QStringLiteral("n"), QStringLiteral("copies")},
                 QStringLiteral("number of copies"), QStringLiteral("count"),
                 QStringLiteral("1")});
    p.addOption({{QStringLiteral("f"), QStringLiteral("font")},
                 QStringLiteral("font family"), QStringLiteral("name"),
                 QStringLiteral("DejaVu Sans")});
    p.addOption({QStringLiteral("plain"), QStringLiteral("do not print bold")});
    p.addOption({QStringLiteral("italic"), QStringLiteral("italic")});
    p.addOption({QStringLiteral("frame"), QStringLiteral("draw a frame around the label")});
    p.addOption({QStringLiteral("mirror"),
                 QStringLiteral("mirrored (tape read from behind)")});
    p.addOption({QStringLiteral("no-cut"), QStringLiteral("do not cut automatically")});
    p.addOption({QStringLiteral("image"), QStringLiteral("picture to place beside the text"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("qr"), QStringLiteral("QR code with this content"),
                 QStringLiteral("text")});
    p.addOption({QStringLiteral("barcode"), QStringLiteral("Code 128 barcode"),
                 QStringLiteral("text")});
    p.addOption({QStringLiteral("datamatrix"), QStringLiteral("Data Matrix code with this content"),
                 QStringLiteral("text")});
    p.addOption({QStringLiteral("artwork-right"),
                 QStringLiteral("put picture or code on the right instead of the left")});
    p.addOption({QStringLiteral("from-file"),
                 QStringLiteral("one label per line of this file; \"|\" splits lines "
                                "within a label"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("pdf"), QStringLiteral("write a PDF instead of printing"),
                 QStringLiteral("file")});
    p.addHelpOption();
    p.process(args);

    // The sub-command sits in args[0] and counts as the program name to the parser,
    // so the positional arguments are already just the lines of text.
    const QStringList text = p.positionalArguments();
    const bool hasArtwork = p.isSet(QStringLiteral("image")) || p.isSet(QStringLiteral("qr"))
                            || p.isSet(QStringLiteral("barcode"))
                            || p.isSet(QStringLiteral("datamatrix"));
    // A list file brings its own text, so none is required on the command line.
    if (text.isEmpty() && !hasArtwork && !p.isSet(QStringLiteral("from-file"))) {
        err() << QStringLiteral("No text given.") << Qt::endl;
        return 2;
    }

    const Config cfg = Config::load();
    Spec spec;
    spec.text = text.isEmpty() ? QString() : text.join(QLatin1Char('\n'));
    spec.family = p.value(QStringLiteral("font"));
    spec.bold = !p.isSet(QStringLiteral("plain"));
    spec.italic = p.isSet(QStringLiteral("italic"));
    spec.align = alignFromString(p.value(QStringLiteral("align")));
    spec.valign = valignFromString(p.value(QStringLiteral("valign")));
    spec.lineScales = parseLineScales(p.value(QStringLiteral("line-sizes")));
    spec.marginMm = p.value(QStringLiteral("margin")).toDouble();
    spec.copies = std::max(1, p.value(QStringLiteral("copies")).toInt());
    spec.frame = p.isSet(QStringLiteral("frame"));
    spec.mirror = p.isSet(QStringLiteral("mirror"));
    spec.autocut = !p.isSet(QStringLiteral("no-cut"));
    spec.model = cfg.model;

    spec.picturePath = p.value(QStringLiteral("image"));
    spec.pictureScale = p.value(QStringLiteral("image-size")).toDouble() / 100.0;
    if (p.isSet(QStringLiteral("qr"))) {
        spec.codeType = CodeType::Qr;
        spec.codeData = p.value(QStringLiteral("qr"));
    } else if (p.isSet(QStringLiteral("barcode"))) {
        spec.codeType = CodeType::Code128;
        spec.codeData = p.value(QStringLiteral("barcode"));
    } else if (p.isSet(QStringLiteral("datamatrix"))) {
        spec.codeType = CodeType::DataMatrix;
        spec.codeData = p.value(QStringLiteral("datamatrix"));
    }
    if (p.isSet(QStringLiteral("artwork-right")))
    {
        spec.artworkSide = Spec::Side::Right;
        spec.pictureSide = Spec::Side::Right;
    }

    if (p.isSet(QStringLiteral("size"))) {
        spec.autoSize = false;
        spec.sizePt = p.value(QStringLiteral("size")).toDouble();
    }
    if (p.isSet(QStringLiteral("length"))) {
        spec.autoLength = false;
        spec.lengthMm = p.value(QStringLiteral("length")).toDouble();
    }

    double width = 0;
    if (p.isSet(QStringLiteral("width"))) {
        width = p.value(QStringLiteral("width")).toDouble();
    } else {
        const Status s = queryStatusRetry(cfg.device, 2);
        if (s.tapeMm > 0) {
            width = s.tapeMm;
        } else {
            // Guessing here means printing on whatever is loaded — wrong size,
            // wasted tape. Better to stop and let the caller decide.
            err() << QStringLiteral("Cannot read the tape width: %1").arg(s.error) << Qt::endl;
            err() << QStringLiteral("Give it explicitly with -w if you know it.") << Qt::endl;
            return 1;
        }
    }
    if (!tapeFor(width)) {
        double nearest = 12.0;
        for (const Tape &t : tapes())
            if (qAbs(t.widthMm - width) < qAbs(nearest - width))
                nearest = t.widthMm;
        err() << QStringLiteral("%1 mm is unknown, using %2 mm").arg(width).arg(nearest)
              << Qt::endl;
        width = nearest;
    }
    spec.tapeMm = width;

    // A list file turns into one label per line — the same layout settings apply
    // to all of them, only the text changes.
    if (p.isSet(QStringLiteral("from-file"))) {
        const QString path = p.value(QStringLiteral("from-file"));
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            err() << QStringLiteral("cannot read %1").arg(path) << Qt::endl;
            return 1;
        }
        QStringList labels;
        QTextStream in(&file);
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (!line.isEmpty() && !line.startsWith(QLatin1Char('#')))
                labels << line;
        }
        if (labels.isEmpty()) {
            err() << QStringLiteral("%1 holds no labels").arg(path) << Qt::endl;
            return 1;
        }

        out() << QStringLiteral("Printing %1 labels …").arg(labels.size()) << Qt::endl;
        int failed = 0;
        for (int i = 0; i < labels.size(); ++i) {
            Spec one = spec;
            one.text = QString(labels.at(i)).replace(QLatin1Char('|'), QLatin1Char('\n'));
            const Layout l = computeLayout(one);
            const PrintResult r = printAndWait(one, l, cfg.printer);
            out() << QStringLiteral("  %1/%2  %3%4")
                         .arg(i + 1).arg(labels.size())
                         .arg(labels.at(i).left(30),
                              r.ok ? QString() : QStringLiteral("  — %1").arg(r.message))
                  << Qt::endl;
            if (!r.ok)
                ++failed;
        }
        return failed == 0 ? 0 : 1;
    }

    const Layout layout = computeLayout(spec);
    for (const QString &w : layout.warnings)
        err() << QStringLiteral("Note: ") << w << Qt::endl;

    if (p.isSet(QStringLiteral("pdf"))) {
        const QString path = p.value(QStringLiteral("pdf"));
        writePdf(path, spec, layout);
        out() << QStringLiteral("%1: %2 × %3 mm, font %4 pt")
                     .arg(path)
                     .arg(layout.lengthPt / PtPerMm, 0, 'f', 0)
                     .arg(width, 0, 'g', 3)
                     .arg(layout.sizePt, 0, 'f', 1) << Qt::endl;
        return 0;
    }

    const PrintResult r = printAndWait(spec, layout, cfg.printer);
    if (!r.ok) {
        err() << r.message << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("%1 — %2 × %3 mm, font %4 pt")
                 .arg(r.message)
                 .arg(layout.lengthPt / PtPerMm, 0, 'f', 0)
                 .arg(width, 0, 'g', 3)
                 .arg(layout.sizePt, 0, 'f', 1) << Qt::endl;
    return 0;
}

// Records for `render`: a JSON array of objects. Numbers and booleans are
// turned into text; nested values are refused.
bool readRecords(const QString &path, QList<Record> *records, QString *error)
{
    QFile file;
    if (path == QStringLiteral("-")) {
        if (!file.open(stdin, QIODevice::ReadOnly)) {
            *error = QStringLiteral("cannot read standard input");
            return false;
        }
    } else {
        file.setFileName(path);
        if (!file.open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("cannot read %1").arg(path);
            return false;
        }
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (!doc.isArray()) {
        *error = QStringLiteral("%1: expected a JSON array of objects (%2)")
                     .arg(path, parseError.errorString());
        return false;
    }
    const QJsonArray array = doc.array();
    for (int i = 0; i < array.size(); ++i) {
        if (!array.at(i).isObject()) {
            *error = QStringLiteral("record %1 is not an object").arg(i + 1);
            return false;
        }
        Record r;
        const QJsonObject o = array.at(i).toObject();
        for (auto it = o.begin(); it != o.end(); ++it) {
            const QJsonValue v = it.value();
            if (v.isArray() || v.isObject()) {
                *error = QStringLiteral("record %1, field %2: nested values are not supported")
                             .arg(i + 1).arg(it.key());
                return false;
            }
            r.insert(it.key(), v.isNull() ? QString() : v.toVariant().toString());
        }
        *records << r;
    }
    return true;
}

// Fills a template once per record and renders, exports or prints every
// label. All records are checked before anything is written or printed, so a
// typo in record 40 does not leave 39 labels behind.
int cmdRender(const QStringList &args)
{
    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral("Render or print labels from a template"));
    p.addOption({{QStringLiteral("t"), QStringLiteral("template")},
                 QStringLiteral("template file"), QStringLiteral("file")});
    p.addOption({{QStringLiteral("r"), QStringLiteral("records")},
                 QStringLiteral("JSON array of records, one label each (\"-\" = stdin)"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("record"),
                 QStringLiteral("one record as key=value; key=value (repeatable)"),
                 QStringLiteral("fields")});
    p.addOption({QStringLiteral("pdf"),
                 QStringLiteral("write all labels into one PDF, a page per label"),
                 QStringLiteral("file")});
    p.addOption({QStringLiteral("png-dir"),
                 QStringLiteral("write one greyscale PNG per label (as the printer sees it)"),
                 QStringLiteral("dir")});
    p.addOption({QStringLiteral("dpi"), QStringLiteral("PNG resolution (default 180)"),
                 QStringLiteral("dpi"), QStringLiteral("180")});
    p.addOption({QStringLiteral("model"),
                 QStringLiteral("printer model, e.g. PT-D610BT (default: configured printer)"),
                 QStringLiteral("name")});
    p.addOption({QStringLiteral("print"), QStringLiteral("print every label")});
    p.addOption({QStringLiteral("skip-tape-check"),
                 QStringLiteral("print even if the loaded tape cannot be read")});
    p.addOption({QStringLiteral("copies"), QStringLiteral("copies of each label when printing"),
                 QStringLiteral("n"), QStringLiteral("1")});
    p.addOption({QStringLiteral("json"), QStringLiteral("report as JSON")});
    p.addHelpOption();
    p.process(args);

    if (!p.isSet(QStringLiteral("template"))) {
        err() << QStringLiteral("No template given (--template).") << Qt::endl;
        return 2;
    }
    if (!p.isSet(QStringLiteral("pdf")) && !p.isSet(QStringLiteral("png-dir"))
        && !p.isSet(QStringLiteral("print"))) {
        err() << QStringLiteral("Nothing to do: give --pdf, --png-dir or --print.") << Qt::endl;
        return 2;
    }

    Template tpl;
    QString error;
    if (!loadTemplateFile(p.value(QStringLiteral("template")), &tpl, &error)) {
        err() << error << Qt::endl;
        return 1;
    }

    QList<Record> records;
    if (p.isSet(QStringLiteral("records")) && !readRecords(p.value(QStringLiteral("records")),
                                                           &records, &error)) {
        err() << error << Qt::endl;
        return 1;
    }
    for (const QString &r : p.values(QStringLiteral("record")))
        records << parseRecordText(r);
    const bool recordsGiven = p.isSet(QStringLiteral("records")) || p.isSet(QStringLiteral("record"));
    if (recordsGiven && records.isEmpty()) {
        // An empty batch must not quietly turn into the sample label.
        err() << QStringLiteral("No records given — nothing rendered.") << Qt::endl;
        return 1;
    }
    if (records.isEmpty())
        records << tpl.sample;   // no records asked for: the template's own sample

    const Config cfg = Config::load();
    Spec base = tpl.spec;
    base.model = p.isSet(QStringLiteral("model")) ? p.value(QStringLiteral("model")) : cfg.model;
    base.copies = std::max(1, p.value(QStringLiteral("copies")).toInt());

    QList<Spec> specs;
    QList<Layout> layouts;
    QStringList problems;
    for (int i = 0; i < records.size(); ++i) {
        Spec s;
        if (!fillTemplate(base, records.at(i), &s, &error))
            problems << QStringLiteral("record %1: %2").arg(i + 1).arg(error);
        specs << s;
        layouts << computeLayout(s);
        // A logo that cannot be decoded or a code that cannot be encoded would
        // otherwise leave a label without it — treat it like a missing field.
        if (!layouts.last().artworkError.isEmpty())
            problems << QStringLiteral("record %1: %2").arg(i + 1).arg(layouts.last().artworkError);
        if (layouts.last().overflow)
            problems << QStringLiteral("record %1: %2").arg(i + 1)
                            .arg(layouts.last().warnings.join(QStringLiteral("; ")));
    }
    if (!problems.isEmpty()) {
        for (const QString &problem : problems)
            err() << problem << Qt::endl;
        err() << QStringLiteral("Nothing rendered.") << Qt::endl;
        return 1;
    }

    // The template fixes the tape width. Printing on other tape wastes it and
    // gives a wrongly sized label, so check what is loaded before anything goes
    // out. A mismatch always stops; an unreadable status stops unless the
    // caller explicitly accepts that risk.
    if (p.isSet(QStringLiteral("print"))) {
        const Status s = queryStatusRetry(cfg.device, 2);
        if (s.tapeMm > 0 && !qFuzzyCompare(double(s.tapeMm), base.tapeMm)) {
            err() << QStringLiteral("The template is for %1 mm tape, but %2 mm is loaded. "
                                    "Nothing printed.")
                         .arg(base.tapeMm, 0, 'g', 3).arg(s.tapeMm) << Qt::endl;
            return 1;
        }
        if (s.tapeMm <= 0 && !p.isSet(QStringLiteral("skip-tape-check"))) {
            err() << QStringLiteral("Cannot read the loaded tape (%1). Nothing printed; "
                                    "--skip-tape-check prints anyway.").arg(s.error) << Qt::endl;
            return 1;
        }
    }

    if (p.isSet(QStringLiteral("pdf"))
        && !writePdfPages(p.value(QStringLiteral("pdf")), specs, layouts)) {
        err() << QStringLiteral("cannot write %1").arg(p.value(QStringLiteral("pdf"))) << Qt::endl;
        return 1;
    }
    QStringList pngs;
    if (p.isSet(QStringLiteral("png-dir"))) {
        const QDir dir(p.value(QStringLiteral("png-dir")));
        if (!QDir().mkpath(dir.path())) {
            err() << QStringLiteral("cannot create %1").arg(dir.path()) << Qt::endl;
            return 1;
        }
        const int dpi = std::clamp(p.value(QStringLiteral("dpi")).toInt(), 72, 1200);
        const int width = QString::number(specs.size()).size();
        for (int i = 0; i < specs.size(); ++i) {
            const QString file = dir.filePath(
                QStringLiteral("label-%1.png").arg(i + 1, width, 10, QLatin1Char('0')));
            if (!renderToImage(specs.at(i), layouts.at(i), dpi).save(file)) {
                err() << QStringLiteral("cannot write %1").arg(file) << Qt::endl;
                return 1;
            }
            pngs << file;
        }
    }

    int failed = 0;
    QJsonArray report;
    for (int i = 0; i < specs.size(); ++i) {
        QJsonObject o;
        o[QStringLiteral("index")] = i + 1;
        o[QStringLiteral("length_mm")] = qRound(layouts.at(i).lengthPt / PtPerMm * 10) / 10.0;
        o[QStringLiteral("tape_mm")] = specs.at(i).tapeMm;
        o[QStringLiteral("font_pt")] = qRound(layouts.at(i).sizePt * 10) / 10.0;
        if (i < pngs.size())
            o[QStringLiteral("png")] = pngs.at(i);
        QJsonArray warnings;
        for (const QString &w : layouts.at(i).warnings)
            warnings.append(w);
        o[QStringLiteral("warnings")] = warnings;
        if (p.isSet(QStringLiteral("print"))) {
            const PrintResult r = printAndWait(specs.at(i), layouts.at(i), cfg.printer);
            o[QStringLiteral("printed")] = r.ok;
            o[QStringLiteral("message")] = r.message;
            if (!r.ok)
                ++failed;
        }
        report.append(o);
        if (!p.isSet(QStringLiteral("json")))
            out() << QStringLiteral("%1/%2  %3 × %4 mm, font %5 pt%6")
                         .arg(i + 1).arg(specs.size())
                         .arg(layouts.at(i).lengthPt / PtPerMm, 0, 'f', 0)
                         .arg(specs.at(i).tapeMm, 0, 'g', 3)
                         .arg(layouts.at(i).sizePt, 0, 'f', 1)
                         .arg(o.contains(QStringLiteral("message"))
                                  ? QStringLiteral("  ") + o[QStringLiteral("message")].toString()
                                  : QString())
                  << Qt::endl;
    }
    if (p.isSet(QStringLiteral("json"))) {
        QJsonObject root;
        root[QStringLiteral("template")] = tpl.name;
        root[QStringLiteral("labels")] = report;
        if (p.isSet(QStringLiteral("pdf")))
            root[QStringLiteral("pdf")] = p.value(QStringLiteral("pdf"));
        out() << QJsonDocument(root).toJson(QJsonDocument::Indented);
    }
    return failed == 0 ? 0 : 1;
}

// "auto" (or nothing) → 0, which makes the system step ask the printer.
bool parseChannel(const QString &value, int *channel)
{
    const QString v = value.trimmed();
    if (v.isEmpty() || v.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0) {
        *channel = 0;
        return true;
    }
    bool ok = false;
    const int n = v.toInt(&ok);
    if (!ok || n < 1 || n > MaxRfcommChannel) {
        err() << QStringLiteral("--channel: expected 1-%1 or \"auto\", got \"%2\"")
                     .arg(MaxRfcommChannel).arg(v) << Qt::endl;
        return false;
    }
    *channel = n;
    return true;
}

int cmdCheck()
{
    const SetupState s = checkSetup();
    const auto mark = [](bool ok) { return ok ? QStringLiteral("✓") : QStringLiteral("✗"); };
    out() << mark(s.dependenciesOk()) << QStringLiteral(" system tools") << Qt::endl;
    out() << mark(s.paired) << QStringLiteral(" printer paired %1").arg(s.mac) << Qt::endl;
    out() << mark(s.rfcommActive) << QStringLiteral(" RFCOMM service")
          << (s.channel > 0 ? QStringLiteral(" (channel %1)").arg(s.channel) : QString())
          << Qt::endl;
    out() << mark(s.deviceAccessible) << QStringLiteral(" access to %1").arg(s.device)
          << Qt::endl;
    out() << mark(s.cupsBackend) << QStringLiteral(" CUPS backend") << Qt::endl;
    out() << mark(s.queuePresent) << QStringLiteral(" print queue %1").arg(s.queue)
          << Qt::endl;
    const QStringList todo = s.missingSteps();
    if (!todo.isEmpty()) {
        out() << Qt::endl << QStringLiteral("Still to do:") << Qt::endl;
        for (const QString &t : todo)
            out() << QStringLiteral("  · ") << t << Qt::endl;
    }
    return s.ready() ? 0 : 1;
}

// What the printer announces over SDP, and which channel the setup would take.
// The way to find the right value for "setup --channel" by hand.
int cmdChannels(const QStringList &args)
{
    const Config cfg = Config::load();
    QString mac = args.value(1);
    if (mac.isEmpty())
        mac = cfg.mac.isEmpty() ? systemConfValue(QStringLiteral("PTOUCH_MAC")) : cfg.mac;
    if (mac.isEmpty()) {
        err() << QStringLiteral("No printer configured — give its Bluetooth address "
                                "(see \"ptouch-studio scan\").") << Qt::endl;
        return 2;
    }

    QString error;
    const QList<SdpService> services = queryRfcommServices(mac, &error);
    if (services.isEmpty()) {
        err() << error << Qt::endl;
        return 1;
    }
    for (const SdpService &s : services)
        out() << s.describe() << Qt::endl;

    const int pick = pickSerialChannel(services);
    const int configured = systemConfValue(QStringLiteral("PTOUCH_MAC"))
                                       .compare(mac, Qt::CaseInsensitive) == 0
                                   ? systemConfValue(QStringLiteral("PTOUCH_CHANNEL")).toInt()
                                   : 0;
    out() << Qt::endl;
    if (pick > 0)
        out() << QStringLiteral("Serial port: channel %1").arg(pick) << Qt::endl;
    else
        out() << QStringLiteral("No serial port service recognised — try the channels above "
                                "with \"ptouch-studio setup --channel N\".") << Qt::endl;
    if (configured > 0) {
        out() << QStringLiteral("Configured:  channel %1").arg(configured) << Qt::endl;
        if (pick > 0 && pick != configured) {
            out() << QStringLiteral("The port is bound to the wrong channel. Run "
                                    "\"ptouch-studio setup\" again to fix it.") << Qt::endl;
            return 1;
        }
    }
    return 0;
}

int cmdReset(const QStringList &args)
{
    const Config cfg = Config::load();
    const QString device = args.value(1, cfg.device);
    QString error;
    if (!resetPrinter(device, &error)) {
        err() << QStringLiteral("Reset failed: ") << error << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("Reset sent to %1.").arg(device) << Qt::endl;

    const Status s = queryStatusRetry(device, 2);
    if (s.reportsError()) {
        out() << QStringLiteral("The printer still reports: %1")
                     .arg(s.errors.isEmpty() ? QStringLiteral("an error")
                                             : s.errors.join(QStringLiteral(", "))) << Qt::endl;
        out() << QStringLiteral("Switch the printer off and on again — a P-touch holds "
                                "its error state until it loses power. ESC @ only clears "
                                "the data buffer.") << Qt::endl;
    }
    else if (s.error.isEmpty())
        out() << QStringLiteral("Now reporting ready, %1 mm tape.").arg(s.tapeMm) << Qt::endl;
    return 0;
}

int cmdScan()
{
    // USB first — it is instant, while a Bluetooth scan takes twelve seconds.
    const QList<UsbPrinter> usb = scanUsbPrinters();
    for (const UsbPrinter &p : usb) {
        out() << QStringLiteral("USB        %1  %2").arg(p.model, p.devicePath) << Qt::endl;
        out() << QStringLiteral("           %1").arg(p.uri) << Qt::endl;
    }

    out() << QStringLiteral("Bluetooth  searching (12 s) …") << Qt::endl;
    const QList<Device> devices = scanForPrinters(12);
    for (const Device &d : devices)
        out() << QStringLiteral("Bluetooth  %1  %2").arg(d.mac, d.name) << Qt::endl;

    if (devices.isEmpty() && usb.isEmpty()) {
        err() << QStringLiteral("No P-touch found.") << Qt::endl;
        return 1;
    }
    return 0;
}

int cmdSetup(const QStringList &args)
{
    QCommandLineParser p;
    p.addOption({QStringLiteral("mac"), QStringLiteral("Bluetooth address"),
                 QStringLiteral("address")});
    p.addOption({QStringLiteral("queue"), QStringLiteral("name of the print queue"),
                 QStringLiteral("name"), QString::fromLatin1(DefaultQueue)});
    p.addOption({QStringLiteral("bluetooth"),
                 QStringLiteral("use Bluetooth even if a USB printer is present")});
    p.addOption({QStringLiteral("channel"),
                 QStringLiteral("RFCOMM channel of the printer (1-30), or \"auto\" to ask "
                                "the printer"),
                 QStringLiteral("n"), QStringLiteral("auto")});
    p.addHelpOption();
    p.process(args);

    int channel = 0;
    if (!parseChannel(p.value(QStringLiteral("channel")), &channel))
        return 2;

    Config cfg = Config::load();
    QString mac = p.value(QStringLiteral("mac"));
    QString model = cfg.model;

    // A printer on USB is the simpler and faster path — no pairing, no RFCOMM
    // service, no custom backend. Prefer it when one is plugged in.
    if (mac.isEmpty() && !p.isSet(QStringLiteral("bluetooth"))) {
        const QList<UsbPrinter> usb = scanUsbPrinters();
        if (!usb.isEmpty()) {
            const UsbPrinter &printer = usb.first();
            out() << QStringLiteral("Found on USB: %1").arg(printer.model) << Qt::endl;

            const QString queue = p.value(QStringLiteral("queue"));
            QStringList command = systemSetupCommandUsb(printer.uri, printer.model, queue,
                                                        qEnvironmentVariable("USER"));
            out() << QStringLiteral("System setup (needs administrator rights) …") << Qt::endl;
            QProcess process;
            process.setProcessChannelMode(QProcess::ForwardedChannels);
            if (::geteuid() == 0) {
                const QString program = command.takeFirst();
                process.start(program, command);
            } else {
                process.start(QStringLiteral("sudo"), command);
            }
            process.waitForFinished(300000);
            if (process.exitCode() != 0)
                return process.exitCode();

            cfg.printer = queue;
            cfg.model = printer.model;
            cfg.device = printer.devicePath;
            cfg.save();
            out() << QStringLiteral("Configuration saved: %1").arg(Config::configFilePath())
                  << Qt::endl;
            return cmdCheck();
        }
    }

    if (mac.isEmpty() && !cfg.mac.isEmpty())
        mac = cfg.mac;
    if (mac.isEmpty()) {
        out() << QStringLiteral("Searching for printers (12 s) …") << Qt::endl;
        const QList<Device> devices = scanForPrinters(12);
        if (devices.isEmpty()) {
            err() << QStringLiteral("No P-touch found. Switch the printer on.") << Qt::endl;
            return 1;
        }
        for (int i = 0; i < devices.size(); ++i)
            out() << QStringLiteral("  %1) %2  %3").arg(i + 1).arg(devices.at(i).mac,
                                                                  devices.at(i).name)
                  << Qt::endl;
        int choice = 1;
        if (devices.size() > 1) {
            out() << QStringLiteral("Pick one [1-%1]: ").arg(devices.size());
            out().flush();
            std::string line;
            std::getline(std::cin, line);
            choice = QString::fromStdString(line).trimmed().toInt();
            if (choice < 1 || choice > devices.size())
                choice = 1;
        }
        mac = devices.at(choice - 1).mac;
        model = devices.at(choice - 1).model;
        out() << QStringLiteral("-> %1 (%2)").arg(mac, model) << Qt::endl;
    }

    const SetupState before = checkSetup();
    if (!before.paired) {
        out() << QStringLiteral("Pairing …") << Qt::endl;
        QString log;
        if (!pairDevice(mac, &log)) {
            err() << log << Qt::endl << QStringLiteral("Pairing failed.") << Qt::endl;
            return 1;
        }
    }

    if (setupHelperEnabled()) {
        // The host binds the port on its adapter and creates its own queue.
        out() << QStringLiteral("Setting up the port and the print queue on the host …") << Qt::endl;
        const QJsonObject r = setupHelperRequest(
            {{QStringLiteral("op"), QStringLiteral("setup")}, {QStringLiteral("mac"), mac},
             {QStringLiteral("channel"), channel}}, 180000);
        for (const QJsonValue &step : r.value(QStringLiteral("steps")).toArray())
            out() << QStringLiteral("  ") << step.toString() << Qt::endl;
        if (!r.value(QStringLiteral("ok")).toBool()) {
            err() << r.value(QStringLiteral("error")).toString() << Qt::endl;
            return 1;
        }
        cfg.printer = r.value(QStringLiteral("queue")).toString();
        cfg.device = r.value(QStringLiteral("device")).toString();
        cfg.mac = mac;
        cfg.model = model;
        cfg.save();
        out() << QStringLiteral("Configuration saved: %1").arg(Config::configFilePath()) << Qt::endl;
        return cmdCheck();
    }

    const QString queue = p.value(QStringLiteral("queue"));
    QStringList command = systemSetupCommand(mac, model, queue,
                                             qEnvironmentVariable("USER"), channel);
    out() << QStringLiteral("System setup (needs administrator rights) …") << Qt::endl;

    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    if (::geteuid() == 0) {
        const QString program = command.takeFirst();
        process.start(program, command);
    } else {
        process.start(QStringLiteral("sudo"), command);
    }
    process.waitForFinished(300000);
    if (process.exitCode() != 0)
        return process.exitCode();

    cfg.printer = queue;
    cfg.mac = mac;
    cfg.model = model;
    cfg.save();
    out() << QStringLiteral("Configuration saved: %1").arg(Config::configFilePath())
          << Qt::endl;
    return cmdCheck();
}

// Undocumented helper: produces the screenshots used in the README and in the
// AppStream metadata, so they can be regenerated instead of being taken by hand.
int cmdScreenshot(const QStringList &args)
{
    const QString target = args.value(1, QStringLiteral("screenshot.png"));

    MainWindow window;
    window.resize(1040, 660);
    window.demoContent();
    window.show();
    QApplication::processEvents();
    QApplication::processEvents();

    const QPixmap shot = window.grab();
    if (!shot.save(target)) {
        err() << QStringLiteral("could not write %1").arg(target) << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("%1 (%2×%3)").arg(target).arg(shot.width()).arg(shot.height())
          << Qt::endl;
    return 0;
}

int cmdSetupSystem(const QStringList &args)
{
    QCommandLineParser p;
    p.addOption({QStringLiteral("mac"), QStringLiteral("address"), QStringLiteral("mac")});
    p.addOption({QStringLiteral("usb"), QStringLiteral("USB device URI"),
                 QStringLiteral("uri")});
    p.addOption({QStringLiteral("model"), QStringLiteral("model"), QStringLiteral("model"),
                 QString()});
    p.addOption({QStringLiteral("queue"), QStringLiteral("print queue"),
                 QStringLiteral("name"), QString::fromLatin1(DefaultQueue)});
    p.addOption({QStringLiteral("index"), QStringLiteral("RFCOMM index"),
                 QStringLiteral("n"), QStringLiteral("0")});
    p.addOption({QStringLiteral("channel"),
                 QStringLiteral("RFCOMM channel (1-30), or \"auto\" to ask the printer"),
                 QStringLiteral("n"), QStringLiteral("auto")});
    p.addOption({QStringLiteral("owner"), QStringLiteral("user allowed to use the port"),
                 QStringLiteral("name"), QString()});
    p.addHelpOption();
    p.process(args);

    const auto log = [](const QString &line) { out() << line << Qt::endl; out().flush(); };

    if (!p.value(QStringLiteral("usb")).isEmpty()) {
        return installSystemUsb(p.value(QStringLiteral("usb")),
                                p.value(QStringLiteral("model")),
                                p.value(QStringLiteral("queue")),
                                p.value(QStringLiteral("owner")), log);
    }
    if (p.value(QStringLiteral("mac")).isEmpty()) {
        err() << QStringLiteral("give either --mac or --usb") << Qt::endl;
        return 2;
    }
    int channel = 0;
    if (!parseChannel(p.value(QStringLiteral("channel")), &channel))
        return 2;
    return installSystem(p.value(QStringLiteral("mac")), p.value(QStringLiteral("model")),
                         p.value(QStringLiteral("queue")),
                         p.value(QStringLiteral("index")).toInt(),
                         channel,
                         p.value(QStringLiteral("owner")), log);
}

int cmdDiagnostics(const QStringList &args)
{
    // "ptouch-studio diagnostics"            → print to stdout
    // "ptouch-studio diagnostics report.txt" → write to that file
    // "ptouch-studio diagnostics --out FILE" → ditto
    QString target;
    for (int i = 1; i < args.size(); ++i) {
        const QString &a = args.at(i);
        if (a == QStringLiteral("--out") || a == QStringLiteral("-o"))
            target = args.value(++i);
        else if (!a.startsWith(QLatin1Char('-')))
            target = a;
    }

    const QString report = log::collectDiagnostics();

    if (target.isEmpty()) {
        out() << report;
        return 0;
    }
    QFile f(target);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        err() << QStringLiteral("cannot write %1: %2").arg(target, f.errorString()) << Qt::endl;
        return 1;
    }
    f.write(report.toUtf8());
    err() << QStringLiteral("diagnostics written to %1").arg(target) << Qt::endl;
    return 0;
}

} // namespace

QString usage()
{
    return QStringLiteral(
        "%1 %2 — labels for Brother P-touch tape cassettes\n"
        "\n"
        "Usage:\n"
        "  ptouch-studio                     start the interface\n"
        "  ptouch-studio print \"text\" …      print a label\n"
        "  ptouch-studio render -t file …    labels from a template, one per record\n"
        "  ptouch-studio status [--json]     loaded tape and readiness\n"
        "  ptouch-studio scan                look for P-touch devices\n"
        "  ptouch-studio reset               clear a pending error state\n"
        "  ptouch-studio setup               set up the printer\n"
        "      [--channel N|auto]            RFCOMM channel; auto asks the printer\n"
        "  ptouch-studio check               check the setup\n"
        "  ptouch-studio channels [address]  list the printer's Bluetooth services\n"
        "  ptouch-studio diagnostics [file]  collect a full report for bug reports\n"
        "\n"
        "\"ptouch-studio print --help\" lists the layout options.\n")
        .arg(QStringLiteral(PTOUCH_APP_NAME), QStringLiteral(PTOUCH_VERSION));
}

int runCli(const QStringList &arguments)
{
    const QString command = arguments.value(1);

    if (command == QStringLiteral("status"))       return cmdStatus(arguments.mid(1));
    if (command == QStringLiteral("print"))        return cmdPrint(arguments.mid(1));
    if (command == QStringLiteral("render"))       return cmdRender(arguments.mid(1));
    if (command == QStringLiteral("check"))        return cmdCheck();
    if (command == QStringLiteral("channels"))     return cmdChannels(arguments.mid(1));
    if (command == QStringLiteral("scan"))         return cmdScan();
    if (command == QStringLiteral("reset"))        return cmdReset(arguments.mid(1));
    if (command == QStringLiteral("setup"))        return cmdSetup(arguments.mid(1));
    if (command == QStringLiteral("setup-system")) return cmdSetupSystem(arguments.mid(1));
    if (command == QStringLiteral("diagnostics"))  return cmdDiagnostics(arguments.mid(1));
    if (command == QStringLiteral("screenshot"))   return cmdScreenshot(arguments.mid(1));

    out() << usage();
    return command.isEmpty() || command == QStringLiteral("--help")
           || command == QStringLiteral("-h") ? 0 : 2;
}

} // namespace ptouch
