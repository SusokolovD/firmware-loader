/*!
 * \file SmartFusionFlash.java
 * \brief Программирование открытых 128-байтовых страниц основной eNVM SmartFusion A2F по главе 4 UG0250.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.io.InterruptedIOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.Locale;

/*!
 * \brief Одна подтверждённая страница пользовательской eNVM за операцию.
 * \details Контроллер сам стирает страницу при PROGRAM_PAGE. Драйвер не снимает защиту,
 * не обращается к spare, AUX, конфигурации MSS и не выполняет отдельное стирание.
 */
final class SmartFusionFlash
{
    private static final int PAGE_SIZE = 128;
    private static final int PAGES_PER_BLOCK = 2048;
    private static final int ARRAY = 0x60000000;
    private static final int CPUID = 0xE000ED00;
    private static final int DHCSR = 0xE000EDF0;
    private static final int ESRAM_CR = 0xE0042000;
    private static final int ENVM_CR = 0xE0042004;
    private static final int DEVICE_SR = 0xE0042034;

    /* UG0250, таблицы 4-10, 4-11 и 4-13. Второй блок A2F500 имеет свои биты и регистры. */
    private static final int STATUS = 0x60100000;
    private static final int CONTROL = 0x60100004;
    private static final int CONFIG0 = 0x60100010;
    private static final int PAGE_STATUS0 = 0x60100018;
    private static final int BUSY = 1;
    private static final int OP_DONE = 1 << 7;
    private static final int ERRORS = 0x837E;
    private static final int LOCK = 1 << 2;
    private static final int GET_PAGE_STATUS = 0x88000000;
    private static final int PROGRAM_PAGE = 0x10000000;
    private static final int DISCARD_PAGE = 0x04000000;
    private static final int TIMEOUT_MS = 2000;

    private final ProbeLink link;
    private final String targetId;
    private final int pages;
    private int preparedBlocks;

    /*!
     * \brief Ограничить доступ нижней частью основной eNVM до начала резерва MSS.
     * \param link Сеанс с явно выбранным контроллером.
     * \param targetId Профиль A2F060, A2F200 или A2F500.
     * \param writableBytes Число свободных страниц по Libero, умноженное на 128. Ноль запрещает запись.
     */
    SmartFusionFlash(ProbeLink link, String targetId, int writableBytes) throws IOException
    {
        int capacity = capacity(targetId);
        if (writableBytes < 0 || writableBytes > capacity || writableBytes % PAGE_SIZE != 0)
        {
            throw new IOException("Проверьте размер пользовательской eNVM по числу доступных страниц Libero.");
        }
        this.link = link;
        this.targetId = targetId;
        pages = writableBytes / PAGE_SIZE;
    }

    /*! \return Физическая ёмкость eNVM по проверенному пользователем обозначению МК. */
    static int capacity(String targetId) throws IOException
    {
        if ("A2F060".equals(targetId))
        {
            return 128 * 1024;
        }
        if ("A2F200".equals(targetId))
        {
            return 256 * 1024;
        }
        if ("A2F500".equals(targetId))
        {
            return 512 * 1024;
        }
        throw new IOException("Неизвестный профиль SmartFusion A2F.");
    }

    /*!
     * \brief Сверить ядро, карту SYSREG и питание перед управляющими операциями с MSS, не изменяя состояние платы.
     * \details UG0250, таблицы 2-3, 2-5, 10-5. Размер окна remap не определяет физическую ёмкость или точный вариант A2F.
     * \param link Открытый сеанс отладки.
     * \param targetId Явно выбранный пользователем вариант A2F.
     */
    static void verifyDevice(ProbeLink link, String targetId) throws IOException
    {
        capacity(targetId);
        if ((link.read32(CPUID) & 0xFF0FFFF0) != 0x410FC230)
        {
            throw new IOException("На линии не обнаружен Cortex-M3.");
        }
        int sram = link.read32(ESRAM_CR);
        int window = link.read32(ENVM_CR) & 0x1F;
        if ((sram & ~1) != 0 || window < 13 || window > 18)
        {
            throw new IOException("Системные регистры не соответствуют SmartFusion MSS. Проверьте подключение и модель МК.");
        }
        int state = link.read32(DEVICE_SR);
        if ((state & 0x23) != 3)
        {
            throw new IOException("Проверьте питание SmartFusion и отсутствие активного программирования FPGA.");
        }
    }

