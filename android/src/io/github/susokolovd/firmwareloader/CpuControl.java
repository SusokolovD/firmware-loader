/*!
 * \file CpuControl.java
 * \brief Явные команды управления Cortex-M3 и Cortex-M4 через системные регистры ARMv7-M.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.io.InterruptedIOException;

/*! \brief Изменение состояния ядра только по запросу операции, требующей управления. */
final class CpuControl
{
    private static final int DHCSR = 0xE000EDF0;
    private static final int AIRCR = 0xE000ED0C;
    private static final int DEBUG_KEY = 0xA05F0000;
    private static final int ENABLE = 1;
    private static final int HALT = 2;
    private static final int STEP = 4;
    private static final int MASK_INTERRUPTS = 8;
    private static final int HALTED = 1 << 17;

    /*! \brief Все операции статические. */
    private CpuControl()
    {
    }

    /*! \brief Проверить ответ отладочного блока. */
    private static int status(ProbeLink link) throws IOException
    {
        int value = link.read32(DHCSR);
        if (value == -1)
        {
            throw new IOException("Недостоверный ответ DHCSR. Проверьте соединение с МК.");
        }
        return value;
    }

    /*! \return Остановлено ли ядро, без изменения его состояния. */
    static boolean isHalted(ProbeLink link) throws IOException
    {
        return (status(link) & HALTED) != 0;
    }

    /*! \brief Дождаться смены состояния без неограниченного опроса. */
    private static void waitFor(ProbeLink link, boolean stopped) throws IOException
    {
        long start = System.nanoTime();
        do
        {
            if (isHalted(link) == stopped)
            {
                return;
            }
            try
            {
                Thread.sleep(5);
            }
            catch (InterruptedException exception)
            {
                Thread.currentThread().interrupt();
                throw new InterruptedIOException("Ожидание ядра прервано.");
            }
        }
        while (System.nanoTime() - start < 1000000000L);
        throw new IOException(stopped ? "Ядро не остановилось за 1 с." : "Ядро осталось остановленным. Проверьте точки останова.");
    }

    /*! \brief Остановить процессор. При работающем ядре не менять C_STEP и C_MASKINTS. */
    static void halt(ProbeLink link) throws IOException
    {
        int previous = status(link);
        if ((previous & HALTED) == 0)
        {
            int flags = (previous & ENABLE) != 0 ? previous & (STEP | MASK_INTERRUPTS) : 0;
            link.write32(DHCSR, DEBUG_KEY | ENABLE | HALT | flags);
            waitFor(link, true);
        }
    }

    /*! \brief Запустить остановленное ядро, сняв маску пошагового режима до пуска. */
    static void resume(ProbeLink link) throws IOException
    {
        int previous = status(link);
        if ((previous & HALTED) == 0)
        {
            return;
        }
        if ((previous & (MASK_INTERRUPTS | STEP)) != 0)
        {
            link.write32(DHCSR, DEBUG_KEY | ENABLE | HALT);
        }
        link.write32(DHCSR, DEBUG_KEY | ENABLE);
        waitFor(link, false);
    }

    /*! \brief Сделать один шаг с временной маской прерываний и снова проверить остановку. */
    static void step(ProbeLink link) throws IOException
    {
        int previous = status(link);
        if ((previous & HALTED) == 0 || (previous & ENABLE) == 0)
        {
            throw new IOException("Для шага сначала остановите ядро.");
        }
        link.write32(DHCSR, DEBUG_KEY | ENABLE | HALT | MASK_INTERRUPTS);
        try
        {
            link.write32(DHCSR, DEBUG_KEY | ENABLE | STEP | MASK_INTERRUPTS);
            waitFor(link, true);
        }
        finally
        {
            if (isHalted(link))
            {
                link.write32(DHCSR, DEBUG_KEY | ENABLE | HALT | (previous & MASK_INTERRUPTS));
            }
        }
    }

    /*! \brief Запросить системный сброс без изменения группы приоритетов и без захвата вектора сброса. */
    static void reset(ProbeLink link) throws IOException
    {
        int aircr = link.read32(AIRCR);
        if ((aircr >>> 16) != 0xFA05)
        {
            throw new IOException("Ядро не вернуло ожидаемую сигнатуру AIRCR. Сброс отменён.");
        }
        link.write32(AIRCR, 0x05FA0004 | (aircr & 0x700));
    }
}
