/*!
 * \file ElfImage.java
 * \brief Ограниченный по памяти разбор ARM ELF32 и текстовых карт компоновщика.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/*! \brief Символы программы и диапазоны только для проверки по Flash. */
final class ElfImage
{
    static final int LIMIT = 16 * 1024 * 1024;
    private static final int MAX_SYMBOLS = 65536;
    private static final long UINT_END = 0x100000000L;
    private static final String HEX = "(?:0[xX])?([a-fA-F0-9]{4,8})";
    private static final String NAME = "([a-zA-Z_$][a-zA-Z0-9_.$@]{0,255})";
    private static final Pattern GNU = Pattern.compile("^\\s*" + HEX + "\\s+(?:[tTbBdDrRwW]\\s+)?" + NAME + "(?:\\s*=[^\\r\\n]*)?\\s*$");
    private static final Pattern KEIL = Pattern.compile("^\\s*" + NAME + "\\s+" + HEX + "(?:\\s+(?:Thumb Code|ARM Code|Data|Number|Code)\\b.*)?\\s*$");

    final List<Symbol> symbols = new ArrayList<>();
    final String name;
    final boolean elf;
    final List<Segment> segments = new ArrayList<>();
    private final byte[] file;
    int skipped;
    private int nameBudget = 4 * 1024 * 1024;

    /*! \brief Именованный объект или исполняемый диапазон в адресном пространстве МК. */
    static final class Symbol
    {
        final String name;
        final int address;
        final long size;
        final boolean function;
        long prefixEnd;

        /*! \brief Удалить признак Thumb только у адресов функций. */
        Symbol(String name, int address, long size, boolean function)
        {
            this.name = name;
            this.address = function ? address & ~1 : address;
            this.size = size;
            this.function = function;
        }
    }

    /*! \brief Фрагмент PT_LOAD в границах Flash, смещение задано относительно начала файла. */
    static final class Segment
    {
        final int address;
        final int offset;
        final int size;

        /*! \brief Сохранить ссылку на байты исходного файла без второго буфера. */
        Segment(int address, int offset, int size)
        {
            this.address = address;
            this.offset = offset;
            this.size = size;
        }
    }

    /*! \brief Результат сравнения без ложного совпадения при частичной проверке. */
    static final class Check
    {
        final String report;
        final boolean mismatch;
        final boolean complete;

        /*! \brief Сохранить статус сверки с текущей платой. */
        Check(String report, boolean mismatch, boolean complete)
        {
            this.report = report;
            this.mismatch = mismatch;
            this.complete = complete;
        }
    }

    /*! \brief Ограничить смещения, суммарные длины и количество записей до их чтения. */
    ElfImage(String name, byte[] input, DebugData map) throws IOException
    {
        require(input != null && input.length > 0 && input.length <= LIMIT, "Ожидается ELF или MAP размером до 16 МиБ.");
        this.name = name;
        elf = !name.toLowerCase(Locale.ROOT).endsWith(".map");
        file = elf ? input : null;
        if (elf)
        {
            parseElf(map);
        }
        else
        {
            parseMap(input, map);
        }
        require(!symbols.isEmpty() || !segments.isEmpty(), "Нет подходящих символов или данных для проверки Flash.");
        symbols.sort(Comparator.comparingLong(symbol -> DebugData.u32(symbol.address)));
        long limit = 0;
        for (Symbol item : symbols)
        {
            limit = Math.max(limit, DebugData.u32(item.address) + Math.max(1, item.size));
            item.prefixEnd = limit;
        }
    }

    /*! \brief Остановить разбор повреждённого файла с понятной причиной. */
    private static void require(boolean valid, String message) throws IOException
    {
        if (!valid)
        {
            throw new IOException(message);
        }
    }

    /*! \return Полуслово из уже проверенной записи ELF32. */
    private int half(int offset)
    {
        return (file[offset] & 255) | ((file[offset + 1] & 255) << 8);
    }

    /*! \return Поле ELF32 без знакового расширения. */
    private long value(int offset)
    {
        return DebugData.u32(DebugData.word(file, offset));
    }

