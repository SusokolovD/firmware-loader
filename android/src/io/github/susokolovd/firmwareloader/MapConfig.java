/*!
 * \file MapConfig.java
 * \brief Пассивный разбор констант OpenOCD и ввод геометрии памяти.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/*! \brief Черновик карты только из явных объявлений CFG. Tcl, выражения, команды и ссылки на файлы не выполняются. */
final class MapConfig
{
    static final int LIMIT = 2 * 1024 * 1024;
    private static final Pattern AUXILIARY = Pattern.compile(
        "otp|spi|snor|alias|virtual|eeprom|external|nand|hyperbus|ficr|uicr|nvr|nvl|option|config|dataflash|dflash|flash_data|ldrom|userrow|cfi|xip",
        Pattern.CASE_INSENSITIVE);
    private static final Pattern RAM_BASE = Pattern.compile("_?(?:SRAM|RAM|DTCM|ITCM|CCM|CCMRAM|ESRAM)[0-9]{0,2}_BASE");
    private static final Pattern REPEAT = Pattern.compile("([1-9][0-9]{0,4})[*×xX](.+)");
    private static final Pattern NUMERIC = Pattern.compile("0[xX][a-fA-F0-9]{1,8}|0|[1-9][0-9]{0,9}");

    Integer base;
    Integer size;
    Integer page;
    boolean microsemi;
    String note;
    final List<Region> banks = new ArrayList<>();

    /*! \brief Создание только по результатам разбора переданного документа. */
    private MapConfig()
    {
    }

    /*! \brief Разобрать количество байтов или двоичные единицы K, M, KiB и MiB. */
    static int bytes(String value, String field) throws IOException
    {
        String text = value.trim().toUpperCase(Locale.ROOT);
        int multiplier = 1;
        if (text.endsWith("K") || text.endsWith("KIB"))
        {
            multiplier = 1024;
        }
        else if (text.endsWith("M") || text.endsWith("MIB"))
        {
            multiplier = 1024 * 1024;
        }
        if (multiplier != 1)
        {
            text = text.substring(0, text.length() - (text.endsWith("IB") ? 3 : 1));
        }
        return Region.number(text, 1, Region.MAX_BYTES / multiplier, field) * multiplier;
    }

    /*! \brief Развернуть список переменных секторов, включая группы вида 4*16K. */
    static int[] sectors(String value) throws IOException
    {
        if (value.length() > 524288)
        {
            throw new IOException("Слишком длинное описание секторов.");
        }
        int[] sizes = new int[16];
        int count = 0;
        int total = 0;
        for (String part : value.trim().split("[,;\\s]+"))
        {
            Matcher repeat = REPEAT.matcher(part);
            boolean group = repeat.matches();
            int copies = group ? Region.number(repeat.group(1), 1, 65536, "Количество секторов") : 1;
            int length = bytes(group ? repeat.group(2) : part, "Размер сектора");
            if (copies > 65536 - count || (long)copies * length > Region.MAX_BYTES - total)
            {
                throw new IOException("Проверьте список секторов. Максимум 65 536 секторов и 16 МиБ.");
            }
            if (count + copies > sizes.length)
            {
                sizes = Arrays.copyOf(sizes, Math.min(65536, Math.max(count + copies, 2 * sizes.length)));
            }
            Arrays.fill(sizes, count, count + copies, length);
            count += copies;
            total += copies * length;
        }
        if (count == 0)
        {
            throw new IOException("Введите размеры секторов в байтах.");
        }
        return Arrays.copyOf(sizes, count);
    }

    /*! \brief Сжать одинаковые соседние размеры без изменения порядка физических секторов. */
    static String describe(int[] sizes)
    {
        StringBuilder text = new StringBuilder();
        for (int first = 0; first < sizes.length; )
        {
            int after = first + 1;
            while (after < sizes.length && sizes[first] == sizes[after])
            {
                ++after;
            }
            if (first != 0)
            {
                text.append(", ");
            }
            if (after > first + 1)
            {
                text.append(after - first).append('×');
            }
            int size = sizes[first];
            text.append(size % 1024 == 0 ? (size / 1024) + "K" : Integer.toString(size));
            first = after;
        }
        return text.toString();
    }

