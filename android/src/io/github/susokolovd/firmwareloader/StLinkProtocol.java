/*!
 * \file StLinkProtocol.java
 * \brief Автономный обмен с ST-Link/V2, ST-Link/V2-1 и STLINK-V3 по SWD/JTAG.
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

/*! \brief Один сеанс ST-Link API v2/v3 с одним MEM-AP в режиме HLA. */
final class StLinkProtocol implements ProbeLink
{
    private static final int GET_VERSION = 0xF1;
    private static final int GET_VERSION_V3 = 0xFB;
    private static final int GET_MODE = 0xF5;
    private static final int GET_TARGET_VOLTAGE = 0xF7;
    private static final int DEBUG = 0xF2;
    private static final int EXIT_DEBUG = 0x21;
    private static final int ENTER = 0x30;
    private static final int SWD_NO_RESET = 0xA3;
    private static final int JTAG_NO_RESET = 0xA4;
    private static final int READ_IDCODES = 0x31;
    private static final int READ_32 = 0x07;
    private static final int WRITE_32 = 0x08;
    private static final int READ_8 = 0x0C;
    private static final int WRITE_8 = 0x0D;
    private static final int READ_16 = 0x47;
    private static final int WRITE_16 = 0x48;
    private static final int GET_STATUS = 0x3B;
    private static final int GET_STATUS_EXTENDED = 0x3E;
    private static final int INIT_AP = 0x4B;
    private static final int CLOSE_AP = 0x4C;
    private static final int SET_SWD_CLOCK = 0x43;
    private static final int SET_JTAG_CLOCK = 0x44;
    private static final int SET_CLOCK_V3 = 0x61;
    private static final int GET_CLOCK_V3 = 0x62;
    private static final int MODE_IDLE = 1;
    private static final int MODE_DEBUG = 2;
    private static final int STATUS_OK = 0x80;
    private static final int AP_WAIT = 0x10;
    private static final int DP_WAIT = 0x14;
    private static final int MAX_RETRIES = 3;
    private static final int MAX_TRANSFER = 16 * 1024 * 1024;
    private static final int[][] SWD_CLOCKS = {{4000, 0}, {1800, 1}, {1200, 2}, {950, 3}, {480, 7}, {240, 15},
        {125, 31}, {100, 40}, {50, 79}, {25, 158}, {15, 265}, {5, 798}};
    private static final int[][] JTAG_CLOCKS = {{9000, 4}, {4500, 8}, {2250, 16}, {1125, 32}, {562, 64}, {281, 128}, {140, 256}};

    private final StLinkReader.Transport channel;
    private int major;
    private int j;
    private String firmware;
    private String[] taps = new String[0];
    private boolean debug;
    private boolean ap;
    private boolean closed;

    /*! \brief Привязать сеанс к открытому каналу. */
    StLinkProtocol(StLinkReader.Transport channel)
    {
        this.channel = channel;
    }

    /*! \return Рабочий идентификатор STLINK-V3, без USB-загрузчиков 374D и 3755. */
    static boolean isV3(int pid)
    {
        return pid == 0x374E || pid == 0x374F || pid == 0x3753 || pid == 0x3754 || pid == 0x3757;
    }

    /*! \return Идентификатор ST-Link/V2-1 с накопителем или без него. */
    static boolean isV21(int pid)
    {
        return pid == 0x374B || pid == 0x3752;
    }

    /*!
     * \brief Подключиться без команд сброса и остановки ядра.
     * \param transport Интерфейс swd или jtag.
     * \param speedKhz Предельная частота в кГц, ноль оставляет штатную.
     * \param tapIndex Значение -1 или 0. HLA не предоставляет выбор произвольного узла.
     */
    void connect(String transport, int speedKhz, int tapIndex) throws IOException
    {
        boolean jtag = "jtag".equalsIgnoreCase(transport);
        if (closed || debug || (!jtag && !"swd".equalsIgnoreCase(transport)) || speedKhz < 0)
        {
            throw new IOException("Недопустимый сеанс, интерфейс или частота ST-Link.");
        }
        if (tapIndex < -1 || tapIndex > 0)
        {
            throw new IOException("ST-Link HLA предоставляет один узел. Выбор другого TAP недоступен.");
        }
        identify();
        prepareProbe();
        setClock(jtag, speedKhz);
        String name = jtag ? "JTAG" : "SWD";
        request("Подключение по " + name, 2, DEBUG, ENTER, jtag ? JTAG_NO_RESET : SWD_NO_RESET);
        debug = true;
        if (mode() != MODE_DEBUG)
        {
            throw new IOException("ST-Link не перешёл в режим " + name + ". Проверьте питание и подключение.");
        }
        if (apiV3() || j >= 28)
        {
            request("Открытие MEM-AP", 2, DEBUG, INIT_AP, 0);
            ap = true;
        }
        if (jtag)
        {
            int id = littleEndian(request("Чтение JTAG IDCODE", 12, DEBUG, READ_IDCODES), 4);
            if (id == 0 || id == -1)
            {
                throw new IOException("Не получен JTAG IDCODE. Проверьте выводы и поддержку JTAG на адаптере.");
            }
            taps = new String[] {String.format(Locale.ROOT, "JTAG IDCODE 0x%08X", id)};
        }
    }

