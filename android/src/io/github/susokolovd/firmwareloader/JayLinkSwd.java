/*!
 * \file JayLinkSwd.java
 * \brief Пакеты Serial Wire Debug на программируемом канале J-Link.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.Locale;

/*! \brief Транспорт SWD для однокристальной линии Cortex-M. */
final class JayLinkSwd implements AdiMemory.Bus
{
    private static final int CLOCKS = 54;
    private final JayLinkDevice device;
    private int responseOffset;

    /*! \brief Выбрать SWD по SWJ без сброса ядра и проверить ответ DPIDR с паритетом. */
    JayLinkSwd(JayLinkDevice device) throws IOException
    {
        this.device = device;
        AdiBits line = new AdiBits();
        line.repeat(true, true, 56);
        line.append(-1, 0xE79E, 16);
        line.repeat(true, true, 56);
        line.append(-1, 0, 8);
        device.shift(line);

        AdiBits request = new AdiBits();
        append(request, false, true, 0, 0);
        byte[] response = device.shift(request);
        /* J-Link обычно возвращает ACK уже в первом такте ввода. Проверяем также отдельный такт разворота. */
        for (int start = 8; start <= 9; ++start)
        {
            int ack = AdiBits.get(response, start, 3);
            int id = AdiBits.get(response, start + 3, 32);
            int parity = AdiBits.get(response, start + 35, 1);
            if (ack == 1 && (id & 0xFFF) == 0x477 && parity == (Integer.bitCount(id) & 1))
            {
                responseOffset = start;
                return;
            }
        }
        throw new IOException("Нет корректного DPIDR ARM. Проверьте питание, VTref, SWDIO, SWCLK и частоту SWD.");
    }

    /*! \brief Сформировать запрос, разворот шины, полезные данные и восемь тактов простоя. */
    private static void append(AdiBits bits, boolean ap, boolean read, int register, int value)
    {
        int payload = (ap ? 1 : 0) | (read ? 2 : 0) | (register & 12);
        int header = 0x81 | (payload << 1) | ((Integer.bitCount(payload) & 1) << 5);
        bits.append(-1, header, 8);
        if (read)
        {
            bits.repeat(false, false, 38);
        }
        else
        {
            bits.append(0, 0, 5);
            bits.append(-1, value, 32);
            bits.append(1, Integer.bitCount(value) & 1, 1);
        }
        bits.append(-1, 0, 8);
    }

    /*! \brief Проверить ACK и при чтении бит паритета. */
    private int result(byte[] data, int index, boolean read) throws IOException
    {
        int offset = index * CLOCKS + responseOffset;
        int ack = AdiBits.get(data, offset, 3);
        if (ack == 2)
        {
            throw new AdiMemory.Overrun("SWD WAIT. Прерван обмен " + (index + 1) + ". Уменьшите частоту и проверьте питание.");
        }
        if (ack != 1)
        {
            String name = ack == 4 ? "FAULT" : "нет ответа";
            throw new IOException(String.format(Locale.ROOT, "SWD %s. ACK 0x%X, обмен %d. Проверьте частоту и питание.", name, ack, index + 1));
        }
        if (!read)
        {
            return 0;
        }
        int value = AdiBits.get(data, offset + 3, 32);
        if (AdiBits.get(data, offset + 35, 1) != (Integer.bitCount(value) & 1))
        {
            throw new IOException("Ошибка чётности SWD. Уменьшите частоту и проверьте соединение.");
        }
        return value;
    }

    /*! \brief Завершить отложенное чтение AP через RDBUFF и проверить состояние DP. Записи блоком не повторяются. */
    @Override
    public int[] access(boolean ap, boolean read, int register, int[] words) throws IOException
    {
        AdiBits bits = new AdiBits();
        for (int value : words)
        {
            append(bits, ap, read, register, value);
        }
        if (ap)
        {
            append(bits, false, true, AdiMemory.RDBUFF, 0);
            append(bits, false, true, AdiMemory.CTRL, 0);
        }

        /* WAIT при ORUNDETECT устанавливает STICKYORUN. Повторять такую транзакцию нельзя. */
        byte[] data = device.shift(bits);
        for (int i = 0; i < words.length; ++i)
        {
            int value = result(data, i, read);
            if (read && (!ap || i > 0))
            {
                words[ap ? i - 1 : i] = value;
            }
        }
        if (ap)
        {
            int last = result(data, words.length, true);
            if (read)
            {
                words[words.length - 1] = last;
            }
            AdiMemory.checkStatus(result(data, words.length + 1, true));
        }
        return words;
    }

    /*! \return Название и версия J-Link. */
    @Override
    public String version()
    {
        return device.version();
    }

    /*! \return В SWD нет цепочки TAP. */
    @Override
    public String[] taps()
    {
        return new String[0];
    }

    /*! \brief Освободить J-Link. */
    @Override
    public void close() throws IOException
    {
        device.close();
    }
}
