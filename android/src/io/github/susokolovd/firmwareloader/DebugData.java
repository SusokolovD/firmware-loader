/*!
 * \file DebugData.java
 * \brief Типы данных, диапазоны памяти и поиск значений Cortex-M.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.io.InterruptedIOException;
import java.util.BitSet;
import java.util.Locale;

/*! \brief Карта устройства, зафиксированная до запуска операции USB. */
final class DebugData
{
    static final String[] TYPES = {"uint8", "int8", "uint16", "int16", "uint32", "int32", "float"};
    static final String[] CONDITIONS = {"Равно", "Не равно", "Больше", "Меньше", "Изменилось", "Без изменений", "Выросло", "Уменьшилось"};
    static final int SEARCH_LIMIT = 1024 * 1024;
    final String target;
    final int flash;
    final int flashSize;
    final int ram;
    final int ramSize;

    /*! \brief Сохранить границы основной пары областей из профиля МК. */
    DebugData(String target, int flash, int flashSize, int ram, int ramSize)
    {
        this.target = target;
        this.flash = flash;
        this.flashSize = flashSize;
        this.ram = ram;
        this.ramSize = ramSize;
    }

    /*! \return Представление адреса без расширения знака. */
    static long u32(int value)
    {
        return value & 0xFFFFFFFFL;
    }

    /*! \return Адрес или значение регистра с восемью цифрами. */
    static String hex(int value)
    {
        return String.format(Locale.ROOT, "0x%08X", value);
    }

    /*! \brief Разобрать адрес как hex с необязательным префиксом 0x. */
    static int address(String text) throws IOException
    {
        String value = text.trim();
        if (!value.matches("(?:0[xX])?[a-fA-F0-9]{1,8}"))
        {
            throw new IOException("Введите шестнадцатеричный адрес, например 0x20000000.");
        }
        return (int)Long.parseLong(value.replaceFirst("^0[xX]", ""), 16);
    }

    /*! \return Доступная часть диапазона с защитой от перехода через верхнюю границу uint32. */
    static int remaining(int base, int size, int address)
    {
        long offset = u32(address) - u32(base);
        return offset >= 0 && offset < size && u32(base) + size <= 0x100000000L ? size - (int)offset : 0;
    }

    /*! \return Сколько байтов до конца непрерывной области Flash или ОЗУ. */
    int available(int address)
    {
        return Math.max(remaining(flash, flashSize, address), remaining(ram, ramSize, address));
    }

    /*! \brief Проверить выравнивание и запретить выход за границы профиля. */
    void check(int address, int width, boolean ramOnly) throws IOException
    {
        if (width <= 0 || (address & (width - 1)) != 0)
        {
            throw new IOException("Выровняйте адрес по размеру значения.");
        }
        int count = ramOnly ? remaining(ram, ramSize, address) : available(address);
        if (count < width)
        {
            throw new IOException(ramOnly ? "Значение вне ОЗУ профиля." : "Значение вне Flash и ОЗУ профиля.");
        }
    }

    /*! \brief Прочитать ровно запрошенное количество байт. */
    static byte[] read(ProbeLink link, int address, int length) throws IOException
    {
        if (Thread.currentThread().isInterrupted())
        {
            throw new InterruptedIOException("Чтение отменено.");
        }
        if (length <= 0 || u32(address) + length > 0x100000000L)
        {
            throw new IOException("Некорректный диапазон памяти.");
        }
        byte[] data = link.read(address, length);
        if (data == null || data.length != length)
        {
            throw new IOException("Неполный ответ по адресу " + hex(address) + ".");
        }
        return data;
    }

    /*! \return Размер значения в байтах. */
    static int width(int type)
    {
        return type < 2 ? 1 : type < 4 ? 2 : 4;
    }

    /*! \return Слово из байтов в порядке little-endian. */
    static int word(byte[] bytes, int position)
    {
        return (bytes[position] & 255) | ((bytes[position + 1] & 255) << 8) | ((bytes[position + 2] & 255) << 16) | (bytes[position + 3] << 24);
    }