    /*! \return STLINK-V3P сообщает старший номер 4, сохраняя набор команд API v3. */
    private boolean apiV3()
    {
        return major == 3 || (major == 4 && channel.productId() == 0x3757);
    }

    /*! \brief Прочитать и проверить версию перед первой командой отладки. */
    private void identify() throws IOException
    {
        byte[] raw = exchange(6, GET_VERSION);
        major = (raw[0] & 0xFF) >>> 4;
        j = ((raw[0] & 15) << 2) | ((raw[1] & 0xFF) >>> 6);
        int minor = raw[1] & 0x3F;
        boolean v21 = isV21(channel.productId());
        firmware = "V" + major + "J" + j + (v21 ? "M" : "S") + minor;
        if (isV3(channel.productId()) && apiV3())
        {
            byte[] ext = exchange(12, GET_VERSION_V3);
            major = ext[0] & 0xFF;
            j = ext[2] & 0xFF;
            if (!apiV3() || j == 0)
            {
                throw new IOException("STLINK-V3 не предоставляет интерфейс отладки STM32.");
            }
            firmware = "V" + major + "J" + j + "M" + (ext[3] & 0xFF) + "B" + (ext[4] & 0xFF);
            return;
        }
        if (major != 2 || j < 13 || isV3(channel.productId()))
        {
            throw new IOException("Требуется прошивка ST-Link V2J13 или новее. Получено " + firmware + ".");
        }
        if (v21 && ((j <= 22 && minor == 7) || (j >= 25 && minor >= 7 && minor <= 12)))
        {
            throw new IOException("На этом ST-Link/V2-1 установлена прошивка SWIM для STM8.");
        }
    }

    /*! \brief Завершить оставшийся сеанс программатора до выбора нового интерфейса. */
    private void prepareProbe() throws IOException
    {
        int initial = mode();
        switch (initial)
        {
            case MODE_IDLE:
                return;
            case MODE_DEBUG:
                exchange(0, DEBUG, EXIT_DEBUG);
                break;
            case 0:
                exchange(0, 0xF3, 0x07);
                break;
            case 3:
                exchange(0, 0xF4, 0x01);
                break;
            default:
                throw new IOException("Неизвестный режим ST-Link " + initial + ". Переподключите адаптер.");
        }
        if (mode() != MODE_IDLE)
        {
            throw new IOException("ST-Link занят. Переподключите адаптер и повторите операцию.");
        }
    }

    /*! \return Режим ST-Link, сообщённый самим устройством. */
    private int mode() throws IOException
    {
        return exchange(2, GET_MODE)[0] & 0xFF;
    }

    /*! \brief Выбрать наибольшую доступную частоту, не превышающую запрошенную. */
    private void setClock(boolean jtag, int limit) throws IOException
    {
        if (limit == 0)
        {
            return;
        }
        String action = "Установка частоты";
        if (apiV3())
        {
            int type = jtag ? 1 : 0;
            byte[] data = request("Получение частот", 52, DEBUG, GET_CLOCK_V3, type);
            int frequency = 0;
            for (int i = 0; i < Math.min(10, data[8] & 0xFF); ++i)
            {
                int supported = littleEndian(data, 12 + i * 4);
                if (supported > frequency && supported <= limit)
                {
                    frequency = supported;
                }
            }
            if (frequency != 0)
            {
                request(action, 8, DEBUG, SET_CLOCK_V3, type, 0, frequency, frequency >>> 8, frequency >>> 16, frequency >>> 24);
                firmware += " · " + frequency + " кГц";
                return;
            }
        }
        else if (j < (jtag ? 24 : 22))
        {
            /* В частности, V2J17S4 не поддерживает выбор частоты. */
            firmware += " · штатная частота";
            return;
        }
        else
        {
            for (int[] setting : jtag ? JTAG_CLOCKS : SWD_CLOCKS)
            {
                if (setting[0] <= limit)
                {
                    request(action, 2, DEBUG, jtag ? SET_JTAG_CLOCK : SET_SWD_CLOCK, setting[1], setting[1] >>> 8);
                    firmware += " · " + setting[0] + " кГц";
                    return;
                }
            }
        }
        throw new IOException("ST-Link не поддерживает такую низкую частоту. Выберите более высокую или штатную.");
    }

