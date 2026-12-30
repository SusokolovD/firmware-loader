/*!
 * \file CortexPoints.java
 * \brief Аппаратные точки FPB, DWT и перехват HardFault на Cortex-M3/M4.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;

/*! \brief Изменяются лишь свободные слоты и только при остановленном ядре. */
final class CortexPoints
{
    private static final int FP_CTRL = 0xE0002000;
    private static final int DWT_CTRL = 0xE0001000;
    private static final int DEMCR = 0xE000EDFC;
    private static final int HARDERR = 1 << 10;
    private static final int TRCENA = 1 << 24;

    /*! \brief Одна точка и исходное содержимое выбранного слота. */
    static final class Point
    {
        final String label;
        final int register;
        final int match;
        final int old;
        int oldAddress;
        int oldMask;
        int address;
        int mask;

        /*! \brief Зафиксировать состояние до активации компаратора. */
        Point(String label, int register, int match, int old)
        {
            this.label = label;
            this.register = register;
            this.match = match;
            this.old = old;
        }

        /*! \return Регистром управления служит DWT_FUNCTIONn. */
        boolean watch()
        {
            return register >= DWT_CTRL && register < FP_CTRL;
        }

        /*! \brief Отказаться от перезаписи точки, которая была изменена извне. */
        boolean ours(ProbeLink link) throws IOException
        {
            if (register == DEMCR)
            {
                return (demcr(link) & HARDERR) != 0;
            }
            int value = link.read32(register);
            if (watch())
            {
                /* MATCHED и LNK1ENA доступны только для чтения. */
                return (value & 0xFFDFF) == match && link.read32(register - 8) == address && link.read32(register - 4) == mask;
            }
            return value == match;
        }
    }

    private final List<Point> active = new CopyOnWriteArrayList<>();
    private boolean fpEnabled;
    private boolean traceEnabled;

    /*! \return Состояние DEMCR для аккуратного изменения служебных битов. */
    private static int demcr(ProbeLink link) throws IOException
    {
        int value = link.read32(DEMCR);
        if (value == -1)
        {
            throw new IOException("Недостоверный ответ DEMCR.");
        }
        return value;
    }

    /*! \return Копия списка для отображения в потоке Android. */
    List<Point> items()
    {
        return new ArrayList<>(active);
    }

    /*! \brief Запретить дублирование одной и той же точки. */
    private void checkNew(ProbeLink link, String label) throws IOException
    {
        CortexDebug.checkCore(link);
        CortexDebug.requireHalted(link);
        for (Point item : active)
        {
            if (item.label.equals(label))
            {
                throw new IOException("Такая точка уже добавлена.");
            }
        }
    }

    /*! \return Число компараторов инструкций без компараторов литералов. */
    private static int codeSlots(int control) throws IOException
    {
        int count = ((control >>> 4) & 15) | ((control >>> 8) & 0x70);
        if (count < 1 || (control >>> 28) > 1)
        {
            throw new IOException("FPB отсутствует или его версия не поддерживается.");
        }
        return count;
    }

    /*! \brief Включить свободную точку на инструкцию Thumb без изменения кода во Flash. */
    synchronized void breakpoint(ProbeLink link, DebugData map, int address) throws IOException
    {
        map.check(address, 2, false);
        String label = "FPB  " + DebugData.hex(address);
        checkNew(link, label);
        int control = link.read32(FP_CTRL);
        int count = codeSlots(control);
        boolean first = (control >>> 28) == 0;
        if (first && DebugData.u32(address) >= 0x20000000L)
        {
            throw new IOException("FPB версии 1 поддерживает только адреса до 0x1FFFFFFF.");
        }
        int match = first ? (address & ~3) | ((address & 2) == 0 ? 0x40000000 : 0x80000000) | 1 : address | 1;
        Point point = null;
        for (int i = 0; i < count; ++i)
        {
            int register = FP_CTRL + 8 + 4 * i;
            int current = link.read32(register);
            if ((current & 1) == 0 && point == null)
            {
                point = new Point(label, register, match, current);
            }
            if (current == match || ((current & 1) != 0 && (control & 1) == 0))
            {
                throw new IOException("Обнаружена точка другого отладчика. Её настройки сохранены.");
            }
        }
        if (point == null)
        {
            throw new IOException("Нет свободных компараторов FPB.");
        }
        if ((control & 1) == 0)
        {
            link.write32(FP_CTRL, 3);
            if ((link.read32(FP_CTRL) & 1) == 0)
            {
                throw new IOException("Не удалось включить FPB.");
            }
            fpEnabled = true;
        }
        activate(link, point);
    }

