/*!
 * \file AdiBits.java
 * \brief Упаковка тактов SWD и JTAG в порядке передачи по проводу.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.util.Arrays;

/*! \brief Пары SWDIO с направлением или TMS с TDI. Младший бит передаётся первым. */
final class AdiBits
{
    byte[] control = new byte[32];
    byte[] data = new byte[32];
    int length;

    /*! \brief Записать не более 32 тактов из младших разрядов двух слов. */
    void append(int levels, int bits, int count)
    {
        if (count < 0 || count > 32)
        {
            throw new IllegalArgumentException("Число тактов вне диапазона 0…32.");
        }
        if (length + count > control.length * 8)
        {
            control = Arrays.copyOf(control, control.length * 2);
            data = Arrays.copyOf(data, data.length * 2);
        }
        for (int i = 0; i < count; ++i, ++length)
        {
            int mask = 1 << (length & 7);
            if (((levels >>> i) & 1) != 0)
            {
                control[length >>> 3] |= (byte)mask;
            }
            if (((bits >>> i) & 1) != 0)
            {
                data[length >>> 3] |= (byte)mask;
            }
        }
    }

    /*! \brief Выдать постоянные уровни нужное количество тактов. */
    void repeat(boolean controlHigh, boolean dataHigh, int count)
    {
        while (count > 0)
        {
            int size = Math.min(32, count);
            append(controlHigh ? -1 : 0, dataHigh ? -1 : 0, size);
            count -= size;
        }
    }

    /*! \return От 1 до 32 разрядов с произвольным начальным смещением. */
    static int get(byte[] source, int first, int count)
    {
        int value = 0;
        for (int i = 0; i < count; ++i)
        {
            int index = first + i;
            value |= ((source[index >>> 3] >>> (index & 7)) & 1) << i;
        }
        return value;
    }
}
