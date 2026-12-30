/*!
 * \file values_test.cpp
 * \brief Автономные проверки типов, условий и поиска переменных без оборудования.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "values.h"

#include <QDebug>
#include <cmath>

using namespace Values;

/*! \brief Проверяет преобразования, снимки и символы MAP.
 * \return Ноль при успехе, иначе номер группы проверок.
 */
int
main ()
{
    if (encode (I8, "-128") != QByteArray::fromHex ("80") || encode (I16, "-2") != QByteArray::fromHex ("feff") ||
        encode (U32, "4294967295") != QByteArray::fromHex ("ffffffff") || encode (I32, "-2147483648") != QByteArray::fromHex ("00000080") ||
        encode (U16, "0x807f") != QByteArray::fromHex ("7f80") || encode (F32, "25,0") != QByteArray::fromHex ("0000c841"))
    {
        return 1;
    }
    if (!encode (U8, "-1").isEmpty () || !encode (U8, "256").isEmpty () || !encode (I16, "32768").isEmpty () || !encode (I8, "-129").isEmpty () ||
        !encode (U32, "4294967296").isEmpty () || !encode (F32, "nan").isEmpty () || !encode (I32, "1.5").isEmpty () || !encode (U16, "0x10000").isEmpty ())
    {
        return 2;
    }
    if (display (U32, QByteArray::fromHex ("ffffffff")) != "4294967295" || display (I32, QByteArray::fromHex ("ffffffff")) != "-1" ||
        display (I16, encode (I16, "0x8000")) != "-32768" || !std::isnan (number (F32, "abc")) || !matches ({Equal, 0.1}, F32, encode (F32, "0.1"), {}))
    {
        return 3;
    }
    if (rule (Range, "5", "4") || rule (Delta, "", "") || rule (Equal, "abc", "") || !rule (Range, "-0,5", "0x100") ||
        !matches ({Range, -3, 0}, I8, encode (I8, "-3"), {}) || !matches ({NotEqual, 6}, U16, encode (U16, "5"), {}))
    {
        return 4;
    }
    const auto mixed = QByteArray::fromHex ("190000000000c841");
    const auto hits = search (0x20000000, All, true, {Equal, 25}, mixed);
    if (hits.size () != 7 || hits.back ().type != F32 || hits.back ().offset != 4 || !search (0xffffffff, U8, false, {}, mixed).isEmpty () ||
        !search (0, U32, true, {}, "abc").isEmpty ())
    {
        return 5;
    }
    const auto aligned = search (1, U16, true, {}, "abcd");
    if (aligned.size () != 1 || aligned.first ().offset != 1 || search (1, U16, false, {}, "abcd").size () != 3)
    {
        return 6;
    }
    const QByteArray first ("aaca"), second ("abbb"), third ("zabc");
    const auto all = search (0, U8, true, {}, first);
    const auto larger = search (0, U8, true, {Increased}, second, first, all);
    const auto narrowed = search (0, U8, true, {Delta, -1}, third, second, larger);
    if (larger.size () != 2 || narrowed.size () != 1 || narrowed.first ().offset != 1 || !search (0, U8, true, {}, second, first, {}).isEmpty () ||
        search (0, U8, true, {Same}, second, first, all).size () != 1 || search (0, U8, true, {Changed}, second, first, all).size () != 3 ||
        search (0, U8, true, {Decreased}, second, first, all).size () != 1 || !search (0, U8, true, {Changed}, second).isEmpty ())
    {
        return 7;
    }
    const auto map = symbols (" 0x0000000020000014 counter\n  main  0x08001001 Thumb Code 88 app.o\n"
                              "20000000 B data_1\ncount 2000'0034 4 Data Gb app.o\n .text 0x0800 20\n0x100000000 overflow\n");
    if (map.size () != 4 || map.value (0x20000014) != "counter" || map.value (0x20000000) != "data_1" || map.value (0x20000034) != "count" ||
        symbol (map, 0x08001000) != "main" || symbol (map, 0x08001004) != "main+0x4" || symbol (map, 0x20000018) != "counter+0x4" ||
        !symbol (map, 0x40000000).isEmpty ())
    {
        return 8;
    }
    const auto tagged = symbols ("08001001 T tick\n20000001 D status\n20000003 B flags\n");
    if (symbol (tagged, 0x08001004) != "tick+0x4" || !symbol (tagged, 0x20000000).isEmpty () || symbol (tagged, 0x20000001) != "status" ||
        symbol (tagged, 0x20000002) != "status+0x1" || symbol (tagged, 0x20000003) != "flags")
    {
        return 9;
    }
    qInfo () << "values OK";
    return 0;
}
