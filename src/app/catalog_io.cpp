#include "project.hpp"
#include <QCryptographicHash>
#include <QStringConverter>

Project importCatalogData(const Project& original, const QByteArray& bytes, const QString& source) {
    if (bytes.isEmpty() || bytes.size() > 10 * 1024 * 1024)
        throw std::invalid_argument("Файл каталога пуст или превышает 10 МБ");
    const auto encoding = bytes.startsWith("\xff\xfe") || bytes.startsWith("\xfe\xff")
        ? QStringConverter::Utf16 : bytes.size() > 1 && bytes[1] == '\0'
        ? QStringConverter::Utf16LE : bytes[0] == '\0' ? QStringConverter::Utf16BE : QStringConverter::Utf8;
    QStringDecoder decoder(encoding);
    QString text = decoder.decode(bytes);
    if (decoder.hasError() && encoding == QStringConverter::Utf8) text = QString::fromLatin1(bytes);
    else if (decoder.hasError()) throw std::invalid_argument("Некорректная кодировка каталога AGF");
    if (text.startsWith(QChar(0xfeff))) text.remove(0, 1);
    if (text.contains(QChar(0))) throw std::invalid_argument("Каталог AGF должен быть текстовым");
    auto candidate = original;
    candidate.catalog.importAGF(text.toStdString(), {source.toStdString(),
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString()});
    validateProject(candidate);
    return candidate;
}
