/*!
 * \file FtdiMpsse.java
 * \brief MPSSE на канале A программаторов Olimex ARM-USB-TINY-H и Embedded FlashPro5.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.ByteArrayOutputStream;
import java.io.IOException;

/*! \brief Тактирование JTAG и получение TDO по USB через FT2232H или FT4232H. */
final class FtdiMpsse implements JtagPort.Pins
{
    private static final int CLOCK_BYTES = 0x39;
    private static final int CLOCK_BITS = 0x3B;
    private static final int CLOCK_TMS = 0x6B;
    private final AdiTransport usb;
    private final int actualKhz;
    private final String model;

    /*! \brief Настроить канал A, запретить управление сбросом и проверить синхронизацию процессора команд. */
    FtdiMpsse(AdiTransport usb, int speedKhz, boolean embedded) throws IOException
    {
        this.usb = usb;
        model = embedded ? "Embedded FlashPro5" : "Olimex ARM-USB-TINY-H";
        int speed = speedKhz == 0 ? 1000 : speedKhz;
        if (speed < 1 || speed > 30000)
        {
            throw new IOException("Для FTDI укажите частоту JTAG от 1 до 30000 кГц.");
        }
        int divider = (30000 + speed - 1) / speed - 1;
        actualKhz = 30000 / (divider + 1);
        usb.control(0x09, 2);
        usb.control(0x0B, 0x020B);
        usb.control(0x00, 1);
        usb.control(0x00, 2);
        /* Отдельные схемы выводов. У Olimex OE линии nSRST равен нулю, у встроенного FlashPro5 nTRST удерживается высоким. */
        int levels = embedded ? 0x0018 : 0x0808;
        int direction = embedded ? 0xFDFB : 0x0A1B;
        usb.send(new byte[] {
            (byte)0x8A, (byte)0x97, (byte)0x8D, (byte)0x85,
            (byte)0x80, (byte)levels, (byte)direction, (byte)0x82, (byte)(levels >>> 8), (byte)(direction >>> 8),
            (byte)0x86, (byte)divider, (byte)(divider >>> 8),
            (byte)0xAA, (byte)0x87
        });
        byte[] response = readPayload(2);
        if ((response[0] & 255) != 0xFA || (response[1] & 255) != 0xAA)
        {
            throw new IOException("Нет подтверждения MPSSE на канале A " + model + ".");
        }
    }

    /*! \brief Снять статус каждого USB-пакета, включая отдельные посылки FTDI без полезных данных. */
    private byte[] readPayload(int length) throws IOException
    {
        int packetSize = usb.packetSize();
        if (packetSize < 3 || packetSize > 1024)
        {
            throw new IOException("Неизвестный размер пакета FTDI.");
        }
        byte[] packet = new byte[packetSize];
        byte[] result = new byte[length];
        int offset = 0;
        long start = System.nanoTime();
        while (offset < length)
        {
            AdiMemory.checkCancellation();
            int received = usb.receive(packet, 0, packet.length);
            if (received < 2 || received > packet.length || received - 2 > length - offset)
            {
                throw new IOException("Нарушена длина ответа FTDI.");
            }
            if ((packet[1] & 0x1E) != 0)
            {
                throw new IOException("Ошибка входного канала FTDI. Проверьте подключение " + model + ".");
            }
            if (System.nanoTime() - start > 2500000000L)
            {
                throw new IOException("Истекло время ожидания TDO от " + model + ".");
            }
            System.arraycopy(packet, 2, result, offset, received - 2);
            offset += received - 2;
        }
        return result;
    }

    /*! \brief Отправить TMS с постоянным TDI. На FT2232H используем не более шести тактов одной команды TMS. */
    private static int tms(AdiBits bits, int pos, ByteArrayOutputStream command, ByteArrayOutputStream lengths)
    {
        int tdi = AdiBits.get(bits.data, pos, 1);
        int n = 1;
        while (n < 6 && pos + n < bits.length && AdiBits.get(bits.control, pos + n - 1, 1) != 0 && AdiBits.get(bits.data, pos + n, 1) == tdi)
        {
            ++n;
        }
        int pattern = AdiBits.get(bits.control, pos, n);
        pattern |= AdiBits.get(bits.control, pos + n - 1, 1) << n;
        command.write(CLOCK_TMS);
        command.write(n - 1);
        command.write(pattern | (tdi << 7));
        lengths.write(n);
        return n;
    }

    /*! \brief Упаковать участок TMS=0 в команду байтов и при необходимости остаток из 1…7 бит. */
    private static void payload(AdiBits bits, int pos, int count, ByteArrayOutputStream command, ByteArrayOutputStream lengths)
    {
        int bytes = count / 8;
        if (bytes != 0)
        {
            command.write(CLOCK_BYTES);
            command.write(bytes - 1);
            command.write((bytes - 1) >>> 8);
            for (int i = 0; i < bytes; ++i)
            {
                command.write(AdiBits.get(bits.data, pos + 8 * i, 8));
                lengths.write(8);
            }
        }
        int remainder = count % 8;
        if (remainder != 0)
        {
            command.write(CLOCK_BITS);
            command.write(remainder - 1);
            command.write(AdiBits.get(bits.data, pos + 8 * bytes, remainder));
            lengths.write(remainder);
        }
    }

    /*! \brief Считать TDO, восстановив порядок битов и выравнивание коротких ответов MPSSE по старшему краю. */
    @Override
    public byte[] shift(AdiBits bits) throws IOException
    {
        ByteArrayOutputStream command = new ByteArrayOutputStream();
        ByteArrayOutputStream lengths = new ByteArrayOutputStream();
        int pos = 0;
        while (pos < bits.length)
        {
            if (pos == 0 || AdiBits.get(bits.control, pos - 1, 2) != 0)
            {
                pos += tms(bits, pos, command, lengths);
            }
            else
            {
                int first = pos;
                while (pos < bits.length && AdiBits.get(bits.control, pos, 1) == 0)
                {
                    ++pos;
                }
                payload(bits, first, pos - first, command, lengths);
            }
        }
        command.write(0x87);
        usb.send(command.toByteArray());
        byte[] response = readPayload(lengths.size());
        byte[] widths = lengths.toByteArray();
        byte[] result = new byte[(bits.length + 7) >>> 3];
        int position = 0;
        for (int i = 0; i < response.length; ++i)
        {
            int value = (response[i] & 255) >>> (8 - widths[i]);
            for (int j = 0; j < widths[i]; ++j, ++position)
            {
                result[position >>> 3] |= (byte)(((value >>> j) & 1) << (position & 7));
            }
        }
        return result;
    }

    /*! \return Модель программатора и частота, фактически заданная делителем. */
    @Override
    public String version()
    {
        return model + " · JTAG · " + actualKhz + " кГц";
    }

    /*! \brief Освободить USB-канал. */
    @Override
    public void close() throws IOException
    {
        usb.close();
    }
}
