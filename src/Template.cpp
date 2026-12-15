#include "Template.h"
#include "Graphics.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace ptouch {

namespace {

QString alignName(Align a)
{
    switch (a) {
    case Align::Left:  return QStringLiteral("left");
    case Align::Right: return QStringLiteral("right");
    default:           return QStringLiteral("center");
    }
}

Align alignFromName(const QString &s)
{
    if (s == QStringLiteral("left"))  return Align::Left;
    if (s == QStringLiteral("right")) return Align::Right;
    return Align::Center;
}

QString valignName(VAlign a)
{
    switch (a) {
    case VAlign::Top:    return QStringLiteral("top");
    case VAlign::Bottom: return QStringLiteral("bottom");
    default:             return QStringLiteral("center");
    }
}

VAlign valignFromName(const QString &s)
{
    if (s == QStringLiteral("top"))    return VAlign::Top;
    if (s == QStringLiteral("bottom")) return VAlign::Bottom;
    return VAlign::Center;
}

QString sideName(ArtSide s) { return s == ArtSide::Right ? QStringLiteral("right") : QStringLiteral("left"); }
ArtSide sideFromName(const QString &s) { return s == QStringLiteral("right") ? ArtSide::Right : ArtSide::Left; }

QString codeName(CodeType t)
{
    switch (t) {
    case CodeType::Qr:      return QStringLiteral("qr");
    case CodeType::Code128: return QStringLiteral("code128");
    case CodeType::DataMatrix: return QStringLiteral("datamatrix");
    default:                return QString();
    }
}

CodeType codeFromName(const QString &s)
{
    if (s == QStringLiteral("qr"))      return CodeType::Qr;
    if (s == QStringLiteral("code128")) return CodeType::Code128;
    if (s == QStringLiteral("datamatrix")) return CodeType::DataMatrix;
    return CodeType::None;
}

QString sha256Hex(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool isNameStart(QChar c) { return c.isLetter() || c == QLatin1Char('_'); }
bool isNameChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-')
           || c == QLatin1Char('.');
}

// Walks `text`, calling `field(name)` for every {name}; literal text and
// escaped braces go to `literal`.
template <typename Literal, typename Field>
void scanFields(const QString &text, Literal literal, Field field)
{
    const int n = text.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('{') && i + 1 < n && text.at(i + 1) == QLatin1Char('{')) {
            literal(QStringLiteral("{"));
            ++i;
            continue;
        }
        if (c == QLatin1Char('}') && i + 1 < n && text.at(i + 1) == QLatin1Char('}')) {
            literal(QStringLiteral("}"));
            ++i;
            continue;
        }
        if (c == QLatin1Char('{') && i + 1 < n && isNameStart(text.at(i + 1))) {
            int j = i + 1;
            while (j < n && isNameChar(text.at(j)))
                ++j;
            if (j < n && text.at(j) == QLatin1Char('}')) {
                field(text.mid(i + 1, j - i - 1));
                i = j;
                continue;
            }
        }
        literal(QString(c));
    }
}

QJsonObject artworkToJson(const Artwork &a, QString *error, bool *ok)
{
    QJsonObject o;
    o[QStringLiteral("side")] = sideName(a.side);
    o[QStringLiteral("size")] = qRound(std::clamp(a.scale, 0.1, 1.0) * 100);
    if (a.isPicture()) {
        QByteArray data = a.pictureData;
        QByteArray format = a.pictureFormat;
        QString fileName = QFileInfo(a.picturePath).fileName();
        if (data.isEmpty()) {
            QFile f(a.picturePath);
            if (!f.open(QIODevice::ReadOnly)) {
                *ok = fail(error, QStringLiteral("cannot read picture %1").arg(a.picturePath));
                return {};
            }
            data = f.readAll();
            format = pictureFormatFor(a.picturePath);
        }
        o[QStringLiteral("type")] = QStringLiteral("picture");
        if (!fileName.isEmpty())
            o[QStringLiteral("file")] = fileName;
        o[QStringLiteral("media_type")] = pictureMediaType(format);
        o[QStringLiteral("sha256")] = sha256Hex(data);
        o[QStringLiteral("data_base64")] = QString::fromLatin1(data.toBase64());
    } else {
        o[QStringLiteral("type")] = codeName(a.codeType);
        o[QStringLiteral("data")] = a.codeData;
    }
    return o;
}

