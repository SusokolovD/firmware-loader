/*!
 * \file MemoryJobs.java
 * \brief Чтение, сравнение и запись памяти с проверкой полного изменяемого сектора.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.BitSet;
import java.util.List;
import java.util.Locale;

/*! \brief Синхронные операции над проверенным подключением. Все вызовы выполняются вне интерфейса. */
final class MemoryJobs
{
    /*! \brief Сектор после наложения новых данных. */
    private static final class Sector
    {
        final int index;
        final byte[] bytes;

        /*! \brief Сохранить результат подготовки до первого стирания. */
        Sector(int index, byte[] bytes)
        {
            this.index = index;
            this.bytes = bytes;
        }
    }

    /*! \brief Все операции статические. */
    private MemoryJobs()
    {
    }

    /*! \brief Читать блоки без выхода за запрошенный диапазон и без потери короткого ответа. */
    static byte[] read(ProbeLink link, Region region, int address, int size, Progress progress) throws IOException
    {
        region.offset(address, size);
        byte[] result = new byte[size];
        int pos = 0;
        while (pos < size)
        {
            int count = Math.min(1024, size - pos);
            byte[] data = link.read(address + pos, count);
            if (data.length != count)
            {
                throw new IOException("Неполный ответ по адресу " + Region.hex(address + pos) + ".");
            }
            System.arraycopy(data, 0, result, pos, count);
            pos += count;
            progress.update(pos, size, "Чтение " + region.name);
        }
        return result;
    }

    /*! \brief Сравнить только байты образа, игнорируя пропуски между записями Intel HEX. */
    static void compare(ProbeLink link, FirmwareImage image, Progress progress) throws IOException
    {
        int total = image.occupied.cardinality();
        int done = 0;
        for (int first = image.occupied.nextSetBit(0); first >= 0; )
        {
            int last = image.occupied.nextClearBit(first);
            for (int pos = first; pos < last; )
            {
                int count = Math.min(1024, last - pos);
                verify(link, image.region.base + pos, image.bytes, pos, count);
                done += count;
                pos += count;
                progress.update(done, total, "Сравнение с платой");
            }
            first = image.occupied.nextSetBit(last);
        }
    }

    /*! \brief При несовпадении сообщить первый адрес, ожидаемое и фактическое значения. */
    private static void verify(ProbeLink link, int address, byte[] expected, int offset, int count) throws IOException
    {
        byte[] actual = link.read(address, count);
        if (actual.length != count)
        {
            throw new IOException("Неполный ответ при проверке " + Region.hex(address) + ".");
        }
        for (int i = 0; i < count; ++i)
        {
            if (actual[i] != expected[offset + i])
            {
                throw new IOException(String.format(Locale.ROOT, "%s · ожидалось %02X, прочитано %02X.",
                    Region.hex(address + i), expected[offset + i] & 255, actual[i] & 255));
            }
        }
    }

    /*! \brief Сопоставить производителя и номер ядра с профилем, игнорируя вариант и ревизию. */
    private static void validateCpu(ProbeLink link, TargetProfile target) throws IOException
    {
        int expected = target.chipId == TargetProfile.F4 ? 0x410FC240 : 0x410FC230;
        if ((link.read32(0xE000ED00) & 0xFF0FFFF0) != expected)
        {
            throw new IOException("Ядро не соответствует семейству МК. Запись отменена.");
        }
    }

    /*! \brief Записать только выбранный банк ОЗУ при явно остановленном ядре. */
    static void writeRam(ProbeLink link, TargetProfile target, Region ram, int address, byte[] bytes, Progress progress) throws IOException
    {
        writeRam(link, target, ram, address, bytes, null, progress);
    }

    /*! \brief Перед первой записью проверить весь исходный буфер. Адрес может совпадать у разных физических плат. */
    static void writeRam(ProbeLink link, TargetProfile target, Region ram, int address, byte[] bytes, byte[] original, Progress progress) throws IOException
    {
        if (!Arrays.asList(target.ram).contains(ram))
        {
            throw new IOException("Выберите банк ОЗУ из профиля МК.");
        }
        ram.offset(address, bytes.length);
        target.checkRam(address, bytes.length);
        if (target.microsemi)
        {
            SmartFusionFlash.verifyDevice(link, target.id);
        }
        else
        {
            target.identify(link);
            validateCpu(link, target);
        }
        if (original != null)
        {
            if (original.length != bytes.length || !CpuControl.isHalted(link))
            {
                throw new IOException("Остановите ядро и проверьте размер буфера ОЗУ.");
            }
            for (int pos = 0; pos < original.length; pos += 1024)
            {
                int count = Math.min(1024, original.length - pos);
                try
                {
                    verify(link, address + pos, original, pos, count);
                }
                catch (IOException error)
                {
                    throw new IOException("Исходный буфер ОЗУ не подтверждён. Прочитайте область заново. " + error.getMessage(), error);
                }
                progress.update(pos + count, original.length, "Проверка исходного буфера");
            }
        }
        for (int i = 0; i < bytes.length; i += 1024)
        {
            if (!CpuControl.isHalted(link))
            {
                throw new IOException("Для записи ОЗУ остановите ядро на вкладке «Отладка».");
            }
            int end = Math.min(bytes.length, i + 1024);
            link.write(address + i, Arrays.copyOfRange(bytes, i, end));
            verify(link, address + i, bytes, i, end - i);
            progress.update(end, bytes.length, "ОЗУ · запись и проверка");
        }
    }