    /*! \brief Проверить разрешённый диапазон до обращения к МК и вычисления адресов. */
    private void checkPage(int page) throws IOException
    {
        if (page < 0 || page >= pages)
        {
            throw new IOException("Страница за границей разрешённой eNVM. Сверьте число доступных страниц в Libero.");
        }
    }

    /*! \brief Подтвердить доступ к остановленному MSS и отсутствие аварий питания или операции программирования FPGA. */
    private void requireAccess(int block) throws IOException
    {
        verifyDevice(link, targetId);
        int core = link.read32(DHCSR);
        if (core == -1 || (core & 0x20001) != 0x20001)
        {
            throw new IOException("Для работы с eNVM требуется остановленный Cortex-M3.");
        }
        if ((link.read32(CONFIG0 + 4 * block) & LOCK) != 0)
        {
            throw new IOException("Доступ JTAG к eNVM заблокирован. Защита оставлена без изменений.");
        }
    }

    /*! \return Половина ENVM_STATUS_REG для выбранного блока. */
    private int status(int block) throws IOException
    {
        return (link.read32(STATUS) >>> (block * 16)) & 0xFFFF;
    }

    /*! \brief Прекратить операцию на ближайшей безопасной границе при отмене. */
    private static void checkInterrupted() throws IOException
    {
        if (Thread.currentThread().isInterrupted())
        {
            throw new InterruptedIOException("Обмен с eNVM прерван.");
        }
    }

    /*!
     * \brief Дождаться окончания команды без игнорирования ECC, защиты и ограничения ресурса.
     * \param block Физический блок 0 или 1.
     * \param requireDone Для PROGRAM_PAGE требуется также новый OP_DONE.
     * \return Проверенный статус.
     */
    private int waitReady(int block, boolean requireDone) throws IOException
    {
        long start = System.nanoTime();
        while (true)
        {
            int value = status(block);
            if ((value & BUSY) == 0)
            {
                if ((value & ERRORS) != 0)
                {
                    throw new IOException(String.format(Locale.ROOT,
                        "Ошибка eNVM блока %d, статус 0x%04X. Проверьте защиту, ECC и ресурс страницы.", block, value));
                }
                if (!requireDone || (value & OP_DONE) != 0)
                {
                    return value;
                }
            }
            if (System.nanoTime() - start >= TIMEOUT_MS * 1000000L)
            {
                throw new IOException("Тайм-аут eNVM. Завершение операции не подтверждено.");
            }
            try
            {
                Thread.sleep(2);
            }
            catch (InterruptedException error)
            {
                Thread.currentThread().interrupt();
                throw new InterruptedIOException("Ожидание eNVM прервано.");
            }
        }
    }

    /*! \brief Передать код команды и смещение страницы в байтах с сохранением зарезервированных битов. */
    private void command(int page, int operation) throws IOException
    {
        int reserved = link.read32(CONTROL) & 0x00F00000;
        int word = operation | reserved | (page * PAGE_SIZE);
        link.write32(CONTROL, word);
        if (operation != PROGRAM_PAGE && (link.read32(CONTROL) & 0xFF0FFFFF) != (word & 0xFF0FFFFF))
        {
            throw new IOException("Контроллер eNVM не подтвердил адрес проверяемой страницы.");
        }
    }

    /*! \return Счётчик программирования доступной страницы после проверки всех аппаратных запретов. */
    private int writeCount(int page) throws IOException
    {
        checkPage(page);
        checkInterrupted();
        int block = page / PAGES_PER_BLOCK;
        requireAccess(block);
        waitReady(block, false);
        command(page, GET_PAGE_STATUS);
        waitReady(block, false);
        int pageStatus = link.read32(PAGE_STATUS0 + 4 * block);
        if ((pageStatus & 7) != 0)
        {
            throw new IOException("Страница eNVM " + page + " защищена от чтения или записи. Защита оставлена без изменений.");
        }
        if ((pageStatus & 8) != 0 || (pageStatus >>> 8) == 0xFFFFFF)
        {
            throw new IOException("Исчерпан ресурс записи страницы eNVM " + page + ".");
        }
        return pageStatus >>> 8;
    }

