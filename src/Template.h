// Portable label templates.
//
// A template is a label design saved to a file: every layout setting, the
// artwork (pictures embedded, so the file stands on its own) and text or code
// content that may hold named fields such as {category}. Filling the fields
// from a record gives an ordinary Spec, which the engine lays out and renders
// exactly as it does for the preview — one record, one label.
//
// The file is JSON (and therefore also valid JSON5). It is versioned; readers
// refuse versions they do not know instead of guessing. The printer model and
// the number of copies are deliberately not part of it: they belong to the
// printer and to the print job, not to the design.
#pragma once

#include "Engine.h"

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

namespace ptouch {

constexpr int TemplateFormatVersion = 1;
constexpr const char *TemplateFormatName = "ptouch-studio-template";
constexpr const char *TemplateSuffix = "ptstemplate.json";

using Record = QMap<QString, QString>;

struct Template {
    QString name;
    Spec spec;        // text and code data may contain {fields}
    Record sample;    // values the designer previews with
};

// Serialisation. Pictures referenced by path are read and embedded on the way
// out. Returns an empty array and sets `error` on failure.
QByteArray templateToJson(const Template &tpl, QString *error = nullptr);
bool templateFromJson(const QByteArray &json, Template *tpl, QString *error = nullptr);

bool saveTemplateFile(const QString &path, const Template &tpl, QString *error = nullptr);
bool loadTemplateFile(const QString &path, Template *tpl, QString *error = nullptr);

// Field substitution.
//   {name}   is replaced by the record's value for `name`
//   {{ }}    give literal braces
// Names are letters, digits, '_', '-' and '.', starting with a letter or '_'.
// Anything else in braces is kept as written. Substitution is a single pass:
// a value that itself contains "{x}" is inserted literally, never expanded.
// A field missing from the record is an error; an empty value is fine.
// Line breaks in values become spaces, so a value can never add a line and
// shift which line gets which size.
QString substituteFields(const QString &text, const Record &record,
                         QStringList *missing = nullptr);

// Names used in the text and in every code, in order of first appearance.
QStringList templateFields(const Spec &spec);

// The Spec for one record. Returns false and lists missing fields in `error`.
bool fillTemplate(const Spec &spec, const Record &record, Spec *out, QString *error = nullptr);

// "key=value; key=value" as typed into the designer, and back.
Record parseRecordText(const QString &text);
QString formatRecordText(const Record &record);

// Default directory for template, artwork and export files. PTOUCH_STUDIO_HOME
// overrides it (a hosted instance points it at its data volume).
QString studioDataDir();

} // namespace ptouch