    /*! \brief Проверить образ и выполнить запись только затронутых им секторов Flash. */
    static String program(ProbeLink link, TargetProfile target, FirmwareImage image, boolean words, boolean reset, Progress progress) throws IOException
    {
        if (image.region != target.flash || image.pages.isEmpty())
        {
            throw new IOException("Образ выбран для другой области.");
        }
        return changeFlash(link, target, image, image.pages, words, reset, progress);
    }

    /*! \brief Разрешить только явно указанные страницы приложения SmartFusion, исключив резерв MSS. */
    static void validateMss(TargetProfile target, FirmwareImage image, int writable) throws IOException
    {
        if (!target.microsemi || image.region != target.flash || target.flash.base != 0x60000000 ||
            target.flash.size != SmartFusionFlash.capacity(target.id) || target.flash.pageSize != 128)
        {
            throw new IOException("Для этой карты eNVM запись не поддерживается.");
        }
        if (writable <= 0 || writable > target.flash.size || (writable & 127) != 0 || image.occupied.length() > writable)
        {
            throw new IOException("Укажите в проекте доступные приложению страницы eNVM по 128 Б из Libero. Образ должен помещаться целиком.");
        }
    }

    /*! \brief Программирование eNVM без отдельного стирания, разблокировки страниц или изменения защиты. */
    static String programMss(ProbeLink link, TargetProfile target, FirmwareImage image, int writable, boolean reset, Progress progress) throws IOException
    {
        validateMss(target, image, writable);
        SmartFusionFlash.verifyDevice(link, target.id);
        CpuControl.halt(link);
        SmartFusionFlash flash = new SmartFusionFlash(link, target.id, writable);
        List<Sector> changed = new ArrayList<>();
        int number = 0;
        int total = image.pages.cardinality();
        for (int page = image.pages.nextSetBit(0); page >= 0; page = image.pages.nextSetBit(page + 1))
        {
            int offset = page * 128;
            byte[] original = flash.readForUpdate(page);
            byte[] merged = original.clone();
            image.overlay(offset, merged);
            if (!Arrays.equals(original, merged))
            {
                changed.add(new Sector(page, merged));
            }
            progress.update(++number, total, "Проверка страниц eNVM");
        }
        number = 0;
        for (Sector page : changed)
        {
            flash.program(page.index, page.bytes);
            verify(link, target.flash.base + page.index * 128, page.bytes, 0, 128);
            progress.update(++number, changed.size(), "eNVM · запись и проверка");
        }
        if (reset)
        {
            CpuControl.reset(link);
        }
        return "Изменено и проверено страниц eNVM — " + changed.size() + ". " + (reset ? "Сброс запрошен." : "Ядро остановлено.");
    }

    /*! \brief Стереть заданный диапазон целых секторов и проверить каждый байт. */
    static String erase(ProbeLink link, TargetProfile target, int first, int last, Progress progress) throws IOException
    {
        if (first < 0 || last < first || last >= target.flash.pages)
        {
            throw new IOException("Неверные границы стирания.");
        }
        BitSet pages = new BitSet(target.flash.pages);
        pages.set(first, last + 1);
        return changeFlash(link, target, null, pages, false, false, progress);
    }

    /*! \brief Подготовить полные секторы, пропустить совпавшие и проверить все данные до возможного сброса. */
    private static String changeFlash(ProbeLink link, TargetProfile target, FirmwareImage image, BitSet pages,
                                      boolean words, boolean reset, Progress progress) throws IOException
    {
        if (!target.stm32Writable())
        {
            throw new IOException("Для выбранной геометрии нет совместимого драйвера записи Flash.");
        }
        validateCpu(link, target);
        Region region = target.flash;
        Stm32Flash flash = new Stm32Flash(link, target.chipId, region.size, words);
        flash.checkWritable();
        CpuControl.halt(link);
        try
        {
            List<Sector> changed = new ArrayList<>();
            int number = 0;
            for (int page = pages.nextSetBit(0); page >= 0; page = pages.nextSetBit(page + 1))
            {
                int start = region.start(page);
                int length = region.start(page + 1) - start;
                progress.update(number++, pages.cardinality(), "Подготовка сектора " + page);
                byte[] original = read(link, region, region.base + start, length, progress);
                byte[] planned = original.clone();
                if (image == null)
                {
                    Arrays.fill(planned, (byte)0xFF);
                }
                else
                {
                    image.overlay(start, planned);
                }
                if (!Arrays.equals(original, planned))
                {
                    changed.add(new Sector(page, planned));
                }
            }

            for (Sector sector : changed)
            {
                int index = sector.index;
                int address = region.base + region.start(index);
                progress.update(0, 1, "Стирание сектора " + index);
                flash.erase(index);
                if (image != null)
                {
                    flash.program(index, sector.bytes, progress);
                }
                for (int i = 0; i < sector.bytes.length; i += 1024)
                {
                    int count = Math.min(1024, sector.bytes.length - i);
                    verify(link, address + i, sector.bytes, i, count);
                    progress.update(i + count, sector.bytes.length, "Проверка сектора " + index);
                }
            }
            if (reset)
            {
                CpuControl.reset(link);
            }
            String state = reset ? "Отправлена команда сброса." : "Ядро оставлено остановленным.";
            return (changed.isEmpty() ? "Данные уже совпадают." : "Изменено и проверено секторов — " + changed.size() + ".") + " " + state;
        }
        catch (IOException error)
        {
            throw new IOException(error.getMessage() + " Проверьте состояние ядра и целостность Flash до запуска.", error);
        }
    }
}
