/*!
 * \file values.cpp
 * \brief Преобразование little-endian, поиск в ОЗУ и разбор MAP.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "values.h"

#include <QRegularExpression>
#include <QtEndian>
#include <bit>
#include <cmath>

namespace Values
{
    QStringList names ()
    {
        return {"uint8", "int8", "uint16", "int16", "uint32", "int32", "float"};
    }

    int width (Type type)
    {
        switch (type)
        {
            case U8:
            case I8:
                return 1;
            case U16:
            case I16:
                return 2;
            case U32:
            case I32:
            case F32:
                return 4;
            default:
                return 0;
        }
    }

    QByteArray encode (Type type, QString text)
    {
        const int length = width (type);
        if (!length)
        {
            return {};
        }
        text = text.trimmed ();
        bool ok = false;
        quint32 bits = 0;
        if (type == F32)
        {
            const float value = text.replace (',', '.').toFloat (&ok);
            if (!ok || !std::isfinite (value))
            {
                return {};
            }
            bits = std::bit_cast<quint32> (value);
        }
        else
        {
            const bool hex = text.startsWith ("0x", Qt::CaseInsensitive);
            const qint64 value = text.toLongLong (&ok, hex ? 16 : 10);
            const bool sign = !hex && (type == I8 || type == I16 || type == I32);
            const qint64 limit = qint64 (1) << (8 * length - int (sign));
            if (!ok || value < (sign ? -limit : 0) || value >= limit)
            {
                return {};
            }
            bits = quint32 (value);
        }
        const quint32 little = qToLittleEndian (bits);
        return QByteArray (reinterpret_cast<const char*> (&little), length);
    }

    double number (Type type, QByteArrayView bytes)
    {
        if (bytes.size () >= width (type))
        {
            switch (type)
            {
                case U8:
                    return quint8 (bytes.front ());
                case I8:
                    return qint8 (bytes.front ());
                case U16:
                    return qFromLittleEndian<quint16> (bytes.data ());
                case I16:
                    return qFromLittleEndian<qint16> (bytes.data ());
                case U32:
                    return qFromLittleEndian<quint32> (bytes.data ());
                case I32:
                    return qFromLittleEndian<qint32> (bytes.data ());
                case F32:
                    return std::bit_cast<float> (qFromLittleEndian<quint32> (bytes.data ()));
                default:
                    break;
            }
        }
        return qQNaN ();
    }

    QString display (Type type, QByteArrayView bytes)
    {
        return QString::number (number (type, bytes), 'g', type == F32 ? 9 : 10);
    }

    /*! \brief Разбирает конечное число и шестнадцатеричные пороги.
     * \param text Текст поля.
     * \return Число или NaN при неверной записи.
     */
    static double threshold (QString text)
    {
        text = text.trimmed ();
        bool ok = false;
        const double value = text.startsWith ("0x", Qt::CaseInsensitive) ? text.toUInt (&ok, 16) : text.replace (',', '.').toDouble (&ok);
        return ok && std::isfinite (value) && std::isfinite (float (value)) ? value : qQNaN ();
    }

    std::optional<Rule> rule (Condition op, const QString& first, const QString& last)
    {
        if (op < Any || op > Delta)
        {
            return {};
        }
        Rule result {op};
        if ((op >= Equal && op <= Range) || op == Delta)
        {
            result.first = threshold (first);
            if (!std::isfinite (result.first))
            {
                return {};
            }
        }
        if (op == Range)
        {
            result.last = threshold (last);
            if (!std::isfinite (result.last) || result.last < result.first)
            {
                return {};
            }
        }
        return result;
    }

    bool matches (const Rule& filter, Type type, QByteArrayView now, QByteArrayView before)
    {
        const int size = width (type);
        if (!size || now.size () < size || (filter.op >= Changed && before.size () < size))
        {
            return false;
        }
        const double current = number (type, now);
        const double a = type == F32 ? double (float (filter.first)) : filter.first;
        const double b = type == F32 ? double (float (filter.last)) : filter.last;
        switch (filter.op)
        {
            case Any:
                return true;
            case Equal:
                return current == a;
            case NotEqual:
                return current != a;
            case Above:
                return current > a;
            case Below:
                return current < a;
            case Range:
                return current >= a && current <= b;
            case Changed:
                return now.first (size) != before.first (size);
            case Same:
                return now.first (size) == before.first (size);
            case Increased:
                return current > number (type, before);
            case Decreased:
                return current < number (type, before);
            case Delta:
            {
                const double expected = number (type, before) + a;
                return current == (type == F32 ? double (float (expected)) : expected);
            }
        }
        return false;
    }

    QList<Hit> search (quint32 base, Type type, bool aligned, const Rule& filter, QByteArrayView now, QByteArrayView before, const QList<Hit>& previous)
    {
        QList<Hit> result;
        if (quint64 (base) + now.size () > (quint64 (1) << 32) || (!before.isEmpty () && before.size () != now.size ()))
        {
            return result;
        }
        if (!before.isEmpty ())
        {
            for (const Hit& hit : previous)
            {
                if ((type == All || type == hit.type) && hit.offset < now.size () &&
                    matches (filter, hit.type, now.sliced (hit.offset), before.sliced (hit.offset)))
                {
                    result.append (hit);
                }
            }
            return result;
        }
        for (qsizetype offset = 0; offset < now.size (); ++offset)
        {
            for (int i = 0; i < All; ++i)
            {
                const Type format = Type (i);
                if ((type == All || type == format) && (!aligned || (base + offset) % width (format) == 0) && matches (filter, format, now.sliced (offset), {}))
                {
                    result.append ({quint32 (offset), format});
                }
            }
        }
        return result;
    }

    QMap<quint32, QString> symbols (const QString& text)
    {
        const QString address = R"((?:0[xX]([a-fA-F0-9]{1,16})|([a-fA-F0-9]{4}'?[a-fA-F0-9]{4})))";
        const QString name = R"(([a-zA-Z_$][a-zA-Z0-9_.$:]*))";
        const QRegularExpression first ("^" + address + R"(\s+(?:([tTdDbBrRwW])\s+)?)" + name + R"((?:\s*=\s*.*)?$)");
        const QRegularExpression last ("^" + name + R"(\s+(?:=\s*)?)" + address + R"((?:\s+.*|;)?$)");
        QMap<quint32, QString> result;
        for (QStringView line : QStringView (text).tokenize (u'\n'))
        {
            line = line.trimmed ();
            if (line.isEmpty () || line.size () > 2048)
            {
                continue;
            }
            auto match = first.matchView (line);
            const bool reversed = !match.hasMatch ();
            if (reversed)
            {
                match = last.matchView (line);
            }
            if (!match.hasMatch ())
            {
                continue;
            }
            const QString label = match.captured (reversed ? 1 : 4);
            QString raw = match.captured (reversed ? 2 : 1) + match.captured (reversed ? 3 : 2);
            bool ok = false;
            const quint32 value = raw.remove ('\'').toUInt (&ok, 16);
            if (ok && label != "PROVIDE" && label != "LOAD")
            {
                /* В Thumb-символах младший разряд кодирует режим. У байтовых переменных он часть адреса. */
                const bool textSection = reversed ? line.contains (u"Thumb Code", Qt::CaseInsensitive)
                                                  : match.captured (3).compare ("T", Qt::CaseInsensitive) == 0;
                result.insert (textSection ? value & ~1u : value, label);
            }
        }
        return result;
    }

    QString symbol (const QMap<quint32, QString>& map, quint32 address)
    {
        auto it = map.upperBound (address);
        if (it != map.end () && address < 0x20000000 && !(address & 1) && it.key () == address + 1 && !map.contains (address))
        {
            return it.value ();
        }
        if (it == map.begin ())
        {
            return {};
        }
        --it;
        const quint32 delta = address - it.key ();
        if (delta > 4095)
        {
            return {};
        }
        return delta ? it.value () + "+0x" + QString::number (delta, 16) : it.value ();
    }
}