    /*! \brief Выполнить GET_PAGE_STATUS без изменения содержимого eNVM и битов защиты. */
    void checkWritable(int page) throws IOException
    {
        writeCount(page);
    }

    /*!
     * \brief Подготовить страницу к подтверждённой записи, исключив данные из незавершённого ранее буфера.
     * \details UG0250, стр. 51 и 59. Только для записи с согласием на DISCARD_PAGE, один раз на затронутый блок.
     * \param page Номер страницы от начала основного массива.
     * \return Полное содержимое страницы для наложения образа.
     */
    byte[] readForUpdate(int page) throws IOException
    {
        checkWritable(page);
        int block = page / PAGES_PER_BLOCK;
        if ((preparedBlocks & (1 << block)) == 0)
        {
            checkInterrupted();
            command(page, DISCARD_PAGE);
            waitReady(block, false);
            preparedBlocks |= 1 << block;
        }
        byte[] original = link.read(ARRAY + page * PAGE_SIZE, PAGE_SIZE);
        waitReady(block, false);
        if (original.length != PAGE_SIZE)
        {
            throw new IOException("Не удалось получить целую страницу eNVM.");
        }
        return original;
    }

    /*! \brief Проверить полное совпадение страницы в буфере или после программирования. */
    private void compare(int address, byte[] expected) throws IOException
    {
        if (!Arrays.equals(link.read(address, PAGE_SIZE), expected))
        {
            throw new IOException(String.format(Locale.ROOT, "Несовпадение страницы eNVM по адресу 0x%08X.", address));
        }
    }

    /*!
     * \brief Заполнить буфер одной страницы и записать его в eNVM с аппаратным подтверждением.
     * \param page Номер 128-байтовой страницы от начала основного массива.
     * \param fullPage Все 128 байт, включая сохранённые смежные данные.
     */
    void program(int page, byte[] fullPage) throws IOException
    {
        if (fullPage == null || fullPage.length != PAGE_SIZE)
        {
            throw new IOException("Запись eNVM требует полную страницу из 128 байт.");
        }
        int previous = writeCount(page);
        int block = page / PAGES_PER_BLOCK;
        int address = ARRAY + page * PAGE_SIZE;
        byte[] image = fullPage.clone();
        ByteBuffer words = ByteBuffer.wrap(image).order(ByteOrder.LITTLE_ENDIAN);
        int done = OP_DONE << (block * 16);
        boolean staged = false;
        boolean submitted = false;
        try
        {
            for (int i = 0; i < PAGE_SIZE; i += 4)
            {
                checkInterrupted();
                link.write32(address + i, words.getInt(i));
                staged = true;
                waitReady(block, false);
            }
            compare(address, image);
            requireAccess(block);
            if ((waitReady(block, false) & OP_DONE) != 0)
            {
                link.write32(STATUS, done);
                if ((waitReady(block, false) & OP_DONE) != 0)
                {
                    throw new IOException("Не удалось сбросить старый флаг OP_DONE контроллера eNVM.");
                }
            }
            checkInterrupted();
            submitted = true;
            command(page, PROGRAM_PAGE);
            waitReady(block, true);
            link.write32(STATUS, done);
            if (writeCount(page) != previous + 1)
            {
                throw new IOException("Не подтверждено изменение счётчика записи eNVM.");
            }
            /* Чтение до DISCARD_PAGE могло бы вернуть только содержимое буфера. */
            command(page, DISCARD_PAGE);
            waitReady(block, false);
            compare(address, image);
            waitReady(block, false);
        }
        catch (IOException error)
        {
            if (staged && !submitted)
            {
                discardPending(page, error);
            }
            throw error;
        }
    }

    /*! \brief До PROGRAM_PAGE при отмене отбросить лишь собственный незавершённый буфер, без новой команды записи. */
    private void discardPending(int page, IOException error)
    {
        boolean interrupted = Thread.interrupted();
        try
        {
            int block = page / PAGES_PER_BLOCK;
            requireAccess(block);
            waitReady(block, false);
            command(page, DISCARD_PAGE);
            waitReady(block, false);
        }
        catch (IOException cleanup)
        {
            error.addSuppressed(cleanup);
        }
        finally
        {
            if (interrupted)
            {
                Thread.currentThread().interrupt();
            }
        }
    }
}
