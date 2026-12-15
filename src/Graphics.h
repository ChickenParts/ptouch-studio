// Everything that goes on a label besides text: imported pictures, barcodes and
// QR codes. All of them end up as a monochrome QImage that the renderer places
// beside the text, scaled to the printable tape height.
#pragma once

#include <QImage>
#include <QString>

namespace ptouch {

enum class CodeType {
    None,
    Code128,   // drawn here, no library needed
    Qr,        // needs libqrencode at build time
    DataMatrix,  // square ECC 200; needs libdmtx at build time
};

// Quiet zone, in modules, that renderCode() puts around a QR code.
constexpr int QrQuietModules = 4;
// Blank the layout leaves around a printed QR code, in modules; see fitCodeToDots().
constexpr int QrMinQuietModules = 3;
// The same for Data Matrix: the standard asks for one module; two is kept.
constexpr int DataMatrixQuietModules = 2;
constexpr int DataMatrixMinQuietModules = 2;

// QR and Data Matrix: square codes that are sized in whole printer dots.
inline bool isMatrixCode(CodeType t) { return t == CodeType::Qr || t == CodeType::DataMatrix; }
// Quiet zone renderCode() draws around a matrix code, and the least the
// layout keeps, in modules.
inline int codeQuietModules(CodeType t) { return t == CodeType::Qr ? QrQuietModules : DataMatrixQuietModules; }
inline int codeMinQuietModules(CodeType t) { return t == CodeType::Qr ? QrMinQuietModules : DataMatrixMinQuietModules; }

// Whether this build can produce QR codes, and Data Matrix codes.
bool qrAvailable();
bool dataMatrixAvailable();

// Renders `data` as a barcode image, black on white, one pixel per module.
// Scaling to the label happens later, so the result stays crisp at any size.
// Returns a null image if the data cannot be encoded.
QImage renderCode(CodeType type, const QString &data, QString *error = nullptr);

// Loads a picture and reduces it to black and white. Photographs rarely work on
// a two-colour tape; line art, logos and pictograms do.
QImage loadPicture(const QString &path, QString *error = nullptr);

// Same for picture bytes held in memory (e.g. embedded in a template). `format`
// is a Qt image format such as "PNG" or "SVG"; empty lets Qt guess, which does
// not work for SVG.
QImage loadPictureData(const QByteArray &data, const QByteArray &format,
                       QString *error = nullptr);

// Qt image format and MIME type for a picture file name, by suffix.
QByteArray pictureFormatFor(const QString &fileName);
QString pictureMediaType(const QByteArray &format);
QByteArray pictureFormatForMediaType(const QString &mediaType);

} // namespace ptouch
