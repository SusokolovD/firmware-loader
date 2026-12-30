/*!
 * \file JtagPort.java
 * \brief Обнаружение цепочки JTAG и обмен с выбранным JTAG-DP Cortex-M.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.Closeable;
import java.io.IOException;
import java.util.Arrays;
import java.util.Locale;

/*! \brief Общая реализация JTAG для адаптеров J-Link и FTDI. Нулевой индекс находится у TDO. */
final class JtagPort implements AdiMemory.Bus
{
    /*! \brief Канал необработанных тактов JTAG, общий транспорт для обоих адаптеров. */
    interface Pins extends Closeable
    {
        /*! \return Считанные биты TDO по числу тактов TMS/TDI. */
        byte[] shift(AdiBits bits) throws IOException;

        /*! \return Описание адаптера. */
        String version();
    }

    private static final int MAX_TAPS = 16;
    private static final int MAX_IR = MAX_TAPS * 32;
    private static final int DPACC = 0xA;
    private static final int APACC = 0xB;
    private static final int IDCODE = 0xE;
    private final Pins pins;
    private final int[] ids;
    private final int index;
    private final int irLength;
    private final int irOffset;
    private boolean primed;

    /*! \brief Выбрать единственный или явно заданный отладочный TAP и сверить IDCODE до доступа к AP. */
    JtagPort(Pins pins, int requested) throws IOException
    {
        this.pins = pins;
        ids = identify(pins);
        index = choose(ids, requested);
        AdiBits ir = new AdiBits();
        int start = begin(ir, true);
        /* Единицы переводят все TAP в BYPASS. Единственный ноль измеряет длину всего IR. */
        ir.repeat(false, true, MAX_IR);
        ir.append(0, 0, 1);
        ir.repeat(false, true, MAX_IR);
        end(ir, 0);
        byte[] response = pins.shift(ir);
        int length = 0;
        while (length <= MAX_IR && AdiBits.get(response, start + MAX_IR + length, 1) != 0)
        {
            ++length;
        }
        if (length < 2 * ids.length || length > MAX_IR)
        {
            throw new IOException("Не удалось измерить длину IR цепочки JTAG.");
        }
        irLength = length;
        irOffset = findOffset();
        if (AdiBits.get(response, start + irOffset, 2) != 1)
        {
            throw new IOException("Неверная сигнатура Capture-IR на выбранном TAP.");
        }

        AdiBits check = new AdiBits();
        instruction(check, IDCODE);
        int first = begin(check, false);
        check.repeat(false, false, 32 + ids.length - 1);
        end(check, 0);
        if (AdiBits.get(pins.shift(check), first + index, 32) != ids[index])
        {
            throw new IOException("IDCODE выбранного TAP не совпадает с результатом сканирования.");
        }
    }

    /*! \return Фактический список TAP без подключения к памяти и без автоматического выбора МК. */
    static String[] scan(Pins pins) throws IOException
    {
        return describe(identify(pins));
    }

    /*! \brief Перейти из Run-Test/Idle в Shift-IR или Shift-DR. */
    private static int begin(AdiBits bits, boolean ir)
    {
        bits.append(ir ? 3 : 1, 0, ir ? 4 : 3);
        return bits.length;
    }

    /*! \brief Совместить последний бит данных с выходом из Shift и завершить обновлением регистра. */
    private static void end(AdiBits bits, int idle)
    {
        int last = bits.length - 1;
        bits.control[last >>> 3] |= (byte)(1 << (last & 7));
        bits.append(1, 0, 2);
        bits.repeat(false, false, idle);
    }