    /*! \return Версия прошивки и фактическая частота при выборе вручную. */
    @Override
    public String version()
    {
        return firmware;
    }

    /*! \return Единственный идентификатор, предоставленный HLA по JTAG. */
    @Override
    public String[] taps()
    {
        return taps.clone();
    }

    /*! \return Доступно ли аппаратное программирование полусловами. */
    @Override
    public boolean supportsHalfwordWrite()
    {
        return apiV3() || j >= 26;
    }

    /*! \return Напряжение платы по измерению ST-Link в мВ. Ноль означает отсутствие достоверного измерения. */
    double voltageMillivolts() throws IOException
    {
        validate(0, 1);
        byte[] raw = exchange(8, GET_TARGET_VOLTAGE);
        long reference = Integer.toUnsignedLong(littleEndian(raw, 0));
        long adc = Integer.toUnsignedLong(littleEndian(raw, 4));
        if (reference == 0 || adc == 0 || reference == 0xFFFFFFFFL || adc == 0xFFFFFFFFL)
        {
            return 0;
        }
        double voltage = 2400.0 * adc / reference;
        return voltage > 5500 ? 0 : voltage;
    }

    /*! \brief Прерывать операцию между целыми транзакциями, не оставляя адаптер в ожидании данных. */
    private static void checkInterrupted() throws IOException
    {
        if (Thread.currentThread().isInterrupted())
        {
            throw new InterruptedIOException("Обмен ST-Link прерван.");
        }
    }

    /*! \brief Проверить состояние канала и исключить переход через границу адресного пространства. */
    private void validate(int address, int length) throws IOException
    {
        if (!debug || closed || length <= 0 || length > MAX_TRANSFER || Integer.toUnsignedLong(address) + length > 0x100000000L)
        {
            throw new IOException("Неактивный сеанс ST-Link или недопустимый диапазон памяти.");
        }
    }

    /*! \return Число байт до границы автоинкремента MEM-AP без невыравненного доступа к словам. */
    private static int blockSize(int address, int count)
    {
        if ((address & 3) != 0)
        {
            return Math.min(count, 4 - (address & 3));
        }
        if (count < 4)
        {
            return count;
        }
        return Math.min(count & ~3, 1024 - (address & 1023));
    }

    /*! \brief Прочитать блок с проверкой статуса каждой передачи и повтором только при ответе WAIT. */
    @Override
    public byte[] read(int address, int length) throws IOException
    {
        validate(address, length);
        byte[] result = new byte[length];
        for (int offset = 0; offset < length; )
        {
            checkInterrupted();
            int cursor = address + offset;
            int size = blockSize(cursor, length - offset);
            int op = size >= 4 ? READ_32 : size == 2 && (cursor & 1) == 0 && supportsHalfwordWrite() ? READ_16 : READ_8;
            byte[] packet = memoryCommand(op, cursor, size);
            for (int attempt = 0; ; ++attempt)
            {
                /* Ответ 8-битного чтения одного байта всегда содержит второй служебный байт. */
                byte[] data = transfer(packet, Math.max(2, size));
                if (completed(memoryStatus(), attempt, "Чтение памяти", cursor))
                {
                    System.arraycopy(data, 0, result, offset, size);
                    break;
                }
            }
            offset += size;
        }
        return result;
    }

    /*! \brief Записать блок без захвата соседних байт. */
    @Override
    public void write(int address, byte[] data) throws IOException
    {
        writeBlock(address, data, false);
    }

    /*! \brief Выполнить транзакции шириной ровно один байт. */
    @Override
    public void writeBytes(int address, byte[] data) throws IOException
    {
        writeBlock(address, data, true);
    }

