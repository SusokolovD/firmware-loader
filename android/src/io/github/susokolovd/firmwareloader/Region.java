/*!
 * \file Region.java
 * \brief Проверенная область памяти с равными страницами или переменными секторами.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.Arrays;
import java.util.Locale;

/*! \brief Геометрия одной непрерывной области в 32-битном адресном пространстве. */
final class Region
{
    static final int MAX_BYTES = 16 * 1024 * 1024;
    final String name;
    final int base;
    final int size;
    final int pages;
    final int pageSize;
    private final int[] boundaries;

    /*! \brief Проверить размер области и полное покрытие её секторами. */
    Region(String name, int base, int size, int pageSize, int[] sectors) throws IOException
    {
        if (name == null || name.trim().isEmpty() || size < 1 || size > MAX_BYTES || unsigned(base) + size > 0x100000000L)
        {
            throw new IOException("Недопустимый адрес или объём области памяти. Максимум 16 МиБ.");
        }
        this.name = name;
        this.base = base;
        this.size = size;
        if (sectors == null)
        {
            if (pageSize <= 0 || size % pageSize != 0)
            {
                throw new IOException("Размер страницы должен делить объём памяти без остатка.");
            }
            this.pageSize = pageSize;
            pages = size / pageSize;
            boundaries = null;
        }
        else
        {
            if (sectors.length < 1 || sectors.length > 65536)
            {
                throw new IOException("Недопустимое число секторов.");
            }
            this.pageSize = 0;
            pages = sectors.length;
            boundaries = new int[pages + 1];
            for (int i = 0; i < pages; ++i)
            {
                if (sectors[i] <= 0 || sectors[i] > size - boundaries[i])
                {
                    throw new IOException("Проверьте размер сектора " + i + ".");
                }
                boundaries[i + 1] = boundaries[i] + sectors[i];
            }
            if (boundaries[pages] != size)
            {
                throw new IOException("Сумма размеров секторов отличается от объёма памяти.");
            }
        }
    }

    /*! \return Беззнаковое представление адреса. */
    static long unsigned(int address)
    {
        return address & 0xFFFFFFFFL;
    }

    /*! \return Адрес в принятом в отладчике формате. */
    static String hex(int address)
    {
        return String.format(Locale.ROOT, "0x%08X", address);
    }

    /*! \brief Разобрать шестнадцатеричный адрес без потери старшего бита. */
    static int address(String text) throws IOException
    {
        String digits = text.trim().replaceFirst("^0[xX]", "");
        if (!digits.matches("[a-fA-F0-9]{1,8}"))
        {
            throw new IOException("Введите 32-битный адрес в HEX, например 0x08000000.");
        }
        return (int)Long.parseLong(digits, 16);
    }

    /*! \brief Разобрать десятичное значение или число с префиксом 0x. */
    static int number(String value, int min, int max, String field) throws IOException
    {
        String text = value.trim();
        long result = -1;
        if (text.matches("0[xX][a-fA-F0-9]{1,8}"))
        {
            result = Long.parseLong(text.substring(2), 16);
        }
        else if (text.matches("[0-9]{1,10}"))
        {
            result = Long.parseLong(text);
        }
        if (result < min || result > max)
        {
            throw new IOException(field + " — укажите значение от " + min + " до " + max + ".");
        }
        return (int)result;
    }

    /*! \brief Вычислить смещение и проверить оба конца запроса до обращения к МК. */
    int offset(int address, int length) throws IOException
    {
        long offset = unsigned(address) - unsigned(base);
        if (offset < 0 || length < 1 || offset + length > size)
        {
            throw new IOException("Запрос " + hex(address) + " на " + length + " Б за пределами " + range() + ".");
        }
        return (int)offset;
    }

    /*! \return Смещение начала страницы или конца региона при index == pages. */
    int start(int index)
    {
        if (index < 0 || index > pages)
        {
            throw new IllegalArgumentException("Неверный номер страницы.");
        }
        return boundaries == null ? pageSize * index : boundaries[index];
    }

    /*! \return Номер страницы по смещению внутри региона. */
    int page(int offset)
    {
        if (offset < 0 || offset >= size)
        {
            throw new IllegalArgumentException("Неверное смещение в области памяти.");
        }
        if (boundaries == null)
        {
            return offset / pageSize;
        }
        int index = Arrays.binarySearch(boundaries, offset);
        return index < 0 ? -index - 2 : index;
    }

    /*! \return Границы области включительно. */
    String range()
    {
        return hex(base) + " – " + hex(base + size - 1);
    }

    /*! \return Перекрываются ли адреса областей. */
    boolean overlaps(Region other)
    {
        return unsigned(base) < unsigned(other.base) + other.size && unsigned(other.base) < unsigned(base) + size;
    }
}