    /*! \brief Разобрать верхний уровень. Строки в фигурных скобках, кавычках и подстановках не считаются отдельными командами. */
    private static List<String> declarations(String text) throws IOException
    {
        List<String> lines = new ArrayList<>();
        StringBuilder command = new StringBuilder();
        int braces = 0;
        int brackets = 0;
        boolean quoted = false;
        boolean lineStart = true;
        boolean comment = false;
        String source = text.replace("\\\r\n", " ").replace("\\\n", " ") + "\n";
        for (int i = 0; i < source.length(); ++i)
        {
            char ch = source.charAt(i);
            if (comment)
            {
                if (ch != '\n')
                {
                    continue;
                }
                comment = false;
            }
            if (ch == '#' && !quoted && lineStart)
            {
                comment = true;
                continue;
            }
            if (ch == '\\' && i + 1 < source.length())
            {
                command.append(ch).append(source.charAt(++i));
                lineStart = false;
                continue;
            }
            if (ch == '"' && braces == 0)
            {
                quoted = !quoted;
            }
            if (!quoted)
            {
                if (ch == '{')
                {
                    ++braces;
                }
                else if (ch == '}')
                {
                    --braces;
                }
                else if (braces == 0 && ch == '[')
                {
                    ++brackets;
                }
                else if (braces == 0 && ch == ']')
                {
                    --brackets;
                }
            }
            if (braces < 0 || brackets < 0 || braces + brackets > 128 || ch == 0)
            {
                throw new IOException("Ошибка вложенности в CFG.");
            }
            if (!quoted && braces == 0 && brackets == 0 && (ch == '\n' || ch == ';'))
            {
                String line = command.toString().trim();
                if (!line.isEmpty())
                {
                    if (lines.size() >= 32768 || line.length() > 131072)
                    {
                        throw new IOException("Слишком большое объявление CFG.");
                    }
                    lines.add(line.replaceAll("\\s+", " "));
                }
                command.setLength(0);
                lineStart = true;
                continue;
            }
            if (ch == '\n')
            {
                lineStart = true;
            }
            else if (!Character.isWhitespace(ch))
            {
                lineStart = false;
            }
            command.append(ch);
        }
        if (braces != 0 || brackets != 0 || quoted)
        {
            throw new IOException("Незакрытые скобки или кавычки в CFG.");
        }
        return lines;
    }

    /*! \brief Разрешить только простую ссылку на ранее объявленную константу. Буфер OpenOCD не задаёт объём ОЗУ. */
    private static String resolve(Map<String, String> constants, String token)
    {
        if (token.length() >= 2 && token.startsWith("\"") && token.endsWith("\""))
        {
            token = token.substring(1, token.length() - 1);
        }
        if (!token.startsWith("$"))
        {
            return token;
        }
        String name = token.startsWith("$" + "{") && token.endsWith("}") ? token.substring(2, token.length() - 1) : token.substring(1);
        if (name.toLowerCase(Locale.ROOT).contains("work"))
        {
            return "";
        }
        return constants.containsKey(name) ? constants.get(name) : token;
    }

    /*! \return Число без временного усечения старшего бита или null для динамического выражения. */
    private static Long literal(String token) throws IOException
    {
        if (token == null || !NUMERIC.matcher(token).matches())
        {
            return null;
        }
        long value = Long.decode(token);
        if (value > 0xFFFFFFFFL)
        {
            throw new IOException("Число CFG не помещается в 32 бита.");
        }
        return value;
    }

    /*! \return Число байтов, проверенное до преобразования в int, либо null для автодетекта. */
    private static Integer capacity(String token) throws IOException
    {
        Long size = literal(token);
        if (size == null || size == 0)
        {
            return null;
        }
        if (size > Region.MAX_BYTES)
        {
            throw new IOException("В CFG указан объём больше 16 МиБ.");
        }
        return size.intValue();
    }