    /*! \return IDCODE каждого узла. Ноль обозначает однобитный регистр BYPASS. */
    private static int[] identify(Pins pins) throws IOException
    {
        AdiBits bits = new AdiBits();
        /* Стандартная последовательность SWD-to-JTAG сбрасывает только автомат TAP, без nSRST. */
        bits.repeat(true, false, 56);
        bits.append(0xE73C, 0, 16);
        bits.append(0xFF, 0, 9);
        int offset = begin(bits, false);
        bits.repeat(false, true, 32 * (MAX_TAPS + 1));
        end(bits, 0);

        byte[] result = pins.shift(bits);
        int[] devices = new int[MAX_TAPS];
        for (int count = 0; count <= MAX_TAPS; ++count)
        {
            int id = AdiBits.get(result, offset, 32);
            if (id == -1)
            {
                if (count > 0)
                {
                    return Arrays.copyOf(devices, count);
                }
                break;
            }
            if (count == MAX_TAPS)
            {
                break;
            }
            if ((id & 1) == 0)
            {
                ++offset;
            }
            else
            {
                devices[count] = id;
                offset += 32;
            }
        }
        throw new IOException("Нет стабильной цепочки JTAG. Проверьте TCK, TMS, TDI, TDO, VTref и частоту. Максимум 16 TAP.");
    }

    /*! \return Соответствует ли ID отладочному порту ARM Cortex-M архитектуры ADIv5. */
    private static boolean isArm(int id)
    {
        return (id & 0x0FFFFFFF) == 0x0BA00477;
    }

    /*! \return Является ли видимый узел программируемой логикой семейства A2F. */
    private static boolean isSmartFusion(int id)
    {
        int part = id & 0x0FFFFFFF;
        return part == 0x05A111CF || part == 0x05A131CF || part == 0x07A131CF || part == 0x05B251CF || part == 0x07B251CF;
    }

    /*! \return Известная длина IR либо ноль для узла с неизвестной геометрией. */
    private static int irBits(int id)
    {
        if (isArm(id))
        {
            return 4;
        }
        if (isSmartFusion(id))
        {
            return 8;
        }
        int part = (id >>> 12) & 0xFFF;
        return (id & 0xFFF) == 0x041 && (part == 0x413 || part == 0x410) ? 5 : 0;
    }

    /*! \brief Нумерация совпадает с индексом выбора при открытии сеанса. */
    private static String[] describe(int[] devices)
    {
        String[] result = new String[devices.length];
        for (int i = 0; i < devices.length; ++i)
        {
            int id = devices[i];
            if (id == 0)
            {
                result[i] = "TAP " + i + " · BYPASS";
                continue;
            }
            String name = isArm(id) ? " · ARM JTAG-DP" : isSmartFusion(id) ? " · SmartFusion FPGA" : irBits(id) == 5 ? " · STM32 BS" : "";
            result[i] = String.format(Locale.ROOT, "TAP %d · 0x%08X%s", i, id, name);
        }
        return result;
    }

    /*! \return Индекс выбранного TAP. Несколько портов DAP требуют явного выбора. */
    private static int choose(int[] ids, int index) throws IOException
    {
        if (index < -1 || index >= ids.length)
        {
            throw new IOException("Указанный индекс TAP отсутствует. Повторите сканирование.");
        }
        if (index >= 0 && isArm(ids[index]))
        {
            return index;
        }
        int selected = -1;
        for (int i = 0; i < ids.length; ++i)
        {
            if ((index < 0 || index == i) && isArm(ids[i]))
            {
                if (selected >= 0)
                {
                    throw new IOException("В цепочке несколько ARM JTAG-DP. Выберите нужный TAP по результатам сканирования.");
                }
                selected = i;
            }
        }
        if (selected < 0)
        {
            for (int id : ids)
            {
                if (isSmartFusion(id))
                {
                    throw new IOException("Виден TAP FPGA SmartFusion. Выберите прямое подключение JTAG к MSS Cortex-M3 на плате.");
                }
            }
            throw new IOException("Выбранная цепочка или TAP не содержит поддерживаемого ARM JTAG-DP.");
        }
        return selected;
    }

    /*! \return Сумма длин инструкций в интервале или минус один при неизвестной длине. */
    private int knownLength(int first, int end)
    {
        int count = 0;
        for (int i = first; i < end; ++i)
        {
            int length = irBits(ids[i]);
            if (length == 0)
            {
                return -1;
            }
            count += length;
        }
        return count;
    }

