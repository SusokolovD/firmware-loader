/*!
 * \file AdiMemory.java
 * \brief Доступ Cortex-M к памяти через ADIv5 и AHB-AP.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.Closeable;
import java.io.IOException;
import java.io.InterruptedIOException;
import java.util.Locale;

/*! \brief Сеанс доступа к AHB-AP 0 с точным выбором ширины и направления операций. */
final class AdiMemory implements ProbeLink
{
    /*! \brief Транспорт снимает задержку ответа и проверяет ACK каждого обмена. */
    interface Bus extends Closeable
    {
        /*! \brief Читать или записывать один регистр последовательно. Только AP допускает блоки. */
        int[] access(boolean ap, boolean read, int register, int[] words) throws IOException;

        /*! \return Название устройства и выбранного интерфейса. */
        String version();

        /*! \return Узлы в порядке от TDO до TDI. */
        String[] taps();
    }

    /*! \brief Прервать весь пакет при WAIT или STICKYORUN, не повторяя уже выданные операции. */
    static final class Overrun extends IOException
    {
        private static final long serialVersionUID = 1L;

        /*! \brief Сохранить сообщение о конкретном ответе SWD или JTAG-DP. */
        Overrun(String message)
        {
            super(message);
        }
    }

    static final int CTRL = 4;
    static final int RDBUFF = 12;
    private static final int SELECT = 8;
    private static final int CSW = 0;
    private static final int TAR = 4;
    private static final int DRW = 12;
    private static final int POWER_REQUEST = 0x50000000;
    private static final int POWER_ACK = 0xA0000000;
    private static final int ORUNDETECT = 1;
    private static final int STICKYORUN = 2;
    private static final int ORUNERRCLR = 0x10;
    private static final int AHB_INCREMENT = 0xA2000010;
    private static final int MAX_TRANSFERS = 28;
    private final Bus bus;
    private final boolean swd;
    private final boolean bytes;
    private final boolean halfwords;
    private int width;
    private boolean ready;
    private boolean closed;

    /*! \brief Включить домены DP, определить тип AP и доступные размеры транзакции без обращения к ОЗУ или Flash. */
    AdiMemory(Bus bus, boolean swd) throws IOException
    {
        this.bus = bus;
        this.swd = swd;
        if (swd)
        {
            /* В SWD ошибки DP очищаются регистром ABORT. */
            writeRegister(false, 0, 0x1E);
        }
        writeRegister(false, SELECT, 0);
        /* Не выключать ORUNDETECT, пока не сброшен STICKYORUN от предыдущего сеанса JTAG. */
        int flags = swd ? 0 : 0x32 | (readRegister(false, CTRL) & ORUNDETECT);
        writeRegister(false, CTRL, POWER_REQUEST | flags);
        long start = System.nanoTime();
        while (true)
        {
            int status = readRegister(false, CTRL);
            if ((status & POWER_ACK) == POWER_ACK)
            {
                checkPower(status);
                break;
            }
            if (System.nanoTime() - start > 1000000000L)
            {
                throw new IOException("Нет подтверждения питания DAP. Проверьте питание МК и соединение.");
            }
            checkCancellation();
        }

        /* IHI 0031. Пакеты SWD с фиксированной фазой данных и конвейер JTAG требуют ORUNDETECT. */
        writeRegister(false, CTRL, POWER_REQUEST | ORUNDETECT);
        checkStatus(readRegister(false, CTRL));
        ready = true;
        writeRegister(false, SELECT, 0xF0);
        int id = readRegister(true, 12);
        writeRegister(false, SELECT, 0);
        if ((id & 0x1E00F) != 0x10001)
        {
            throw new IOException(String.format(Locale.ROOT, "У AP0 нет поддерживаемого порта AHB-AP. IDR 0x%08X.", id));
        }

        bytes = configure(1);
        halfwords = configure(2);
        if (!configure(4))
        {
            throw new IOException("AHB-AP не подтвердил доступ к 32-битным словам.");
        }
    }

