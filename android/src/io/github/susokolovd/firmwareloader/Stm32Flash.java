/*!
 * \file Stm32Flash.java
 * \brief Прямой доступ к основной Flash STM32F405/407 и STM32F103 средней плотности по RM0090 и PM0075.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.io.InterruptedIOException;
import java.util.Arrays;
import java.util.Locale;

/*!
 * \brief Программирование физического сектора при уже остановленном ядре.
 * \details Драйвер не запускает код в ОЗУ, не меняет option bytes и не выполняет массовое стирание.
 * За подтверждение операции, резервирование соседних данных и итоговую сверку отвечает вызывающий код.
 */
final class Stm32Flash
{
    private static final int F4 = 0x413;
    private static final int F1 = 0x410;
    private static final int FLASH = 0x08000000;
    private static final int DBGMCU_IDCODE = 0xE0042000;
    private static final int DHCSR = 0xE000EDF0;
    private static final int F4_SIZE = 0x1FFF7A22;
    private static final int F1_SIZE = 0x1FFFF7E0;
    private static final int KEYR = 0x04;
    private static final int SR = 0x0C;
    private static final int CR = 0x10;
    private static final int F4_OPTCR = 0x14;
    private static final int F1_AR = 0x14;
    private static final int F1_OBR = 0x1C;
    private static final int F1_WRPR = 0x20;
    private static final int KEY1 = 0x45670123;
    private static final int KEY2 = 0xCDEF89AB;
    private static final int PG = 1;
    private static final int ERASE = 2;
    private static final int PSIZE_WORD = 2 << 8;
    private static final int CACHE_ENABLE = 3 << 9;
    private static final int CACHE_RESET = 3 << 11;
    private static final int ERASE_TIMEOUT_MS = 12000;
    private static final int PROGRAM_TIMEOUT_MS = 1000;

    private final ProbeLink link;
    private final int id;
    private final int capacity;
    private final boolean f4;
    private final int sectorCount;
    private final int registers;
    private final int busy;
    private final int lock;
    private final int errors;
    private final int endFlag;
    private final int unit;

    /*! \brief Выбрать минимальную ширину программирования, допустимую для семейства. */
    Stm32Flash(ProbeLink link, int deviceId, int flashSize) throws IOException
    {
        this(link, deviceId, flashSize, false);
    }

    /*!
     * \brief Задать физическую геометрию, не доверяя редактируемому описанию секторов.
     * \param link Открытый сеанс отладки.
     * \param deviceId Младшие 12 бит DBGMCU_IDCODE.
     * \param flashSize Подтверждённая ёмкость Flash в байтах.
     * \param wordProgramming Явное подтверждение пользователем питания 2,7–3,6 В для записи STM32F4 по 32 бита.
     */
    Stm32Flash(ProbeLink link, int deviceId, int flashSize, boolean wordProgramming) throws IOException
    {
        validateGeometry(deviceId, flashSize);
        this.link = link;
        id = deviceId;
        capacity = flashSize;
        f4 = id == F4;
        if (wordProgramming && !f4)
        {
            throw new IOException("Режим x32 доступен только для STM32F4. Для STM32F103 отключите x32.");
        }
        sectorCount = f4 ? 4 + flashSize / 131072 : flashSize / 1024;
        registers = f4 ? 0x40023C00 : 0x40022000;
        busy = f4 ? 1 << 16 : 1;
        lock = f4 ? 1 << 31 : 1 << 7;
        errors = f4 ? 0xF2 : 0x14;
        endFlag = f4 ? 1 : 1 << 5;
        unit = f4 ? (wordProgramming ? 4 : 1) : 2;
    }

    /*!
     * \brief Получить реальную ёмкость из заводского регистра, без подстановки объёма по умолчанию.
     * \param link Открытый сеанс отладки.
     * \param deviceId Код семейства.
     * \return Ёмкость в байтах.
     */
    static int detectSize(ProbeLink link, int deviceId) throws IOException
    {
        if (deviceId != F1 && deviceId != F4)
        {
            throw new IOException("Нет драйвера Flash для этого DEV_ID.");
        }
        byte[] raw = link.read(deviceId == F4 ? F4_SIZE : F1_SIZE, 2);
        if (raw.length != 2)
        {
            throw new IOException("Не удалось получить размер Flash.");
        }
        int bytes = ((raw[0] & 255) | ((raw[1] & 255) << 8)) * 1024;
        validateGeometry(deviceId, bytes);
        return bytes;
    }

    /*! \brief Ограничить операции известными вариантами однобанковой памяти STM32F40x и F103 средней плотности. */
    private static void validateGeometry(int deviceId, int size) throws IOException
    {
        if ((deviceId == F4 && (size == 512 * 1024 || size == 1024 * 1024)) ||
            (deviceId == F1 && (size == 64 * 1024 || size == 128 * 1024)))
        {
            return;
        }
        throw new IOException(String.format(Locale.ROOT, "Неизвестный DEV_ID или размер Flash. Код 0x%03X, ёмкость %d байт.", deviceId, size));
    }