    /*! \brief Настроить остановку на записи процессора в выровненный диапазон ОЗУ. */
    synchronized void watchpoint(ProbeLink link, DebugData map, int address, int size) throws IOException
    {
        if (size != 1 && size != 2 && size != 4)
        {
            throw new IOException("Для DWT нужны 8, 16 или 32 бита.");
        }
        map.check(address, size, true);
        String label = "DWT  " + DebugData.hex(address) + "  ·  " + (size * 8) + " бит";
        checkNew(link, label);
        int control = demcr(link);
        if ((control & TRCENA) == 0)
        {
            link.write32(DEMCR, control | TRCENA);
            if ((demcr(link) & TRCENA) == 0)
            {
                throw new IOException("Блок DWT не включился.");
            }
            traceEnabled = true;
        }
        try
        {
            int dwt = link.read32(DWT_CTRL);
            if (dwt == -1)
            {
                throw new IOException("Недостоверный ответ DWT_CTRL.");
            }
            int count = dwt >>> 28;
            for (int i = 0; i < count; ++i)
            {
                int function = DWT_CTRL + 0x28 + 16 * i;
                int previous = link.read32(function);
                if ((previous & 15) != 0)
                {
                    continue;
                }
                Point point = new Point(label, function, 6, previous);
                point.address = address;
                point.mask = Integer.numberOfTrailingZeros(size);
                point.oldAddress = link.read32(function - 8);
                point.oldMask = link.read32(function - 4);
                activate(link, point);
                return;
            }
            throw new IOException("Нет свободных компараторов DWT.");
        }
        catch (IOException error)
        {
            restoreControls(link);
            throw error;
        }
    }

    /*! \brief Запросить остановку ядра на входе в HardFault без замены вектора. */
    synchronized void catchFault(ProbeLink link) throws IOException
    {
        String label = "Перехват HardFault";
        checkNew(link, label);
        int value = demcr(link);
        if ((value & HARDERR) != 0)
        {
            throw new IOException("Перехват HardFault уже включён.");
        }
        activate(link, new Point(label, DEMCR, value | HARDERR, value));
    }

    /*! \brief Проверить запись и при отказе вернуть ранее свободный слот в исходное состояние. */
    private void activate(ProbeLink link, Point point) throws IOException
    {
        try
        {
            if (point.watch())
            {
                link.write32(point.register - 8, point.address);
                link.write32(point.register - 4, point.mask);
                if (link.read32(point.register - 4) != point.mask)
                {
                    throw new IOException("DWT не принял размер области.");
                }
            }
            link.write32(point.register, point.match);
            if (!point.ours(link))
            {
                throw new IOException("Не удалось подтвердить установку точки.");
            }
            active.add(point);
        }
        catch (IOException error)
        {
            try
            {
                restore(link, point);
                restoreControls(link);
            }
            catch (IOException failed)
            {
                throw new IOException("Связь прервалась. Проверьте состояние точек перед запуском ядра.", error);
            }
            throw error;
        }
    }

    /*! \brief Восстановить компаратор или только принадлежащий нам бит DEMCR. */
    private static void restore(ProbeLink link, Point point) throws IOException
    {
        if (point.register == DEMCR)
        {
            link.write32(DEMCR, demcr(link) & ~HARDERR);
            return;
        }
        link.write32(point.register, point.old);
        if (point.watch())
        {
            link.write32(point.register - 8, point.oldAddress);
            link.write32(point.register - 4, point.oldMask);
        }
    }

    /*! \brief Снять только точку из данного сеанса и не затронуть чужие слоты. */
    synchronized void remove(ProbeLink link, Point point) throws IOException
    {
        CortexDebug.checkCore(link);
        CortexDebug.requireHalted(link);
        if (!active.contains(point) || !point.ours(link))
        {
            active.remove(point);
            throw new IOException("Настройки точки уже изменились. Слот оставлен без изменений.");
        }
        restore(link, point);
        if (point.ours(link))
        {
            throw new IOException("Точка остаётся активной.");
        }
        active.remove(point);
        restoreControls(link);
    }

    /*! \brief Вернуть включённые нами блоки только при отсутствии занятых слотов. */
    private void restoreControls(ProbeLink link) throws IOException
    {
        if (fpEnabled)
        {
            int count = codeSlots(link.read32(FP_CTRL));
            boolean occupied = false;
            for (int i = 0; i < count; ++i)
            {
                occupied |= (link.read32(FP_CTRL + 8 + i * 4) & 1) != 0;
            }
            if (!occupied)
            {
                link.write32(FP_CTRL, 2);
                fpEnabled = false;
            }
        }
        if (traceEnabled)
        {
            int dwt = link.read32(DWT_CTRL);
            if (dwt == -1)
            {
                throw new IOException("Недостоверный ответ DWT_CTRL. Проверьте DEMCR перед запуском ядра.");
            }
            int count = dwt >>> 28;
            boolean occupied = false;
            for (int i = 0; i < count; ++i)
            {
                occupied |= (link.read32(DWT_CTRL + 0x28 + i * 16) & 15) != 0;
            }
            if (!occupied)
            {
                link.write32(DEMCR, demcr(link) & ~TRCENA);
                traceEnabled = false;
            }
        }
    }
}