    /*! \brief Передать пакет и данные. После неясного результата не дублировать потенциально состоявшуюся запись. */
    private void writeBlock(int address, byte[] data, boolean bytesOnly) throws IOException
    {
        validate(address, data.length);
        for (int offset = 0; offset < data.length; )
        {
            checkInterrupted();
            int cursor = address + offset;
            int remaining = data.length - offset;
            int size = bytesOnly ? Math.min(remaining, 64 - (cursor & 63)) : blockSize(cursor, remaining);
            int op = !bytesOnly && size >= 4 ? WRITE_32 : WRITE_8;
            if (!bytesOnly && size == 2 && (cursor & 1) == 0 && supportsHalfwordWrite())
            {
                op = WRITE_16;
            }
            byte[] part = size == data.length ? data : Arrays.copyOfRange(data, offset, offset + size);
            channel.send(memoryCommand(op, cursor, size), part);
            completed(memoryStatus(), MAX_RETRIES, "Запись памяти", cursor);
            offset += size;
        }
    }

    /*! \return Адресное поле и длина в байтах, AP 0 и CSW по умолчанию. */
    private static byte[] memoryCommand(int op, int address, int length)
    {
        return packet(DEBUG, op, address, address >>> 8, address >>> 16, address >>> 24, length, length >>> 8);
    }

    /*! \return Статус непосредственно предшествующего обращения к памяти. */
    private int memoryStatus() throws IOException
    {
        byte[] status = apiV3() || j >= 15 ? exchange(12, DEBUG, GET_STATUS_EXTENDED) : exchange(2, DEBUG, GET_STATUS);
        return status[0] & 0xFF;
    }

    /*! \brief Повторить безопасную управляющую команду при явном WAIT. */
    private byte[] request(String action, int length, int... fields) throws IOException
    {
        for (int attempt = 0; ; ++attempt)
        {
            byte[] response = exchange(length, fields);
            if (completed(response[0] & 0xFF, attempt, action, null))
            {
                return response;
            }
        }
    }

    /*! \return Успешна ли команда. При повторяемом отказе задержать следующую попытку. */
    private static boolean completed(int status, int attempt, String operation, Integer address) throws IOException
    {
        if (status == STATUS_OK)
        {
            return true;
        }
        if ((status != AP_WAIT && status != DP_WAIT) || attempt >= MAX_RETRIES)
        {
            String where = address == null ? "" : String.format(Locale.ROOT, " по адресу 0x%08X", address);
            throw new IOException(String.format(Locale.ROOT,
                "%s%s. ST-Link вернул 0x%02X. Проверьте питание, линии отладки и защиту МК.", operation, where, status));
        }
        try
        {
            Thread.sleep(2L << attempt);
        }
        catch (InterruptedException exception)
        {
            Thread.currentThread().interrupt();
            throw new InterruptedIOException("Обмен прерван.");
        }
        return false;
    }

    /*! \return Слово протокола с младшим байтом первым. */
    private static int littleEndian(byte[] raw, int offset)
    {
        return ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt(offset);
    }

    /*! \return 16-байтовая команда ST-Link с нулевым заполнением. */
    private static byte[] packet(int... fields)
    {
        byte[] command = new byte[16];
        for (int i = 0; i < fields.length; ++i)
        {
            command[i] = (byte)fields[i];
        }
        return command;
    }

    /*! \return Ответ одной команды общей конфигурации. */
    private byte[] exchange(int length, int... fields) throws IOException
    {
        return transfer(packet(fields), length);
    }

    /*! \return Ответ после обязательной проверки длины. */
    private byte[] transfer(byte[] command, int length) throws IOException
    {
        byte[] reply = channel.exchange(command, length);
        if (reply.length != length)
        {
            throw new IOException("ST-Link вернул " + reply.length + " из " + length + " байт. Повторите операцию.");
        }
        return reply;
    }

    /*! \brief Освободить MEM-AP и USB даже после ошибки адресной операции. */
    @Override
    public void close() throws IOException
    {
        if (closed)
        {
            return;
        }
        closed = true;
        try
        {
            try
            {
                if (ap)
                {
                    /* Для прошивки V2J28 возвращаемый при закрытии AP статус недостоверен. */
                    byte[] response = exchange(2, DEBUG, CLOSE_AP, 0);
                    if (apiV3() || j >= 29)
                    {
                        completed(response[0] & 0xFF, MAX_RETRIES, "Закрытие MEM-AP", null);
                    }
                }
            }
            finally
            {
                if (debug)
                {
                    exchange(0, DEBUG, EXIT_DEBUG);
                }
            }
        }
        finally
        {
            channel.close();
        }
    }
}
