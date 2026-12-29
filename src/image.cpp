/*!
 * \file image.cpp
 * \brief Проверка адресов, структуры записей Intel HEX и контрольных сумм.
 * \version 0.9.0
 * \date 2026-12-29
 */
#include "image.h"

#include <QFile>
#include <QFileInfo>
#include <QMap>

/*!
 * \brief Проверяет записи и исключает пересечения областей прошивки.
 * \param image Содержимое файла и счётчик полезных байтов.
 * \param base Первый разрешённый адрес.
 * \param end Адрес за концом области.
 * \return Номер ошибочной строки либо ноль при успехе.
 */
static int
checkHex (FirmwareImage& image, quint64 base, quint64 end)
{
    QMap<quint64, quint64> ranges;
    quint64 upper = 0;
    int number = 0;
    bool eof = false;
    QByteArrayView rest (image.data);
    while (!rest.isEmpty ())
    {
        ++number;
        const qsizetype pos = rest.indexOf ('\n');
        QByteArrayView line = pos < 0 ? rest : rest.first (pos);
        rest.slice (pos < 0 ? rest.size () : pos + 1);
        if (line.endsWith ('\r'))
        {
            line.chop (1);
        }
        if (line.isEmpty ())
        {
            continue;
        }
        if (eof || line.size () < 11 || line.size () > 521 || line.front () != ':' || line.size () % 2 == 0)
        {
            return number;
        }
        const QByteArray text = line.sliced (1).toByteArray ();
        const QByteArray record = QByteArray::fromHex (text);
        if (record.toHex () != text.toLower ())
        {
            return number;
        }
        quint8 sum = 0;
        for (const char byte : record)
        {
            sum += quint8 (byte);
        }
        const quint8* data = reinterpret_cast<const quint8*> (record.constData ());
        const int length = data[0];
        const int address = data[1] * 256 + data[2];
        const int type = data[3];
        if (sum || record.size () != length + 5 || (type && address))
        {
            return number;
        }
        if (type == 0)
        {
            const quint64 start = upper + address;
            const auto next = ranges.lowerBound (start);
            if (!length || start < base || start + length > end || (next != ranges.end () && next.key () < start + length) ||
                (next != ranges.begin () && std::prev (next).value () > start))
            {
                return number;
            }
            ranges.insert (start, start + length);
            image.bytes += length;
        }
        else if (type == 1 && !length)
        {
            eof = true;
        }
        else if ((type == 2 || type == 4) && length == 2)
        {
            upper = quint64 (data[4] * 256 + data[5]) << (type == 2 ? 4 : 16);
        }
        else if ((type != 3 && type != 5) || length != 4)
        {
            return number;
        }
    }
    return eof && image.bytes ? 0 : number;
}

QString
loadImage (const QJsonObject& job, FirmwareImage& image)
{
    const bool ru = job["ru"].toBool ();
    QFile file (job["file"].toString ());
    image = {};
    if (!file.open (QIODevice::ReadOnly) || file.size () <= 0 || file.size () > 64 * 1024 * 1024)
    {
        return ru ? "Файл недоступен, пуст или больше 64 МиБ." : "File inaccessible, empty or larger than 64 MiB.";
    }
    image.data = file.readAll ();
    if (image.data.size () != file.size () || file.error () != QFileDevice::NoError)
    {
        return ru ? "Ошибка чтения прошивки." : "Firmware read failed.";
    }
    const QString suffix = QFileInfo (file).suffix ().toLower ();
    bool valid = false;
    const quint64 base = job["base"].toString ().toUInt (&valid, 0);
    const int size = job["size"].toInt ();
    if (!valid || size < 0 || base + size > 0x100000000ULL)
    {
        return ru ? "Некорректная область памяти." : "Invalid memory region.";
    }
    const quint64 end = size ? base + size : 0x100000000ULL;
    if (suffix == "bin")
    {
        const quint64 start = job["address"].toString ().toUInt (&valid, 0);
        image.name = "image.bin";
        image.offset = QString ("0x%1").arg (start, 8, 16, QChar ('0'));
        image.bytes = image.data.size ();
        if (!valid || start < base || start + image.bytes > end)
        {
            return ru ? "Неверный адрес BIN или выход за пределы памяти." : "Invalid BIN address or image outside flash.";
        }
    }
    else if (suffix == "hex")
    {
        image.name = "image.hex";
        const int bad = checkHex (image, base, end);
        if (bad)
        {
            return QString (ru ? "Ошибка Intel HEX или адреса в строке %1." : "Invalid Intel HEX record or address on line %1.").arg (bad);
        }
    }
    else
    {
        return ru ? "Поддерживаются только BIN и HEX." : "Only BIN and HEX are supported.";
    }
    return {};
}
