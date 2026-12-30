/*!
 * \file JayLinkDevice.java
 * \brief Команды J-Link для выбора транспорта и тактирования линий JTAG/SWD.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.Locale;

/*! \brief Передача битовых последовательностей J-Link без управления RESET или питанием платы. */
final class JayLinkDevice implements JtagPort.Pins
{
    private static final int CAP_HARDWARE = 1 << 1;
    private static final int CAP_MEMORY = 1 << 11;
    private static final int CAP_SELECT = 1 << 17;
    private static final int CAP_REGISTER = 1 << 27;
    private final AdiTransport usb;
    private final boolean swd;
    private boolean statusByte;
    private String version;
    private int maxBytes;
    private int registration = -1;

    /*! \brief Открыть экземпляр, выбранный Android. При ошибке освободить уже выделенные ресурсы. */
    JayLinkDevice(AdiTransport usb, boolean swd, int speedKhz) throws IOException
    {
        this.usb = usb;
        this.swd = swd;
        try
        {
            configure(speedKhz);
        }
        catch (IOException | RuntimeException error)
        {
            try
            {
                close();
            }
            catch (IOException secondary)
            {
                error.addSuppressed(secondary);
            }
            throw error;
        }
    }

    /*! \brief Запросить возможности конкретного J-Link и выбрать доступный для него интерфейс. */
    private void configure(int speedKhz) throws IOException
    {
        int speed = speedKhz == 0 ? 1000 : speedKhz;
        if (speed < 1 || speed > 30000)
        {
            throw new IOException("Для J-Link укажите частоту от 1 до 30000 кГц.");
        }
        int capabilities = query(0xE8);
        if (capabilities == -1)
        {
            throw new IOException("Некорректный ответ J-Link на запрос возможностей.");
        }

        int hardware = (capabilities & CAP_HARDWARE) != 0 ? query(0xF0) : 0;
        int major = hardware / 10000 % 100;
        int minor = hardware / 100 % 100;
        String suffix = major > 0 ? String.format(Locale.ROOT, " V%d.%02d", major, minor) : "";
        version = "J-Link" + suffix + (swd ? " · SWD" : " · JTAG") + " · " + speed + " кГц";

        if ((capabilities & CAP_REGISTER) != 0)
        {
            connection(true);
        }
        boolean selectable = (capabilities & CAP_SELECT) != 0;
        if (selectable)
        {
            int interfaces = query(0xC7, 0xFF);
            int index = swd ? 1 : 0;
            if ((interfaces & (1 << index)) == 0)
            {
                throw new IOException(swd ? "Этот J-Link не поддерживает SWD." : "Этот J-Link не поддерживает JTAG.");
            }
            query(0xC7, index);
        }
        else if (swd)
        {
            throw new IOException("Этот J-Link не сообщил о поддержке SWD. Попробуйте JTAG.");
        }
        statusByte = swd || major >= 5 || selectable;
        int free = (capabilities & CAP_MEMORY) != 0 ? query(0xD4) : 1024;
        if (free < 80)
        {
            throw new IOException("J-Link не подтвердил наличие свободного буфера.");
        }
        /* В одном фрагменте SWD помещается целое число групп по 4 транзакции по 54 такта. */
        maxBytes = swd ? Math.min(216, ((free - 16) / 54) * 27) : Math.min(60, (free - 16) / 2);
        usb.send(new byte[] {0x05, (byte)speed, (byte)(speed >>> 8)});
    }

    /*! \brief Регистрация USB-соединения на моделях с таблицей подключений. */
    private void connection(boolean create) throws IOException
    {
        byte[] command = new byte[14];
        command[0] = 0x09;
        command[1] = create ? (byte)0x64 : (byte)0x65;
        if (!create)
        {
            command[12] = (byte)registration;
            command[13] = (byte)(registration >>> 8);
        }
        usb.send(command);
        byte[] reply = new byte[512];
        receive(reply, 0, 76);
        int handle = AdiBits.get(reply, 0, 16);
        int count = AdiBits.get(reply, 16, 16);
        int stride = AdiBits.get(reply, 32, 16);
        int info = AdiBits.get(reply, 48, 16);
        if (stride != 16 || count > 31 || 8 + count * stride + info > reply.length)
        {
            throw new IOException("J-Link вернул некорректный список сеансов.");
        }
        int length = 8 + count * stride + info;
        if (length > 76)
        {
            receive(reply, 76, length - 76);
        }
        if (create)
        {
            for (int i = 0; handle != 0 && i < count; ++i)
            {
                if (AdiBits.get(reply, (8 + stride * i + 10) * 8, 16) == handle)
                {
                    registration = handle;
                    return;
                }
            }
            throw new IOException("J-Link не выдал сеанс. Закройте другие программы отладки.");
        }
    }

    /*! \return 32-разрядное значение J-Link в порядке little-endian. */
    private int query(int... fields) throws IOException
    {
        byte[] command = new byte[fields.length];
        for (int i = 0; i < command.length; ++i)
        {
            command[i] = (byte)fields[i];
        }
        usb.send(command);
        byte[] reply = new byte[4];
        receive(reply, 0, reply.length);
        return AdiBits.get(reply, 0, 32);
    }

    /*! \brief Принять полный ответ, включая случай отдельного USB-пакета со статусом. */
    private void receive(byte[] result, int offset, int count) throws IOException
    {
        int empty = 0;
        while (count > 0)
        {
            int received = usb.receive(result, offset, count);
            if (received < 0 || received > count || (received == 0 && ++empty > 2))
            {
                throw new IOException("Неполный USB-ответ от J-Link.");
            }
            offset += received;
            count -= received;
        }
    }

    /*! \brief Выполнить поток тактов JTAG2, JTAG3 или SWDIO, проверить статус каждого фрагмента. */
    @Override
    public byte[] shift(AdiBits bits) throws IOException
    {
        int size = (bits.length + 7) >>> 3;
        byte[] response = new byte[size];
        for (int pos = 0; pos < size; pos += maxBytes)
        {
            AdiMemory.checkCancellation();
            int bytes = Math.min(maxBytes, size - pos);
            int length = Math.min(bytes * 8, bits.length - pos * 8);
            byte[] command = new byte[4 + bytes * 2];
            command[0] = statusByte ? (byte)0xCF : (byte)0xCE;
            command[2] = (byte)length;
            command[3] = (byte)(length >>> 8);
            System.arraycopy(bits.control, pos, command, 4, bytes);
            System.arraycopy(bits.data, pos, command, 4 + bytes, bytes);
            usb.send(command);
            byte[] reply = new byte[bytes + (statusByte ? 1 : 0)];
            receive(reply, 0, reply.length);
            if (statusByte && reply[bytes] != 0)
            {
                throw new IOException(String.format(Locale.ROOT, "J-Link отклонил обмен. Код 0x%02X.", reply[bytes] & 255));
            }
            System.arraycopy(reply, 0, response, pos, bytes);
        }
        return response;
    }

    /*! \return Описание и выбранный режим J-Link. */
    @Override
    public String version()
    {
        return version;
    }

    /*! \brief Завершить регистрацию USB, даже если операция с платой прервалась. */
    @Override
    public void close() throws IOException
    {
        boolean interrupted = Thread.interrupted();
        try
        {
            if (registration >= 0)
            {
                connection(false);
            }
        }
        finally
        {
            registration = -1;
            try
            {
                usb.close();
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
}