    /*! \brief Проверить геометрию заголовков и сложение смещений до сужения в int. */
    private int table(int position, int count, int width, int expected) throws IOException
    {
        long offset = value(position);
        require((count == 0 && offset == 0) || (count > 0 && count <= 4096 && offset >= 52 && width == expected
            && offset + (long)count * width <= file.length), "Некорректные границы таблиц ELF32.");
        return (int)offset;
    }

    /*! \brief Считать только физические адреса начальных данных PT_LOAD. */
    private void parseElf(DebugData map) throws IOException
    {
        require(file.length >= 52 && value(0) == 0x464C457F && file[4] == 1 && file[5] == 1 && file[6] == 1
            && half(16) == 2 && half(18) == 40 && value(20) == 1 && half(40) == 52, "Нужен исполняемый файл ARM ELF32 little-endian.");
        int programCount = half(44);
        int programStart = table(28, programCount, half(42), 32);
        int sectionCount = half(48);
        int sectionStart = table(32, sectionCount, half(46), 40);
        int names = half(50);
        require(names == 0 || (names < sectionCount && value(sectionStart + 40 * names + 4) == 3), "Неверная таблица имён секций ELF.");
        long flash = DebugData.u32(map.flash);
        long end = flash + map.flashSize;
        require(end <= UINT_END && map.flashSize > 0, "Проверьте границы Flash в профиле.");

        for (int p = programStart; p < programStart + programCount * 32; p += 32)
        {
            if (value(p) != 1)
            {
                continue;
            }
            long offset = value(p + 4);
            long vma = value(p + 8);
            long lma = value(p + 12);
            long stored = value(p + 16);
            long memory = value(p + 20);
            require(stored <= memory && (stored == 0 || offset + stored <= file.length) && vma + memory <= UINT_END && lma + stored <= UINT_END,
                "Неверный диапазон PT_LOAD.");
            if (stored == 0)
            {
                continue;
            }
            long low = Math.max(lma, flash);
            long high = Math.min(end, lma + stored);
            if (low != lma || high != lma + stored)
            {
                ++skipped;
            }
            if (high > low)
            {
                segments.add(new Segment((int)low, (int)(offset + low - lma), (int)(high - low)));
            }
        }
        segments.sort(Comparator.comparingLong(segment -> DebugData.u32(segment.address)));
        long last = 0;
        long total = 0;
        for (Segment segment : segments)
        {
            require(DebugData.u32(segment.address) >= last, "Сегменты ELF пересекаются во Flash.");
            last = DebugData.u32(segment.address) + segment.size;
            total += segment.size;
            require(total <= LIMIT, "Слишком большой объём данных для сравнения.");
        }
        parseSymbols(sectionStart, sectionCount);
    }

    /*! \brief Читать определённые объекты и функции из таблиц SYMTAB и DYNSYM. */
    private void parseSymbols(int start, int count) throws IOException
    {
        int left = MAX_SYMBOLS;
        for (int section = start; section < start + count * 40; section += 40)
        {
            long kind = value(section + 4);
            long offset = value(section + 16);
            long size = value(section + 20);
            require(kind == 0 || kind == 8 || offset + size <= file.length, "Секция ELF выходит за пределы файла.");
            if (kind != 2 && kind != 11)
            {
                continue;
            }
            long link = value(section + 24);
            require(size % 16 == 0 && value(section + 36) == 16 && link < count && size / 16 <= left, "Некорректная или слишком большая таблица символов.");
            left -= (int)(size / 16);
            int header = start + 40 * (int)link;
            long strings = value(header + 16);
            long length = value(header + 20);
            require(value(header + 4) == 3 && length > 0 && strings + length <= file.length && file[(int)strings] == 0
                && file[(int)(strings + length - 1)] == 0, "Повреждена таблица строк ELF.");
            for (int record = (int)offset; record < offset + size; record += 16)
            {
                long name = value(record);
                int type = file[record + 12] & 15;
                int index = half(record + 14);
                require(name < length && (index < count || index >= 0xFF00) && index != 0xFFFF, "Неверная привязка символа ELF.");
                if (name == 0 || index == 0 || (index >= 0xFF00 && index != 0xFFF1) || (type != 1 && type != 2))
                {
                    continue;
                }
                int first = (int)(strings + name);
                int last = first;
                while (last < strings + length && last - first <= 1024 && file[last] != 0)
                {
                    ++last;
                }
                require(last < strings + length && last - first <= 1024 && last - first <= nameBudget, "Слишком длинные имена ELF.");
                nameBudget -= last - first;
                int address = (int)value(record + 4);
                long extent = value(record + 8);
                require(DebugData.u32(type == 2 ? address & ~1 : address) + extent <= UINT_END, "Переполнение размера символа.");
                if (last > first)
                {
                    String label = new String(file, first, last - first, StandardCharsets.UTF_8).replace('\n', ' ').replace('\r', ' ').replace('\t', ' ');
                    symbols.add(new Symbol(label, address, extent, type == 2));
                }
            }
        }
    }