    /*! \brief До первого стирания подтвердить чип, доступ, питание, карту и отсутствие аппаратных запретов, только чтением. */
    void checkWritable() throws IOException
    {
        if ((link.read32(DBGMCU_IDCODE) & 0xFFF) != id || detectSize(link, id) != capacity)
        {
            throw new IOException("Модель или объём Flash на плате изменились. Проверьте подключение и профиль.");
        }
        if (unit == 1 && !link.supportsByteWrite())
        {
            throw new IOException("Программатор не поддерживает побайтовую запись STM32F4.");
        }
        if (unit == 2 && !link.supportsHalfwordWrite())
        {
            throw new IOException("STM32F103 требует записи полусловами. Для ST-Link/V2 нужна прошивка V2J26 или новее.");
        }
        if (unit == 4 && link instanceof StLinkProtocol)
        {
            double voltage = ((StLinkProtocol)link).voltageMillivolts();
            if (voltage < 2700 || voltage > 3600)
            {
                throw new IOException("ST-Link не подтвердил питание 2,7–3,6 В для x32. Проверьте VTref или отключите x32.");
            }
        }

        int protection;
        int required;
        if (f4)
        {
            int options = link.read32(registers + F4_OPTCR);
            if (((options >>> 8) & 255) != 0xAA)
            {
                throw new IOException("STM32F4 защищён от чтения. Изменение Flash заблокировано.");
            }
            protection = options >>> 16;
            required = (1 << sectorCount) - 1;
        }
        else
        {
            if ((link.read32(registers + F1_OBR) & 3) != 0)
            {
                throw new IOException("Включена защита STM32F103 или обнаружена ошибка option bytes.");
            }
            protection = link.read32(registers + F1_WRPR);
            /* Для F103 средней плотности один бит WRP защищает четыре страницы. */
            required = sectorCount == 128 ? -1 : 0xFFFF;
        }
        if ((protection & required) != required)
        {
            throw new IOException("Часть Flash защищена от записи. Операция отменена до стирания.");
        }
        if ((link.read32(registers + SR) & busy) != 0 || (link.read32(registers + CR) & (f4 ? 7 : 0x37)) != 0)
        {
            throw new IOException("Контроллер Flash уже занят. Проверьте состояние МК.");
        }
    }

    /*! \return Начальный адрес физического сектора. Номер после последнего задаёт верхнюю границу банка. */
    private int start(int sector)
    {
        if (!f4)
        {
            return FLASH + 1024 * sector;
        }
        return FLASH + (sector <= 4 ? sector * 16384 : (sector - 4) * 131072);
    }

    /*! \brief Исключить обращение к сектору вне карты до расчётов с его номером. */
    private void checkSector(int sector) throws IOException
    {
        if (sector < 0 || sector >= sectorCount)
        {
            throw new IOException("Недопустимый номер сектора Flash " + sector + ".");
        }
    }

    /*! \brief Стереть один сектор STM32F4 или одну страницу STM32F103. */
    void erase(int sector) throws IOException
    {
        checkSector(sector);
        modify(sector, null, null);
    }

    /*!
     * \brief Записать полный образ заранее стёртого сектора с пропуском пустых единиц программирования.
     * \param sector Физический номер сектора или страницы, начиная с нуля.
     * \param fullSector Новые данные вместе с сохранёнными соседними байтами.
     * \param progress Получатель отчётов о продвижении или null.
     */
    void program(int sector, byte[] fullSector, Progress progress) throws IOException
    {
        checkSector(sector);
        if (fullSector == null || fullSector.length != start(sector + 1) - start(sector))
        {
            throw new IOException("Размер данных не совпадает с физическим размером сектора Flash.");
        }
        modify(sector, fullSector, progress);
    }

    /*! \brief Не начинать изменение при работающем ядре и не продолжать после неожиданного сброса. */
    private void requireHalted() throws IOException
    {
        int core = link.read32(DHCSR);
        if (core == -1 || (core & 0x20001) != 0x20001)
        {
            throw new IOException("Ядро не остановлено в режиме отладки. Операция с Flash отменена.");
        }
    }

    /*! \brief Подтвердить стирание каждого байта до программирования. */
    private void requireBlank(int address, int length) throws IOException
    {
        byte[] contents = link.read(address, length);
        if (contents.length != length)
        {
            throw new IOException("Неполный ответ при проверке стирания.");
        }
        for (int i = 0; i < length; ++i)
        {
            if ((contents[i] & 0xFF) != 0xFF)
            {
                throw new IOException(String.format(Locale.ROOT, "Сектор не стёрт. Данные обнаружены по адресу 0x%08X.", address + i));
            }
        }
    }

