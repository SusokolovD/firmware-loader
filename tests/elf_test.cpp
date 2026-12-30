/*!
 * \file elf_test.cpp
 * \brief Автономные испытания разбора ELF32 на синтетическом образе Cortex-M.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "elf.h"

#include <QTextStream>
#include <QtEndian>

/*!
 * \brief Записывает беззнаковое полуслово ELF32.
 * \param data Содержимое файла.
 * \param offset Смещение от начала файла.
 * \param value Числовое значение.
 */
static void
half (QByteArray& data, int offset, quint16 value)
{
    qToLittleEndian (value, data.data () + offset);
}

/*!
 * \brief Записывает слово ELF32.
 * \param data Содержимое файла.
 * \param offset Смещение от начала файла.
 * \param value Числовое значение.
 */
static void
word (QByteArray& data, int offset, quint32 value)
{
    qToLittleEndian (value, data.data () + offset);
}

/*!
 * \brief Формирует образ с кодом, инициализаторами ОЗУ, BSS и символами.
 * \return Исполняемый ELF32 с независимыми VMA и LMA.
 */
static QByteArray
sample ()
{
    QByteArray data (660, '\0');
    data.replace (0, 7, QByteArray::fromHex ("7f454c46010101"));
    half (data, 16, 2);
    half (data, 18, 40);
    word (data, 20, 1);
    word (data, 24, 0x08000001);
    word (data, 28, 52);
    word (data, 32, 160);
    half (data, 40, 52);
    half (data, 42, 32);
    half (data, 44, 3);
    half (data, 46, 40);
    half (data, 48, 5);
    const auto load = [&] (int header, quint32 offset, quint32 vma, quint32 lma, quint32 bytes, quint32 memory)
    {
        word (data, header, 1);
        word (data, header + 4, offset);
        word (data, header + 8, vma);
        word (data, header + 12, lma);
        word (data, header + 16, bytes);
        word (data, header + 20, memory);
    };
    load (52, 400, 0x08000000, 0x08000000, 16, 16);
    load (84, 416, 0x20000000, 0x08000010, 4, 8);
    load (116, 420, 0x20000008, 0x20000008, 0, 64);
    data.replace (400, 20, "0123456789abcdefABCD");
    const auto section = [&] (int header, quint32 kind, quint32 address, quint32 offset, quint32 bytes)
    {
        word (data, header + 4, kind);
        word (data, header + 12, address);
        word (data, header + 16, offset);
        word (data, header + 20, bytes);
    };
    section (200, 1, 0x08000000, 400, 16);
    section (240, 1, 0x20000000, 416, 4);
    section (280, 2, 0, 432, 6 * 16);
    word (data, 280 + 24, 4);
    word (data, 280 + 36, 16);
    section (320, 3, 0, 600, 60);
    data.replace (601, 4, "main");
    data.replace (606, 7, "counter");
    data.replace (614, 4, "mark");
    const auto symbol = [&] (int index, quint32 name, quint32 value, quint32 size, char info, quint16 sectionIndex)
    {
        const int offset = 432 + 16 * index;
        word (data, offset, name);
        word (data, offset + 4, value);
        word (data, offset + 8, size);
        data[offset + 12] = info;
        half (data, offset + 14, sectionIndex);
    };
    symbol (1, 1, 0x08000001, 12, 0x12, 1);
    symbol (2, 6, 0x20000001, 2, 0x11, 2);
    symbol (3, 14, 0x08000005, 0, 0x02, 1);
    symbol (4, 1, 0x08000001, 12, 0x12, 1);
    symbol (5, 6, 0, 0, 0x11, 0);
    return data;
}

/*!
 * \brief Проверяет адреса, полноту сравнения, отсутствие символов и повреждения структур.
 * \return Ноль при успешной проверке, иначе номер группы испытаний.
 */
int
main ()
{
    const QJsonObject target {{"base", "0x08000000"}, {"size", 1024}};
    const auto source = sample ();
    const auto image = parseElf (source, target, true);
    if (!image.error.isEmpty () || image.skipped || image.symbols.size () != 3 || image.segments.size () != 2 || image.segments[0].address != 0x08000000 ||
        image.segments[0].bytes != "0123456789abcdef" || image.segments[1].address != 0x08000010 || image.segments[1].bytes != "ABCD")
    {
        QTextStream (stderr) << image.error << Qt::endl;
        return 1;
    }
    if (image.symbol (0x08000000) != "main" || image.symbol (0x08000001) != "main" || image.symbol (0x08000004) != "mark" ||
        image.symbol (0x08000006) != "main+0x6" || !image.symbol (0x0800000c).isEmpty () || !image.symbol (0x20000000).isEmpty () ||
        image.symbol (0x20000001) != "counter" || image.symbol (0x20000002) != "counter+0x1" || !image.symbol (0x20000003).isEmpty ())
    {
        return 2;
    }
    auto data = source;
    word (data, 284, 11);
    if (parseElf (data, target, false).symbols.size () != 3)
    {
        return 3;
    }
    word (data, 32, 0);
    half (data, 48, 0);
    const auto stripped = parseElf (data, target, false);
    if (!stripped.error.isEmpty () || !stripped.symbols.isEmpty () || stripped.segments.size () != 2)
    {
        return 4;
    }
    word (data, 64, 0);
    word (data, 96, 0x20000000);
    const auto outside = parseElf (data, target, true);
    if (!outside.error.isEmpty () || outside.skipped != 2 || !outside.segments.isEmpty ())
    {
        return 5;
    }
    word (data, 64, 0x07fffff8);
    word (data, 96, 0x080003fe);
    const auto partial = parseElf (data, target, false);
    if (!partial.error.isEmpty () || partial.skipped != 2 || partial.segments.size () != 2 || partial.segments.first ().address != 0x08000000 ||
        partial.segments.first ().bytes != "89abcdef" || partial.segments.last ().bytes != "AB")
    {
        return 6;
    }
    for (int length : {0, 4, 51, 52, 100, 400, 419, 600, 659})
    {
        if (parseElf (source.left (length), target, false).error.isEmpty ())
        {
            return 7;
        }
    }
    /* Неверный формат, выходы за границы файла и адресного пространства, пересечение и повреждение таблиц. */
    const QList<QPair<int, quint32>> invalid {{0, 0},           {4, 2},           {16, 1},           {28, 0xfffffff0}, {32, 0xffffff00},  {44, 0xffffffff},
                                              {56, 0xffffffff}, {64, 0xfffffffe}, {68, 17},          {96, 0x08000004}, {296, 0xfffffffc}, {300, 81},
                                              {304, 5},         {316, 0},         {336, 0xffffffff}, {448, 60},        {456, 0xffffffff}, {460, 0x00050012}};
    for (const auto& test : invalid)
    {
        data = source;
        word (data, test.first, test.second);
        const auto result = parseElf (data, target, true);
        if (result.error.isEmpty () || !result.symbols.isEmpty () || !result.segments.isEmpty ())
        {
            QTextStream (stderr) << "Unexpected success at byte " << test.first << Qt::endl;
            return 8;
        }
    }
    data = source;
    data[659] = 'x';
    if (parseElf (data, target, false).error.isEmpty () || parseElf (source, {{"base", "0xfffffff0"}, {"size", 32}}, true).error.isEmpty ())
    {
        return 9;
    }
    return 0;
}
