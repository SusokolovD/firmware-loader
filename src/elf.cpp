/*!
 * \file elf.cpp
 * \brief Чтение таблиц ELF32 без загрузки или исполнения содержимого файла.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "elf.h"

#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <tuple>
#include <utility>

QString
ElfImage::symbol (quint32 address) const
{
    const auto after = std::upper_bound (symbols.cbegin (), symbols.cend (), address, [] (quint32 a, const ElfSymbol& entry) { return a < entry.address; });
    for (qsizetype i = after - symbols.cbegin (); i > 0; --i)
    {
        /* Вложенные метки и псевдонимы не должны скрывать охватывающую функцию. */
        if (limits.size () == symbols.size () && limits[i - 1] <= address)
        {
            break;
        }
        const auto& entry = symbols[i - 1];
        const auto delta = (entry.function ? address & ~1u : address) - entry.address;
        if (!delta || delta < entry.size)
        {
            return delta ? entry.name + "+0x" + QString::number (delta, 16) : entry.name;
        }
    }
    return {};
}

ElfImage
parseElf (const QByteArray& data, const QJsonObject& target, bool ru)
{
    constexpr quint64 limit = 0x100000000ULL; /*!< Конец 32-разрядного адресного пространства. */
    constexpr quint64 maximum = 64 * 1024 * 1024; /*!< Предел размера файла и суммарного объёма извлечённых данных. */
    const auto invalid = [ru] (const QString& russian, const QString& english)
    {
        ElfImage result;
        result.error = "ELF · " + (ru ? russian : english);
        return result;
    };
    const quint64 length = data.size ();
    if (length > maximum)
    {
        return invalid ("Размер файла превышает 64 МиБ", "File exceeds 64 MiB");
    }
    const auto half = [&] (quint64 offset) { return qFromLittleEndian<quint16> (data.constData () + offset); };
    const auto word = [&] (quint64 offset) { return qFromLittleEndian<quint32> (data.constData () + offset); };
    if (length < 52 ||
        !data.startsWith ("\x7f"
                          "ELF") ||
        data[4] != 1 || data[5] != 1 || data[6] != 1 || half (16) != 2 || half (18) != 40 || word (20) != 1 || half (40) != 52)
    {
        return invalid ("Ожидается исполняемый ARM ELF32 little-endian", "Expected an ARM ELF32 little-endian executable");
    }
    const quint64 programs = word (28);
    const quint64 sections = word (32);
    const quint16 programCount = half (44);
    const quint16 sectionCount = half (48);
    const auto names = half (50);
    if (programCount > 4096 || (programCount && (programs < 52 || half (42) != 32 || programs + 32 * programCount > length)) || (!programCount && programs) ||
        (sectionCount && (sections < 52 || half (46) != 40 || sections + 40 * sectionCount > length)) || (!sectionCount && sections) ||
        (names && (names >= sectionCount || word (sections + 40 * names + 4) != 3)))
    {
        return invalid ("Неверные границы таблиц ELF32", "Invalid ELF32 header tables");
    }
    bool ok = false;
    const auto base = target["base"].isString () ? qint64 (target["base"].toString ().toUInt (&ok, 0)) : target["base"].toInteger (-1);
    const auto size = target["size"].toInteger (-1);
    if ((target["base"].isString () && !ok) || base < 0 || quint64 (base) >= limit || size <= 0 || quint64 (size) > limit - base)
    {
        return invalid ("Проверьте границы Flash в профиле МК", "Invalid target Flash range");
    }
    const quint64 flash = base;
    const quint64 flashEnd = flash + size;
    ElfImage image;
    quint64 copied = 0;
    for (int i = 0; i < programCount; ++i)
    {
        const auto header = programs + 32 * i;
        if (word (header) != 1)
        {
            continue;
        }
        const quint64 offset = word (header + 4);
        const quint64 vma = word (header + 8);
        const quint64 lma = word (header + 12);
        const quint64 stored = word (header + 16);
        const quint64 memory = word (header + 20);
        if (stored > memory || (stored && offset + stored > length) || lma + stored > limit || vma + memory > limit)
        {
            return invalid ("Некорректный диапазон PT_LOAD", "Invalid PT_LOAD range");
        }
        if (!stored)
        {
            continue;
        }
        /* Инициализаторы .data находятся во Flash по LMA, а адрес самой переменной относится к ОЗУ. */
        const auto start = qMax (lma, flash);
        const auto end = qMin (lma + stored, flashEnd);
        if (start != lma || end != lma + stored)
        {
            ++image.skipped;
        }
        if (start < end)
        {
            copied += end - start;
            if (copied > maximum)
            {
                return invalid ("Суммарный размер сегментов превышает 64 МиБ", "Load segments exceed 64 MiB");
            }
            image.segments.append ({quint32 (start), data.mid (offset + start - lma, end - start)});
        }
    }
    std::sort (image.segments.begin (), image.segments.end (), [] (const ElfSegment& a, const ElfSegment& b) { return a.address < b.address; });
    for (qsizetype i = 1; i < image.segments.size (); ++i)
    {
        const auto& previous = image.segments[i - 1];
        if (quint64 (previous.address) + previous.bytes.size () > image.segments[i].address)
        {
            return invalid ("Сегменты PT_LOAD пересекаются во Flash", "Overlapping PT_LOAD segments in Flash");
        }
    }

    int remaining = 250000;
    qsizetype namesLeft = 16 * 1024 * 1024;
    for (int i = 0; i < sectionCount; ++i)
    {
        const auto section = sections + 40 * i;
        const auto type = word (section + 4);
        const quint64 offset = word (section + 16);
        const quint64 span = word (section + 20);
        if (type != 0 && type != 8 && offset + span > length)
        {
            return invalid ("Секция выходит за границы файла", "Section exceeds file size");
        }
        if (type != 2 && type != 11)
        {
            continue;
        }
        const auto link = word (section + 24);
        if (word (section + 36) != 16 || span % 16 || link >= sectionCount || span / 16 > quint64 (remaining))
        {
            return invalid ("Некорректная таблица символов или более 250 000 записей", "Invalid symbol table or over 250,000 records");
        }
        remaining -= int (span / 16);
        const auto strings = sections + link * 40;
        const quint64 start = word (strings + 16);
        const quint64 count = word (strings + 20);
        if (word (strings + 4) != 3 || !count || start + count > length || data.at (start) || data.at (start + count - 1))
        {
            return invalid ("Повреждена таблица строк символов", "Invalid symbol string table");
        }
        for (auto pos = offset; pos < offset + span; pos += 16)
        {
            const auto name = word (pos);
            const auto index = half (pos + 14);
            const auto kind = data.at (pos + 12) & 15;
            if (name >= count || (index >= sectionCount && index < 0xff00) || index == 0xffff)
            {
                return invalid ("Недопустимый индекс имени или секции символа", "Invalid symbol name or section index");
            }
            if (!name || !index || (index >= 0xff00 && index != 0xfff1) || (kind != 1 && kind != 2))
            {
                continue;
            }
            const bool function = kind == 2;
            const quint32 address = word (pos + 4) & (function ? ~1u : ~0u);
            const quint32 extent = word (pos + 8);
            const char* text = data.constData () + start + name;
            const auto* zero = static_cast<const char*> (std::memchr (text, 0, qMin<quint64> (count - name, 4097)));
            if (!zero || zero - text > namesLeft || quint64 (address) + extent > limit)
            {
                return invalid ("Слишком длинное имя или неверный размер символа", "Excessive name length or invalid symbol size");
            }
            namesLeft -= zero - text;
            if (text != zero)
            {
                image.symbols.append ({QString::fromUtf8 (text, zero - text), address, extent, function});
            }
        }
    }
    if (image.segments.isEmpty () && !image.skipped && image.symbols.isEmpty ())
    {
        return invalid ("Нет символов и данных для сравнения", "No symbols or loadable bytes");
    }
    std::sort (image.symbols.begin (), image.symbols.end (), [] (const ElfSymbol& a, const ElfSymbol& b)
               { return std::tie (a.address, a.function, a.size, a.name) < std::tie (b.address, b.function, b.size, b.name); });
    const auto last = std::unique (image.symbols.begin (), image.symbols.end (), [] (const ElfSymbol& a, const ElfSymbol& b)
                                   { return a.address == b.address && a.function == b.function && a.size == b.size && a.name == b.name; });
    image.symbols.erase (last, image.symbols.end ());
    image.limits.reserve (image.symbols.size ());
    quint64 end = 0;
    for (const auto& entry : std::as_const (image.symbols))
    {
        const quint64 extent = entry.function ? (quint64 (entry.size) + 1) & ~1ULL : entry.size;
        end = qMax (end, quint64 (entry.address) + qMax<quint64> (entry.function ? 2 : 1, extent));
        image.limits.append (end);
    }
    return image;
}