    /*! \brief Найти точную запись в таблице конкретного МК Microsemi. */
    private static String lookup(List<String> rows, String table, String key) throws IOException
    {
        String prefix = "array set " + table + " {";
        String found = null;
        for (String row : rows)
        {
            if (row.startsWith(prefix) && row.endsWith("}"))
            {
                String[] words = row.substring(prefix.length(), row.length() - 1).trim().split(" ");
                if (words.length % 2 != 0)
                {
                    throw new IOException("Повреждена таблица " + table + ".");
                }
                for (int i = 0; i < words.length; i += 2)
                {
                    if (words[i].equals(key))
                    {
                        if (found != null)
                        {
                            throw new IOException("В таблице " + table + " повторяется " + key + ".");
                        }
                        found = words[i + 1];
                    }
                }
            }
        }
        return found;
    }

    /*! \brief Извлечь физические объёмы MSS из согласованных таблиц без выдачи разрешения на запись. */
    private void mss(List<String> rows, String id) throws IOException
    {
        String key = id.trim().toUpperCase(Locale.ROOT);
        key = key.substring(0, Math.min(6, key.length()));
        String family = lookup(rows, "device_family", key);
        Integer rom = capacity(lookup(rows, "device_envm_size", key));
        Integer ram = capacity(lookup(rows, "device_esram_size", key));
        boolean series = key.startsWith("A2F") && "SmartFusion".equals(family) || key.startsWith("M2S") && "SmartFusion2".equals(family);
        boolean mappedRom = false;
        boolean mappedRam = false;
        for (String row : rows)
        {
            String[] words = row.split(" ", 10);
            mappedRom |= row.startsWith("flash bank ") && words.length >= 9 && words[4].equals("0x60000000") && words[5].equals("$device_envm_size($DEVICE)");
            mappedRam |= words.length >= 6 && words[1].equals("configure") && words[2].equals("-work-area-phys") && words[3].equals("0x20000000")
                && words[4].equals("-work-area-size") && words[5].equals("$device_esram_size($DEVICE)");
        }
        if (!series || !mappedRom || !mappedRam || rom == null || ram == null || rom % 128 != 0 || rom / 128 > 65536)
        {
            throw new IOException("Укажите ID Microsemi, например A2F200, и выберите CFG с таблицами этого МК.");
        }
        microsemi = true;
        base = 0x60000000;
        size = rom;
        page = 128;
        banks.add(new Region("eSRAM", 0x20000000, ram, 256, null));
        note = "Таблицы Microsemi задают физические размеры eNVM и eSRAM. Разрешение на запись не импортируется.";
    }

    /*! \brief Исключить служебные банки, внешнюю память и области конфигурации. */
    private static boolean primary(String description, Long start)
    {
        if (AUXILIARY.matcher(description).find())
        {
            return false;
        }
        if (start != null && start >= 0x20000000L)
        {
            return false;
        }
        return start == null || start == 0 || (start >>> 24) == 8 || !description.toLowerCase(Locale.ROOT).contains("stm32");
    }

    /*! \brief Принять явно заданные банки ОЗУ только без наложений. */
    private void ram(Map<String, String> constants) throws IOException
    {
        for (Map.Entry<String, String> item : constants.entrySet())
        {
            String name = item.getKey();
            if (!RAM_BASE.matcher(name).matches())
            {
                continue;
            }
            String prefix = name.substring(0, name.length() - 5);
            Long start = literal(item.getValue());
            Integer length = capacity(constants.get(prefix + "_SIZE"));
            if (start == null || length == null)
            {
                continue;
            }
            Integer step = capacity(constants.get(prefix + "_PAGE_SIZE"));
            int stride = step != null ? step : length % 256 == 0 ? 256 : 1;
            String label = prefix.startsWith("_") ? prefix.substring(1) : prefix;
            Region bank = new Region(label, start.intValue(), length, stride, null);
            boolean duplicate = false;
            for (Region existing : banks)
            {
                if (existing.base == bank.base && existing.size == bank.size)
                {
                    duplicate = true;
                }
                else if (existing.overlaps(bank))
                {
                    throw new IOException("В CFG найдены пересекающиеся банки ОЗУ.");
                }
            }
            if (!duplicate)
            {
                if (banks.size() >= 16)
                {
                    throw new IOException("В CFG больше 16 банков ОЗУ.");
                }
                banks.add(bank);
            }
        }
    }