    /*! \brief Проверить питание и ошибки DP до и после настройки режима пакетной передачи. */
    private static void checkPower(int status) throws IOException
    {
        if ((status & POWER_ACK) != POWER_ACK || (status & 0xB0) != 0)
        {
            throw new IOException(String.format(Locale.ROOT, "Ошибка шины DAP. CTRL/STAT 0x%08X. Проверьте питание и доступ к памяти.", status));
        }
    }

    /*! \brief Подтвердить пакетный режим и проверить накопленный статус, включая объединённый JTAG OK/FAULT. */
    static void checkStatus(int status) throws IOException
    {
        checkPower(status);
        if ((status & ORUNDETECT) == 0)
        {
            throw new Overrun("DP не подтвердил ORUNDETECT в CTRL/STAT. Пакетный доступ к памяти запрещён.");
        }
        if ((status & STICKYORUN) != 0)
        {
            throw new Overrun("Переполнение шины DAP. В CTRL/STAT установлен STICKYORUN. Проверьте частоту адаптера.");
        }
    }

    /*! \brief Снять только STICKYORUN для будущих обращений, включая попытку вернуть блокировку Flash после ошибки. */
    private void clearOverrun() throws IOException
    {
        int status = readRegister(false, CTRL);
        checkPower(status);
        if ((status & ORUNDETECT) != 0 && (status & STICKYORUN) != 0)
        {
            if (swd)
            {
                writeRegister(false, 0, ORUNERRCLR);
            }
            else
            {
                writeRegister(false, CTRL, POWER_REQUEST | ORUNDETECT | STICKYORUN);
            }
            status = readRegister(false, CTRL);
        }
        checkStatus(status);
    }

    /*! \brief Отказ любой операции AP завершает пакет. Повтором записи можно повредить соседние данные. */
    private int[] access(boolean ap, boolean read, int register, int[] words) throws IOException
    {
        if (!ap)
        {
            return bus.access(false, read, register, words);
        }
        if (!ready)
        {
            throw new IOException("Состояние DAP не подтверждено. Повторите подключение.");
        }
        try
        {
            return bus.access(true, read, register, words);
        }
        catch (Overrun error)
        {
            width = 0;
            ready = false;
            try
            {
                clearOverrun();
                ready = true;
            }
            catch (IOException cleanup)
            {
                error.addSuppressed(cleanup);
                throw new IOException(error.getMessage() + " Не удалось подтвердить состояние DAP. Повторите подключение.", error);
            }
            throw error;
        }
    }

    /*! \brief При отмене не начинать очередной обмен. */
    static void checkCancellation() throws InterruptedIOException
    {
        if (Thread.currentThread().isInterrupted())
        {
            throw new InterruptedIOException("Обмен с программатором прерван.");
        }
    }

    /*! \return Значение регистра DP или AP с учётом задержки шины. */
    private int readRegister(boolean ap, int register) throws IOException
    {
        return access(ap, true, register, new int[1])[0];
    }

    /*! \brief Выполнить единичную запись регистра интерфейса отладки. */
    private void writeRegister(boolean ap, int register, int value) throws IOException
    {
        access(ap, false, register, new int[] {value});
    }

    /*! \return Подтверждена ли ширина в CSW и разрешил ли сам MEM-AP доступ. */
    private boolean configure(int size) throws IOException
    {
        if (width == size)
        {
            return true;
        }
        int csw = AHB_INCREMENT | Integer.numberOfTrailingZeros(size);
        width = 0;
        writeRegister(true, CSW, csw);
        int actual = readRegister(true, CSW);
        if ((actual & 0x40) == 0)
        {
            throw new IOException("Порт AHB-AP не разрешает доступ к памяти.");
        }
        if ((actual & 0x37) != (csw & 0x37))
        {
            return false;
        }
        width = size;
        return true;
    }