bool artworkFromJson(const QJsonObject &o, Artwork *a, QString *error)
{
    const QString type = o.value(QStringLiteral("type")).toString();
    a->side = sideFromName(o.value(QStringLiteral("side")).toString());
    a->scale = std::clamp(o.value(QStringLiteral("size")).toDouble(100) / 100.0, 0.1, 1.0);
    if (type == QStringLiteral("picture")) {
        const QByteArray data = QByteArray::fromBase64(
            o.value(QStringLiteral("data_base64")).toString().toLatin1());
        if (data.isEmpty())
            return fail(error, QStringLiteral("picture without data"));
        const QString expected = o.value(QStringLiteral("sha256")).toString();
        if (!expected.isEmpty() && expected.compare(sha256Hex(data), Qt::CaseInsensitive) != 0)
            return fail(error, QStringLiteral("picture %1 is damaged (sha256 mismatch)")
                                   .arg(o.value(QStringLiteral("file")).toString()));
        a->pictureData = data;
        a->pictureFormat = pictureFormatForMediaType(o.value(QStringLiteral("media_type")).toString());
        a->picturePath = o.value(QStringLiteral("file")).toString();   // name only, for display
        return true;
    }
    const CodeType code = codeFromName(type);
    if (code == CodeType::None)
        return fail(error, QStringLiteral("unknown artwork type \"%1\"").arg(type));
    a->codeType = code;
    a->codeData = o.value(QStringLiteral("data")).toString();
    return true;
}

} // namespace

QByteArray templateToJson(const Template &tpl, QString *error)
{
    const Spec &s = tpl.spec;
    QJsonObject root;
    root[QStringLiteral("format")] = QString::fromLatin1(TemplateFormatName);
    root[QStringLiteral("version")] = TemplateFormatVersion;
    root[QStringLiteral("name")] = tpl.name;
    root[QStringLiteral("tape_mm")] = s.tapeMm;
    root[QStringLiteral("text")] = s.text;

    QJsonObject sample;
    for (auto it = tpl.sample.cbegin(); it != tpl.sample.cend(); ++it)
        sample[it.key()] = it.value();
    root[QStringLiteral("sample")] = sample;

    QJsonObject font;
    font[QStringLiteral("family")] = s.family;
    font[QStringLiteral("bold")] = s.bold;
    font[QStringLiteral("italic")] = s.italic;
    font[QStringLiteral("auto_size")] = s.autoSize;
    font[QStringLiteral("size_pt")] = s.sizePt;
    root[QStringLiteral("font")] = font;

    root[QStringLiteral("align")] = alignName(s.align);
    root[QStringLiteral("valign")] = valignName(s.valign);
    root[QStringLiteral("line_spacing")] = s.lineSpacing;
    QJsonArray sizes;
    for (double v : s.lineScales)
        sizes.append(qRound(v * 100));
    root[QStringLiteral("line_sizes")] = sizes;

    QJsonObject length;
    length[QStringLiteral("auto")] = s.autoLength;
    length[QStringLiteral("mm")] = s.lengthMm;
    root[QStringLiteral("length")] = length;
    root[QStringLiteral("margin_mm")] = s.marginMm;
    root[QStringLiteral("frame")] = s.frame;
    root[QStringLiteral("mirror")] = s.mirror;
    root[QStringLiteral("autocut")] = s.autocut;
    root[QStringLiteral("rotated")] = s.rotated;

    QJsonArray artwork;
    for (const Artwork &a : s.artworkItems()) {
        bool ok = true;
        const QJsonObject o = artworkToJson(a, error, &ok);
        if (!ok)
            return {};
        artwork.append(o);
    }
    root[QStringLiteral("artwork")] = artwork;
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool templateFromJson(const QByteArray &json, Template *tpl, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (doc.isNull() || !doc.isObject())
        return fail(error, QStringLiteral("not a template file: %1").arg(parseError.errorString()));
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("format")).toString() != QLatin1String(TemplateFormatName))
        return fail(error, QStringLiteral("not a P-touch Studio template"));
    const int version = root.value(QStringLiteral("version")).toInt(-1);
    if (version != TemplateFormatVersion)
        return fail(error, QStringLiteral("template version %1 is not supported (this build reads %2)")
                               .arg(version).arg(TemplateFormatVersion));

    Template t;
    Spec &s = t.spec;
    t.name = root.value(QStringLiteral("name")).toString();
    s.tapeMm = root.value(QStringLiteral("tape_mm")).toDouble(s.tapeMm);
    s.text = root.value(QStringLiteral("text")).toString(s.text);

    const QJsonObject sample = root.value(QStringLiteral("sample")).toObject();
    for (auto it = sample.begin(); it != sample.end(); ++it)
        t.sample.insert(it.key(), it.value().toVariant().toString());

    const QJsonObject font = root.value(QStringLiteral("font")).toObject();
    s.family = font.value(QStringLiteral("family")).toString(s.family);
    s.bold = font.value(QStringLiteral("bold")).toBool(s.bold);
    s.italic = font.value(QStringLiteral("italic")).toBool(s.italic);
    s.autoSize = font.value(QStringLiteral("auto_size")).toBool(s.autoSize);
    s.sizePt = font.value(QStringLiteral("size_pt")).toDouble(s.sizePt);

    s.align = alignFromName(root.value(QStringLiteral("align")).toString());
    s.valign = valignFromName(root.value(QStringLiteral("valign")).toString());
    s.lineSpacing = root.value(QStringLiteral("line_spacing")).toDouble(s.lineSpacing);
    for (const QJsonValue &v : root.value(QStringLiteral("line_sizes")).toArray())
        s.lineScales << std::clamp(v.toDouble(100) / 100.0, 0.05, 1.0);

    const QJsonObject length = root.value(QStringLiteral("length")).toObject();
    s.autoLength = length.value(QStringLiteral("auto")).toBool(s.autoLength);
    s.lengthMm = length.value(QStringLiteral("mm")).toDouble(s.lengthMm);
    s.marginMm = root.value(QStringLiteral("margin_mm")).toDouble(s.marginMm);
    s.frame = root.value(QStringLiteral("frame")).toBool(s.frame);
    s.mirror = root.value(QStringLiteral("mirror")).toBool(s.mirror);
    s.autocut = root.value(QStringLiteral("autocut")).toBool(s.autocut);
    s.rotated = root.value(QStringLiteral("rotated")).toBool(s.rotated);

    // Artwork keeps the file's order. The first element goes into the single
    // picture slot if it is a picture, the next into the code slot if it is a
    // full-size code — the slots the designer edits — and everything else into
    // extraArtwork. artworkItems() draws picture, code, extras, so the drawing
    // order is the file order either way.
    QList<Artwork> items;
    for (const QJsonValue &v : root.value(QStringLiteral("artwork")).toArray()) {
        Artwork a;
        if (!artworkFromJson(v.toObject(), &a, error))
            return false;
        items << a;
    }
    int next = 0;
    if (next < items.size() && items.at(next).isPicture()) {
        const Artwork &a = items.at(next++);
        s.picturePath = a.picturePath;
        s.pictureData = a.pictureData;
        s.pictureFormat = a.pictureFormat;
        s.pictureSide = a.side;
        s.pictureScale = a.scale;
    }
    if (next < items.size() && !items.at(next).isPicture() && qFuzzyCompare(items.at(next).scale, 1.0)) {
        const Artwork &a = items.at(next++);
        s.codeType = a.codeType;
        s.codeData = a.codeData;
        s.artworkSide = a.side;
    }
    s.extraArtwork = items.mid(next);

    *tpl = t;
    return true;
}