    /*! \brief Найти константы и основную область Flash. Не подставлять приблизительные размеры по имени семейства. */
    private void read(List<String> rows) throws IOException
    {
        Map<String, String> constants = new LinkedHashMap<>();
        boolean bankFound = false;
        boolean extra = false;
        for (String row : rows)
        {
            String[] words = row.split(" ");
            if (row.startsWith("set ") && words.length >= 3)
            {
                constants.remove(words[1]);
                if (words.length == 3 && words[1].length() <= 128 && words[2].length() <= 256)
                {
                    constants.put(words[1], resolve(constants, words[2]));
                }
            }
            else if (row.startsWith("unset "))
            {
                for (int i = 1; i < words.length; ++i)
                {
                    constants.remove(words[i]);
                }
            }
            else if (row.startsWith("flash bank ") && words.length >= 9)
            {
                String driver = resolve(constants, words[2]) + " " + resolve(constants, words[3]);
                Long start = literal(resolve(constants, words[4]));
                if (!primary(driver, start))
                {
                    continue;
                }
                if (bankFound)
                {
                    extra = true;
                    continue;
                }
                bankFound = true;
                size = capacity(resolve(constants, words[5]));
                if (start != null && (start != 0 || size != null))
                {
                    base = start.intValue();
                }
            }
        }
        if (!bankFound)
        {
            Long start = literal(constants.get("FLASH_BASE"));
            if (start != null && primary("flash", start))
            {
                base = start.intValue();
                size = capacity(constants.get("FLASH_SIZE"));
            }
        }
        if (base != null || size != null)
        {
            page = capacity(constants.get("FLASH_PAGE_SIZE"));
        }
        ram(constants);
        if (base == null && size == null && banks.isEmpty())
        {
            throw new IOException("В CFG нет однозначных констант. Выберите файл target, получите карту с платы или заполните её вручную.");
        }
        if (base != null && size != null)
        {
            Region rom = new Region("Flash", base, size, page != null ? page : 1, null);
            for (Region bank : banks)
            {
                if (rom.overlaps(bank))
                {
                    throw new IOException("В CFG пересекаются Flash и ОЗУ.");
                }
            }
        }
        note = "Использованы только константы CFG. Проверьте адреса и геометрию памяти.";
        if (extra)
        {
            note += " Из нескольких основных банков выбран первый.";
        }
        if (banks.isEmpty())
        {
            note += " Объём ОЗУ неизвестен. Рабочий буфер OpenOCD не задаёт размер банка.";
        }
    }

    /*! \return Предложенные значения. Исходный профиль изменяется только после пользовательского подтверждения. */
    static MapConfig parse(byte[] data, String id) throws IOException
    {
        if (data.length == 0 || data.length > LIMIT)
        {
            throw new IOException("Выберите непустой CFG размером до 2 МиБ.");
        }
        String text = StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(data)).toString();
        List<String> lines = declarations(text.startsWith("\uFEFF") ? text.substring(1) : text);
        MapConfig result = new MapConfig();
        for (String line : lines)
        {
            if (line.startsWith("array set device_envm_size {"))
            {
                result.mss(lines, id);
                return result;
            }
        }
        result.read(lines);
        return result;
    }

    /*! \return Имя сценария для совместимости с ПК. Псевдонимы, абсолютные пути и команды не допускаются. */
    static String label(String text) throws IOException
    {
        String path = text.trim();
        if (!path.isEmpty() && (!path.matches("(?:board|target)/[A-Za-z0-9_][A-Za-z0-9._-]{0,127}\\.cfg") || path.contains("..")))
        {
            throw new IOException("Укажите имя в виде target/stm32f4x.cfg или оставьте поле пустым.");
        }
        return path;
    }

    /*! \return Краткое описание известных полей до заполнения формы. */
    String preview()
    {
        StringBuilder label = new StringBuilder(note);
        label.append("\n\n").append(microsemi ? "eNVM" : "Flash").append(" · ").append(base == null ? "адрес неизвестен" : Region.hex(base));
        label.append(" · ").append(size == null ? "объём неизвестен" : size + " Б");
        if (page != null)
        {
            label.append("\nСтраница · ").append(page).append(" Б");
        }
        for (Region bank : banks)
        {
            label.append('\n').append(bank.name).append(" · ").append(bank.range()).append(" · ").append(bank.size).append(" Б");
        }
        return label.toString();
    }
}
