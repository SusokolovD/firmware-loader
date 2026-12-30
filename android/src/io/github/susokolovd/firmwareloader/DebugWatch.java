/*!
 * \file DebugWatch.java
 * \brief Значения переменных, история наблюдения и экспорт отсчётов.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.List;

/*! \brief Одна переменная и кольцевой буфер последних 4096 отсчётов. */
final class DebugWatch
{
    static final int CAPACITY = 4096;
    static final int MAX_WATCHES = 128;
    final int address;
    final int type;
    int condition = -1;
    int threshold;
    private final long[] times = new long[CAPACITY];
    private final int[] values = new int[CAPACITY];
    private int next;
    int count;
    boolean fresh;

    /*! \brief Сохранить выровненный адрес после проверки по карте МК. */
    DebugWatch(DebugData map, int address, int type) throws IOException
    {
        if (type < 0 || type >= DebugData.TYPES.length)
        {
            throw new IOException("Неизвестный тип наблюдения.");
        }
        map.check(address, DebugData.width(type), false);
        this.address = address;
        this.type = type;
    }

    /*! \brief Считать выбранные значения в отдельный массив, исключая частичное обновление. */
    static int[] sample(ProbeLink link, DebugData map, List<DebugWatch> watches) throws IOException
    {
        int[] result = new int[watches.size()];
        for (int i = 0; i < watches.size(); ++i)
        {
            DebugWatch watch = watches.get(i);
            int width = DebugData.width(watch.type);
            map.check(watch.address, width, false);
            result[i] = DebugData.bits(DebugData.read(link, watch.address, width), 0, watch.type);
        }
        return result;
    }

    /*! \return Сработало ли условие при добавлении нового отсчёта. */
    boolean append(long time, int value)
    {
        boolean triggered = condition >= 0 && (condition < 4 || count > 0) && DebugData.matches(type, value, last(), condition, threshold);
        times[next] = time;
        values[next] = value;
        fresh = true;
        next = (next + 1) % CAPACITY;
        count = Math.min(CAPACITY, count + 1);
        return triggered;
    }

    /*! \return Последние биты переменной либо 0, если ещё нет данных. */
    int last()
    {
        return values[(next + CAPACITY - 1) % CAPACITY];
    }

    /*! \return Данные в прямом хронологическом порядке для графика. */
    double[] series(int limit)
    {
        int length = Math.min(count, limit);
        double[] result = new double[length];
        for (int i = 0; i < length; ++i)
        {
            result[i] = DebugData.number(type, values[(next + CAPACITY - length + i) % CAPACITY]);
        }
        return result;
    }

    /*! \return Условие срабатывания без изменения состояния ядра. */
    String rule()
    {
        if (condition < 0)
        {
            return "Без условия";
        }
        return DebugData.CONDITIONS[condition] + (condition < 4 ? " " + DebugData.display(type, threshold) : "");
    }

    /*! \return Все сохранённые отсчёты выбранной переменной в UTF-8. */
    byte[] csv()
    {
        StringBuilder text = new StringBuilder("unix_ms,address,type,value\n");
        String label = "," + DebugData.hex(address) + "," + DebugData.TYPES[type] + ",";
        for (int i = 0; i < count; ++i)
        {
            int index = (next + CAPACITY - count + i) % CAPACITY;
            text.append(times[index]).append(label).append(DebugData.display(type, values[index])).append('\n');
        }
        return text.toString().getBytes(StandardCharsets.UTF_8);
    }

    /*! \brief Перед записью проверить, что значение не менялось с последнего чтения. */
    void write(ProbeLink link, DebugData map, int old, int value) throws IOException
    {
        int width = DebugData.width(type);
        map.check(address, width, true);
        CortexDebug.checkCore(link);
        CortexDebug.requireHalted(link);
        if (DebugData.bits(DebugData.read(link, address, width), 0, type) != old)
        {
            throw new IOException("Переменная изменилась. Сначала обновите значение.");
        }
        link.write(address, DebugData.encode(type, value));
        if (DebugData.bits(DebugData.read(link, address, width), 0, type) != value)
        {
            throw new IOException("Контрольное чтение ОЗУ не совпало.");
        }
    }
}