    /*! \return Число без знакового расширения для младших типов. */
    static int bits(byte[] bytes, int position, int type)
    {
        if (type >= 4)
        {
            return word(bytes, position);
        }
        int low = bytes[position] & 255;
        return type < 2 ? low : low | ((bytes[position + 1] & 255) << 8);
    }

    /*! \return Массив байтов значения выбранного типа. */
    static byte[] encode(int type, int value)
    {
        byte[] bytes = new byte[width(type)];
        for (int i = 0; i < bytes.length; ++i)
        {
            bytes[i] = (byte)(value >>> (i * 8));
        }
        return bytes;
    }

    /*! \return Значение, интерпретированное согласно типу переменной. */
    static double number(int type, int value)
    {
        switch (type)
        {
            case 0:
                return value & 255;
            case 1:
                return (byte)value;
            case 2:
                return value & 65535;
            case 3:
                return (short)value;
            case 4:
                return u32(value);
            case 5:
                return value;
            default:
                return Float.intBitsToFloat(value);
        }
    }

    /*! \return Число для экрана и экспорта с десятичной точкой. */
    static String display(int type, int value)
    {
        return type == 6 ? Float.toString(Float.intBitsToFloat(value)) : Long.toString((long)number(type, value));
    }

    /*! \brief Проверить диапазон числа до преобразования в биты. */
    static int parse(int type, String input) throws IOException
    {
        String text = input.trim();
        try
        {
            if (type == 6)
            {
                float value = Float.parseFloat(text.replace(',', '.'));
                if (Float.isFinite(value))
                {
                    return Float.floatToRawIntBits(value);
                }
            }
            else
            {
                boolean hex = text.matches("0[xX][a-fA-F0-9]{1,8}");
                long value = hex ? Long.parseLong(text.substring(2), 16) : Long.parseLong(text);
                boolean signed = !hex && (type & 1) != 0;
                long limit = 1L << (8 * width(type) - (signed ? 1 : 0));
                if (value >= (signed ? -limit : 0) && value < limit)
                {
                    return (int)(value & ((1L << (width(type) * 8)) - 1));
                }
            }
        }
        catch (NumberFormatException ignored)
        {
            /* Единое сообщение о формате и диапазоне. */
        }
        throw new IOException("Значение не соответствует типу " + TYPES[type] + ".");
    }

    /*! \brief Условие поиска и наблюдения с учётом предыдущего отсчёта. */
    static boolean matches(int type, int current, int prior, int mode, int threshold)
    {
        double value = number(type, current);
        double other = number(type, mode >= 4 ? prior : threshold);
        switch (mode)
        {
            case 0:
                return value == other;
            case 1:
                return value != other;
            case 2:
            case 6:
                return value > other;
            case 3:
            case 7:
                return value < other;
            case 4:
                return current != prior;
            case 5:
                return current == prior;
            default:
                return false;
        }
    }

    /*! \brief Базовый или суженный снимок ОЗУ. Совпадения хранятся по одному биту. */
    static final class Search
    {
        final int base;
        final int type;
        final byte[] data;
        final BitSet found;

        /*! \brief Сопоставить новый блок со значением или соответствующим прошлым блоком. */
        Search(int base, int type, byte[] data, int mode, int threshold, Search previous) throws IOException
        {
            int step = width(type);
            if (data.length == 0 || data.length > SEARCH_LIMIT || data.length % step != 0 || (base & (step - 1)) != 0)
            {
                throw new IOException("Для поиска нужен выровненный диапазон ОЗУ до 1 МиБ.");
            }
            if (previous != null && (previous.base != base || previous.type != type || previous.data.length != data.length))
            {
                throw new IOException("Изменились адрес, тип или размер. Запустите новый поиск.");
            }
            this.base = base;
            this.type = type;
            this.data = data;
            found = new BitSet(data.length / step);
            for (int offset = 0; offset < data.length; offset += step)
            {
                int index = offset / step;
                if (previous != null && !previous.found.get(index))
                {
                    continue;
                }
                int before = previous == null ? 0 : bits(previous.data, offset, type);
                if ((previous == null && mode >= 4) || matches(type, bits(data, offset, type), before, mode, threshold))
                {
                    found.set(index);
                }
            }
        }
    }
}