    /*! \brief Открыть только основной банк на время одной операции и гарантированно попытаться вернуть защиту. */
    private void modify(int sector, byte[] data, Progress progress) throws IOException
    {
        checkInterrupted();
        requireHalted();
        checkWritable();
        if (data != null)
        {
            requireBlank(start(sector), data.length);
            requireHalted();
        }
        int control = link.read32(registers + CR);
        int interrupts = control & (f4 ? 0x3000000 : 0x1400);
        int parallelism = unit == 4 ? PSIZE_WORD : 0;
        checkInterrupted();
        try
        {
            if ((control & lock) != 0)
            {
                link.write32(registers + KEYR, KEY1);
                link.write32(registers + KEYR, KEY2);
                if ((link.read32(registers + CR) & lock) != 0)
                {
                    throw new IOException("Не удалось открыть запись основной Flash.");
                }
            }
            link.write32(registers + SR, errors | endFlag);
            waitReady(PROGRAM_TIMEOUT_MS);
            if (data == null)
            {
                int command = ERASE | parallelism | (f4 ? sector << 3 : 0);
                link.write32(registers + CR, command);
                if (!f4)
                {
                    link.write32(registers + F1_AR, start(sector));
                }
                checkInterrupted();
                link.write32(registers + CR, command | (f4 ? 1 << 16 : 1 << 6));
                waitReady(ERASE_TIMEOUT_MS);
            }
            else
            {
                link.write32(registers + CR, PG | parallelism);
                writeUnits(start(sector), data, progress);
            }
        }
        finally
        {
            finish(interrupts);
        }
    }

    /*! \brief Ожидать BSY после каждой записи. Объединение записей до подтверждения запрещено RM0090 и PM0075. */
    private void writeUnits(int base, byte[] data, Progress progress) throws IOException
    {
        long next = System.nanoTime();
        long nextCheck = next + 250000000L;
        for (int i = 0; i < data.length; i += unit)
        {
            checkInterrupted();
            boolean skip = true;
            for (int b = 0; b < unit; ++b)
            {
                skip &= data[i + b] == (byte)0xFF;
            }
            if (!skip)
            {
                link.write(base + i, Arrays.copyOfRange(data, i, i + unit));
                waitReady(PROGRAM_TIMEOUT_MS);
            }
            long now = System.nanoTime();
            if (now - nextCheck >= 0)
            {
                requireHalted();
                nextCheck = now + 250000000L;
            }
            if (progress != null && (now - next >= 0 || i + unit == data.length))
            {
                progress.update(i + unit, data.length, "Запись Flash");
                next = now + 125000000L;
            }
        }
    }

    /*! \brief Прервать операцию между транзакциями по запросу приложения. */
    private static void checkInterrupted() throws IOException
    {
        if (Thread.currentThread().isInterrupted())
        {
            throw new InterruptedIOException("Операция Flash прервана.");
        }
    }

    /*! \return Статус после сброса BSY, без записи в занятый контроллер. */
    private int idleStatus(int timeoutMs) throws IOException
    {
        long startTime = System.nanoTime();
        while (true)
        {
            int status = link.read32(registers + SR);
            if ((status & busy) == 0)
            {
                return status;
            }
            if (System.nanoTime() - startTime >= timeoutMs * 1000000L)
            {
                throw new IOException("Тайм-аут ожидания FLASH_SR.BSY.");
            }
            try
            {
                Thread.sleep(timeoutMs == ERASE_TIMEOUT_MS ? 10 : 1);
            }
            catch (InterruptedException exception)
            {
                Thread.currentThread().interrupt();
                throw new InterruptedIOException("Ожидание Flash прервано.");
            }
        }
    }

    /*! \brief Проверить ошибки выравнивания, размера, защиты и последовательности команд. */
    private void waitReady(int timeoutMs) throws IOException
    {
        int status = idleStatus(timeoutMs);
        if ((status & errors) != 0)
        {
            throw new IOException(String.format(Locale.ROOT, "Контроллер Flash сообщил об ошибке. FLASH_SR = 0x%08X.", status));
        }
    }

    /*! \brief Снять режим программирования, подтвердить LOCK, очистить флаги W1C и обновить кэш. */
    private void finish(int interrupts) throws IOException
    {
        boolean interrupted = Thread.interrupted();
        try
        {
            int status;
            try
            {
                status = idleStatus(ERASE_TIMEOUT_MS);
                link.write32(registers + CR, lock | interrupts);
                if ((link.read32(registers + CR) & lock) == 0)
                {
                    throw new IOException("FLASH_CR.LOCK не установлен.");
                }
            }
            catch (IOException error)
            {
                throw new IOException("Блокировка Flash не подтверждена. Проверьте плату перед продолжением. " + error.getMessage(), error);
            }
            if ((status & (errors | endFlag)) != 0)
            {
                link.write32(registers + SR, status & (errors | endFlag));
            }
            if (f4)
            {
                resetCaches();
            }
        }
        finally
        {
            if (interrupted)
            {
                Thread.currentThread().interrupt();
            }
        }
    }

    /*! \brief Сбросить кэши ART только в отключённом состоянии и вернуть исходное значение FLASH_ACR. */
    private void resetCaches() throws IOException
    {
        int original = link.read32(registers);
        if ((original & CACHE_ENABLE) == 0)
        {
            return;
        }
        int disabled = original & ~(CACHE_ENABLE | CACHE_RESET);
        try
        {
            link.write32(registers, disabled);
            link.write32(registers, disabled | CACHE_RESET);
            link.write32(registers, disabled);
        }
        finally
        {
            link.write32(registers, original);
        }
    }
}