bool saveTemplateFile(const QString &path, const Template &tpl, QString *error)
{
    const QByteArray json = templateToJson(tpl, error);
    if (json.isEmpty())
        return false;
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return fail(error, QStringLiteral("cannot write %1").arg(path));
    f.write(json);
    if (!f.commit())
        return fail(error, QStringLiteral("cannot write %1").arg(path));
    return true;
}

bool loadTemplateFile(const QString &path, Template *tpl, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(error, QStringLiteral("cannot read %1").arg(path));
    return templateFromJson(f.readAll(), tpl, error);
}

QString substituteFields(const QString &text, const Record &record, QStringList *missing)
{
    QString out;
    scanFields(
        text,
        [&out](const QString &literal) { out += literal; },
        [&](const QString &name) {
            const auto it = record.constFind(name);
            if (it == record.constEnd()) {
                if (missing && !missing->contains(name))
                    *missing << name;
                out += QLatin1Char('{') + name + QLatin1Char('}');
                return;
            }
            QString value = it.value();
            value.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
            value.replace(QLatin1Char('\n'), QLatin1Char(' '));
            value.replace(QLatin1Char('\r'), QLatin1Char(' '));
            out += value;
        });
    return out;
}

QStringList templateFields(const Spec &spec)
{
    QStringList names;
    auto collect = [&names](const QString &text) {
        scanFields(text, [](const QString &) {}, [&names](const QString &name) {
            if (!names.contains(name))
                names << name;
        });
    };
    collect(spec.text);
    collect(spec.codeData);
    for (const Artwork &a : spec.extraArtwork)
        collect(a.codeData);
    return names;
}

bool fillTemplate(const Spec &spec, const Record &record, Spec *out, QString *error)
{
    QStringList missing;
    Spec s = spec;
    s.text = substituteFields(spec.text, record, &missing);
    s.codeData = substituteFields(spec.codeData, record, &missing);
    for (Artwork &a : s.extraArtwork)
        a.codeData = substituteFields(a.codeData, record, &missing);
    *out = s;
    if (!missing.isEmpty())
        return fail(error, QStringLiteral("missing field(s): %1").arg(missing.join(QStringLiteral(", "))));
    return true;
}

Record parseRecordText(const QString &text)
{
    Record r;
    for (const QString &part : text.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq <= 0)
            continue;
        r.insert(part.left(eq).trimmed(), part.mid(eq + 1).trimmed());
    }
    return r;
}

QString formatRecordText(const Record &record)
{
    QStringList parts;
    for (auto it = record.cbegin(); it != record.cend(); ++it)
        parts << it.key() + QLatin1Char('=') + it.value();
    return parts.join(QStringLiteral("; "));
}

QString studioDataDir()
{
    const QString env = qEnvironmentVariable("PTOUCH_STUDIO_HOME");
    if (!env.isEmpty())
        return env;
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

} // namespace ptouch