    /*! \brief Для выбора достаточно достоверно знать суммарную длину IR хотя бы с одной стороны выбранного TAP. */
    private int findOffset() throws IOException
    {
        int before = knownLength(0, index);
        int after = knownLength(index + 1, ids.length);
        int left = before >= 0 ? before : irLength - 4 - after;
        int right = irLength - 4 - left;
        if ((before < 0 && after < 0) || (after >= 0 && after != right) || left < 2 * index || right < 2 * (ids.length - index - 1))
        {
            throw new IOException("Не удаётся однозначно определить положение инструкции ARM в цепочке JTAG.");
        }
        return left;
    }

    /*! \brief Отправить инструкцию на выбранный TAP. Остальные получают стандартную инструкцию BYPASS. */
    private void instruction(AdiBits bits, int code)
    {
        begin(bits, true);
        bits.repeat(false, true, irOffset);
        bits.append(0, code, 4);
        bits.repeat(false, true, irLength - irOffset - 4);
        end(bits, 0);
    }

    /*! \return Положение 35-битного ответа на предыдущий APACC или DPACC. */
    private int request(AdiBits bits, boolean read, int register, int value, int idle)
    {
        int offset = begin(bits, false);
        bits.repeat(false, false, index);
        bits.append(0, ((register >>> 1) & 6) | (read ? 1 : 0), 3);
        bits.append(0, value, 32);
        bits.repeat(false, false, ids.length - index - 1);
        end(bits, idle);
        return offset + index;
    }

    /*! \brief Проверить ACK до использования результата. WAIT не разрешает повторить произвольную часть записи. */
    private static void checkAck(byte[] response, int offset) throws IOException
    {
        int ack = AdiBits.get(response, offset, 3);
        if (ack == 1)
        {
            throw new AdiMemory.Overrun("JTAG-DP вернул WAIT. Уменьшите частоту и проверьте состояние МК.");
        }
        if (ack != 2)
        {
            throw new IOException("Некорректный ответ JTAG-DP. Код ACK " + ack + ".");
        }
    }

    /*! \brief Выдать операции последовательно, снять отложенные ответы и проверить накопленные ошибки. */
    @Override
    public int[] access(boolean ap, boolean read, int register, int[] words) throws IOException
    {
        AdiBits bits = new AdiBits();
        int[] offsets = new int[words.length + (ap ? 2 : 1)];
        instruction(bits, ap ? APACC : DPACC);
        for (int i = 0; i < words.length; ++i)
        {
            offsets[i] = request(bits, read, register, words[i], ap ? 8 : 0);
        }
        if (ap)
        {
            instruction(bits, DPACC);
            offsets[words.length] = request(bits, true, AdiMemory.CTRL, 0, 0);
        }
        offsets[offsets.length - 1] = request(bits, true, AdiMemory.RDBUFF, 0, 0);

        byte[] response = pins.shift(bits);
        /* Только самый первый ACK после IDCODE не относится к обмену DP. */
        for (int i = primed ? 0 : 1; i < offsets.length; ++i)
        {
            checkAck(response, offsets[i]);
        }
        primed = true;
        if (ap)
        {
            AdiMemory.checkStatus(AdiBits.get(response, offsets[offsets.length - 1] + 3, 32));
        }
        if (read)
        {
            for (int i = 0; i < words.length; ++i)
            {
                words[i] = AdiBits.get(response, offsets[i + 1] + 3, 32);
            }
        }
        return words;
    }

    /*! \return Описание адаптера и физический номер порта. */
    @Override
    public String version()
    {
        return pins.version() + " · TAP " + index;
    }

    /*! \return Все обнаруженные узлы, включая устройства в BYPASS. */
    @Override
    public String[] taps()
    {
        return describe(ids);
    }

    /*! \brief Освободить ресурсы без управления сигналами сброса. */
    @Override
    public void close() throws IOException
    {
        pins.close();
    }
}