    /*! \brief Отклонить неверный диапазон до обращения к МК. */
    private void checkRange(int address, int count, boolean byteOnly) throws IOException
    {
        if (closed)
        {
            throw new IOException("Сеанс уже закрыт.");
        }
        if (count < 0 || (address & 0xFFFFFFFFL) + count > 0x100000000L)
        {
            throw new IOException("Запрошенный блок выходит за пределы адресного пространства.");
        }
        if (count == 0)
        {
            return;
        }
        if ((byteOnly || ((address | count) & 1) != 0) && !bytes)
        {
            throw new IOException("AHB-AP не поддерживает побайтовый доступ.");
        }
        if (!byteOnly && count == 2 && (address & 1) == 0 && !halfwords)
        {
            throw new IOException("AHB-AP не поддерживает доступ к полусловам.");
        }
        if (!byteOnly && !bytes && !halfwords && ((address | count) & 3) != 0)
        {
            throw new IOException("AHB-AP требует выравнивания по слову.");
        }
    }

    /*! \brief Разбить произвольный диапазон на выровненные блоки, не пересекая границу автоинкремента TAR. */
    private void transfer(int address, byte[] data, boolean read, boolean byteOnly) throws IOException
    {
        int offset = 0;
        while (offset < data.length)
        {
            checkCancellation();
            int left = data.length - offset;
            int size = 1;
            if (!byteOnly && (address & 3) == 0 && left >= 4)
            {
                size = 4;
            }
            else if (!byteOnly && halfwords && (address & 1) == 0 && left >= 2)
            {
                size = 2;
            }
            if (!configure(size))
            {
                throw new IOException("AHB-AP отказался от выбранной ширины доступа.");
            }

            /* Все реализации MEM-AP гарантируют автоинкремент внутри окна 1 КиБ. */
            int available = Math.min(left, 1024 - (address & 1023));
            int count = Math.min(MAX_TRANSFERS, available / size);
            if (!byteOnly && size < 4)
            {
                count = 1;
            }
            int[] words = new int[count];
            if (!read)
            {
                for (int i = 0; i < count * size; ++i)
                {
                    words[i / size] |= (data[offset + i] & 255) << (8 * ((address + i) & 3));
                }
            }

            /* Отдельное подтверждение TAR исключает запись по старому адресу при отказе шины. */
            writeRegister(true, TAR, address);
            int[] received = access(true, read, DRW, words);
            if (read)
            {
                for (int i = 0; i < count * size; ++i)
                {
                    data[offset + i] = (byte)(received[i / size] >>> (8 * ((address + i) & 3)));
                }
            }
            offset += count * size;
            address += count * size;
        }
    }

    /*! \brief Прочитать ровно указанный диапазон. */
    @Override
    public byte[] read(int address, int length) throws IOException
    {
        checkRange(address, length, false);
        byte[] result = new byte[length];
        transfer(address, result, true, false);
        return result;
    }

    /*! \brief Записать данные максимально широкими выровненными циклами. */
    @Override
    public void write(int address, byte[] data) throws IOException
    {
        checkRange(address, data.length, false);
        transfer(address, data, false, false);
    }

    /*! \brief Использовать только 8-битные циклы AHB, в том числе по выровненным адресам. */
    @Override
    public void writeBytes(int address, byte[] data) throws IOException
    {
        checkRange(address, data.length, true);
        transfer(address, data, false, true);
    }

    /*! \return Подтверждена ли атомарная запись полуслов. */
    @Override
    public boolean supportsHalfwordWrite()
    {
        return halfwords;
    }

    /*! \return Подтверждена ли побайтовая запись. */
    @Override
    public boolean supportsByteWrite()
    {
        return bytes;
    }

    /*! \return Название активного программатора и его интерфейс. */
    @Override
    public String version()
    {
        return bus.version();
    }

    /*! \return Список найденных узлов. */
    @Override
    public String[] taps()
    {
        return bus.taps();
    }

    /*! \brief Освободить ресурсы без сброса платы или изменения состояния ядра. */
    @Override
    public void close() throws IOException
    {
        if (!closed)
        {
            closed = true;
            bus.close();
        }
    }
}
