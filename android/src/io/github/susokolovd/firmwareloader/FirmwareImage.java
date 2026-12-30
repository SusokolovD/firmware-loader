/*!
 * \file FirmwareImage.java
 * \brief Проверка BIN и Intel HEX, построение маски изменяемых байт.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.BitSet;
import java.util.Locale;

/*! \brief Разреженный образ в координатах одной области памяти. Промежутки HEX сохраняются. */
final class FirmwareImage
{
    final Region region;
    final String name;
    final String hash;
    final byte[] bytes;
    final BitSet occupied;
    final BitSet pages;
    private byte[] original;
    private int originalOffset;

    /*! \brief Подготовить буфер и маску до обращения к МК. */
    private FirmwareImage(Region region, String name, byte[] raw) throws IOException
    {
        if (raw.length < 1 || raw.length > Region.MAX_BYTES)
        {
            throw new IOException("Ожидается непустой образ до 16 МиБ.");
        }
        this.region = region;
        this.name = name;
        bytes = new byte[region.size];
        occupied = new BitSet(region.size);
        pages = new BitSet(region.pages);
        try
        {
            StringBuilder result = new StringBuilder();
            for (byte value : MessageDigest.getInstance("SHA-256").digest(raw))
            {
                result.append(String.format(Locale.ROOT, "%02x", value & 0xFF));
            }
            hash = result.toString();
        }
        catch (NoSuchAlgorithmException error)
        {
            throw new IOException("SHA-256 недоступен.", error);
        }
    }

    /*! \brief Загрузить образ по расширению. Для HEX адреса берутся только из записей файла. */
    static FirmwareImage parse(Region region, String name, int address, byte[] raw) throws IOException
    {
        String lower = name.toLowerCase(Locale.ROOT);
        if (!lower.endsWith(".bin") && !lower.endsWith(".hex"))
        {
            throw new IOException("Выберите файл BIN или Intel HEX.");
        }
        FirmwareImage image = new FirmwareImage(region, name, raw);
        if (lower.endsWith(".bin"))
        {
            image.add(address, raw, 0, raw.length);
        }
        else
        {
            image.parseHex(raw);
        }
        return image;
    }

    /*! \brief Привязать изменённый буфер к состоянию прочитанной области до правок. */
    static FirmwareImage edited(Region region, int address, byte[] snapshot, byte[] buffer) throws IOException
    {
        if (snapshot == null || snapshot.length != buffer.length)
        {
            throw new IOException("Сначала прочитайте область заново.");
        }
        FirmwareImage image = parse(region, "buffer.bin", address, buffer);
        image.originalOffset = region.offset(address, snapshot.length);
        image.original = snapshot.clone();
        return image;
    }

    /*! \brief Проверить адрес, границы и пересечение с ранее загруженными данными. */
    private void add(int address, byte[] data, int index, int size) throws IOException
    {
        int begin = region.offset(address, size);
        int next = occupied.nextSetBit(begin);
        if (next != -1 && next < begin + size)
        {
            throw new IOException("Перекрытие данных по адресу " + Region.hex(region.base + next) + ".");
        }
        System.arraycopy(data, index, bytes, begin, size);
        occupied.set(begin, begin + size);
        pages.set(region.page(begin), region.page(begin + size - 1) + 1);
    }

    /*! \brief Разобрать ограниченную по размеру строку HEX, включая контрольную сумму. */
    private static byte[] record(String line) throws IOException
    {
        if (!line.startsWith(":") || line.length() < 11 || line.length() > 521 || (line.length() & 1) == 0)
        {
            throw new IOException("Нарушена структура записи.");
        }
        byte[] raw = new byte[line.length() / 2];
        int sum = 0;
        for (int i = 0; i < raw.length; ++i)
        {
            int hi = Character.digit(line.charAt(1 + i * 2), 16);
            int lo = Character.digit(line.charAt(2 + i * 2), 16);
            if (hi < 0 || lo < 0)
            {
                throw new IOException("Недопустимый HEX-символ.");
            }
            raw[i] = (byte)(hi * 16 + lo);
            sum += raw[i] & 0xFF;
        }
        if ((sum & 0xFF) != 0 || raw.length != (raw[0] & 0xFF) + 5)
        {
            throw new IOException("Ошибка длины или контрольной суммы.");
        }
        return raw;
    }

    /*! \brief Обработать данные, расширенные адреса, адреса запуска и обязательный конец файла. */
    private void parseHex(byte[] input) throws IOException
    {
        long upper = 0;
        boolean end = false;
        int lineNumber = 0;
        int pos = 0;
        while (pos < input.length)
        {
            ++lineNumber;
            int first = pos;
            while (pos < input.length && input[pos] != '\n' && input[pos] != '\r')
            {
                ++pos;
            }
            int length = pos - first;
            if (pos < input.length && input[pos++] == '\r' && pos < input.length && input[pos] == '\n')
            {
                ++pos;
            }
            if (length == 0)
            {
                continue;
            }
            try
            {
                if (length > 521 || end)
                {
                    throw new IOException("Лишние данные или слишком длинная строка.");
                }
                byte[] row = record(new String(input, first, length, StandardCharsets.US_ASCII));
                int n = row[0] & 0xFF;
                int low = ((row[1] & 0xFF) << 8) | (row[2] & 0xFF);
                int type = row[3] & 0xFF;
                if (type == 0 && n > 0 && upper + low + n <= 0x100000000L)
                {
                    add((int)(upper + low), row, 4, n);
                }
                else if (type == 1 && n == 0 && low == 0)
                {
                    end = true;
                }
                else if ((type == 2 || type == 4) && n == 2 && low == 0)
                {
                    upper = (((row[4] & 0xFFL) << 8) | (row[5] & 0xFFL)) << (type == 2 ? 4 : 16);
                }
                else if (!((type == 3 || type == 5) && n == 4 && low == 0))
                {
                    throw new IOException("Недопустимый тип, адрес или размер записи.");
                }
            }
            catch (IOException error)
            {
                throw new IOException("Intel HEX, строка " + lineNumber + ". " + error.getMessage(), error);
            }
        }
        if (!end || occupied.isEmpty())
        {
            throw new IOException("В HEX отсутствуют данные или запись конца файла.");
        }
    }

    /*! \brief Скопировать только определённые байты, оставив соседние значения неизменными. */
    void overlay(int from, byte[] block) throws IOException
    {
        int limit = from + block.length;
        if (original != null)
        {
            int stop = Math.min(limit, originalOffset + original.length);
            for (int i = Math.max(from, originalOffset); i < stop; ++i)
            {
                if (original[i - originalOffset] != block[i - from])
                {
                    throw new IOException("Данные на плате изменились по адресу " + Region.hex(region.base + i) + ". Прочитайте область заново.");
                }
            }
        }
        for (int begin = occupied.nextSetBit(from); begin >= 0 && begin < limit; )
        {
            int end = Math.min(occupied.nextClearBit(begin), limit);
            System.arraycopy(bytes, begin, block, begin - from, end - begin);
            begin = occupied.nextSetBit(end);
        }
    }

    /*! \return Сведения для предварительного просмотра и подтверждения записи. */
    String summary()
    {
        return name + " · " + occupied.cardinality() + " Б\n"
            + Region.hex(region.base + occupied.nextSetBit(0)) + " – " + Region.hex(region.base + occupied.length() - 1)
            + "\nЗатронуто страниц или секторов — " + pages.cardinality() + "\nSHA-256  " + hash.substring(0, 16) + "…";
    }
}