    /*! \brief Поддержать пары «адрес имя» и «имя адрес» в текстовых картах компоновщика. */
    private void parseMap(byte[] input, DebugData map) throws IOException
    {
        int start = input.length >= 3 && input[0] == (byte)0xEF && input[1] == (byte)0xBB && input[2] == (byte)0xBF ? 3 : 0;
        Matcher gnu = GNU.matcher("");
        Matcher keil = KEIL.matcher("");
        for (int end = start; end <= input.length; ++end)
        {
            require(end - start <= 65536, "Слишком длинная строка MAP.");
            if (end < input.length && input[end] != '\r' && input[end] != '\n')
            {
                continue;
            }
            int offset = start;
            start = end + 1;
            if (end - offset < 6 || end - offset > 2048)
            {
                continue;
            }
            String line = new String(input, offset, end - offset, StandardCharsets.UTF_8).trim();
            if (line.isEmpty())
            {
                continue;
            }
            boolean first = gnu.reset(line).matches();
            if (!first && !keil.reset(line).matches())
            {
                continue;
            }
            Matcher matcher = first ? gnu : keil;
            int address = (int)Long.parseLong(matcher.group(first ? 1 : 2), 16);
            String label = matcher.group(first ? 2 : 1);
            boolean code = DebugData.remaining(map.flash, map.flashSize, address & ~1) > 0;
            if (!code && DebugData.remaining(map.ram, map.ramSize, address) == 0)
            {
                continue;
            }
            nameBudget -= label.length();
            require(nameBudget >= 0 && symbols.size() < MAX_SYMBOLS, "Слишком много символов MAP.");
            symbols.add(new Symbol(label, address, 0, code));
        }
    }

    /*! \return Имя по адресу с учётом длины объекта и вложенных меток. */
    String symbol(int address)
    {
        int low = 0;
        int high = symbols.size();
        long target = DebugData.u32(address);
        while (low < high)
        {
            int middle = (low + high) >>> 1;
            if (DebugData.u32(symbols.get(middle).address) <= target)
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        for (int i = high - 1; i >= 0; --i)
        {
            Symbol item = symbols.get(i);
            if (item.prefixEnd <= (target & ~1L))
            {
                break;
            }
            long delta = (item.function ? target & ~1L : target) - DebugData.u32(item.address);
            if (delta == 0 || (delta > 0 && delta < item.size))
            {
                return item.name + (delta == 0 ? "" : "+0x" + Long.toHexString(delta));
            }
        }
        return "";
    }

    /*! \brief Сравнить байты файла по LMA с памятью платы без записи и остановки. */
    Check verify(ProbeLink link) throws IOException
    {
        require(!segments.isEmpty(), "В файле нет сегментов для сверки с Flash.");
        int checked = 0;
        for (Segment segment : segments)
        {
            for (int offset = 0; offset < segment.size; )
            {
                int count = Math.min(1024, segment.size - offset);
                int address = segment.address + offset;
                byte[] bytes = DebugData.read(link, address, count);
                for (int i = 0; i < count; ++i)
                {
                    byte expected = file[segment.offset + offset + i];
                    if (bytes[i] != expected)
                    {
                        String text = String.format(Locale.ROOT, "Различие по адресу %s. ELF %02X, плата %02X. Подстановка имён отключена.",
                            DebugData.hex(address + i), expected & 255, bytes[i] & 255);
                        return new Check(text, true, false);
                    }
                }
                offset += count;
                checked += count;
            }
        }
        String report = "Совпало байт с ELF во Flash — " + checked + ".";
        if (skipped != 0)
        {
            report += " Проверка частичная. Сегментов вне Flash или на границе — " + skipped + ".";
        }
        return new Check(report, false, skipped == 0);
    }
}
