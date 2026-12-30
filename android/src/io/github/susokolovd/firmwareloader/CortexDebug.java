/*!
 * \file CortexDebug.java
 * \brief Состояние, регистры и стек Cortex-M3/M4 через отладочный порт.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.io.InterruptedIOException;
import java.util.Locale;

import static io.github.susokolovd.firmwareloader.DebugData.hex;

/*! \brief Снимок SCB и состояния процессора. Чтение регистров ядра не ставит его на паузу. */
final class CortexDebug
{
    static final int CPUID = 0xE000ED00;
    static final int ICSR = 0xE000ED04;
    static final int VTOR = 0xE000ED08;
    static final int DHCSR = 0xE000EDF0;
    private static final int DCRSR = 0xE000EDF4;
    private static final int DCRDR = 0xE000EDF8;
    private static final int HALTED = 1 << 17;
    private static final int READY = 1 << 16;
    static final String[] NAMES =
        {"R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "SP", "LR", "PC", "xPSR", "MSP", "PSP"};
    final int cpu;
    final int status;
    final int icsr;
    final int vtor;
    final int[] registers;

    /*! \brief Проверить архитектуру перед использованием регистров отладки ARMv7-M. */
    static int checkCore(ProbeLink link) throws IOException
    {
        int value = link.read32(CPUID);
        int part = (value >>> 4) & 4095;
        if ((value >>> 24) != 0x41 || (part != 0xC23 && part != 0xC24))
        {
            throw new IOException("Ожидается Cortex-M3 или Cortex-M4. CPUID " + hex(value) + ".");
        }
        return value;
    }

    /*! \brief Убедиться, что разрешён доступ к остановленному ядру. */
    static void requireHalted(ProbeLink link) throws IOException
    {
        int value = link.read32(DHCSR);
        if (value == -1 || (value & (HALTED | 1)) != (HALTED | 1))
        {
            throw new IOException("Ядро не остановлено в режиме отладки. Нажмите «Пауза».");
        }
    }

    /*! \brief Считать контрольные поля SCB и при необходимости регистры уже остановленного ядра. */
    CortexDebug(ProbeLink link, boolean withRegisters) throws IOException
    {
        cpu = checkCore(link);
        status = link.read32(DHCSR);
        if (status == -1)
        {
            throw new IOException("Недостоверный ответ DHCSR.");
        }
        icsr = link.read32(ICSR);
        vtor = link.read32(VTOR);
        if (withRegisters && halted())
        {
            requireHalted(link);
            registers = new int[NAMES.length];
            for (int i = 0; i < registers.length; ++i)
            {
                registers[i] = readRegister(link, i);
            }
        }
        else
        {
            registers = null;
        }
    }

    /*! \return Состояние S_HALT на момент снимка. */
    boolean halted()
    {
        return (status & HALTED) != 0;
    }

    /*! \brief Дождаться завершения обмена с регистром с учётом возможного watchdog-сброса. */
    private static void waitReady(ProbeLink link) throws IOException
    {
        long start = System.nanoTime();
        do
        {
            if (Thread.currentThread().isInterrupted())
            {
                throw new InterruptedIOException("Обмен с ядром прерван.");
            }
            int value = link.read32(DHCSR);
            if (value == -1 || (value & HALTED) == 0)
            {
                throw new IOException("Ядро вышло из режима остановки.");
            }
            if ((value & READY) != 0)
            {
                return;
            }
        }
        while (System.nanoTime() - start < 300000000L);
        throw new IOException("Таймаут S_REGRDY при обращении к регистру.");
    }

    /*! \brief Выбрать регистр через DCRSR без установки REGWnR. */
    static int readRegister(ProbeLink link, int index) throws IOException
    {
        if (index < 0 || index >= NAMES.length)
        {
            throw new IOException("Неизвестный регистр.");
        }
        link.write32(DCRSR, index);
        waitReady(link);
        return link.read32(DCRDR);
    }

    /*! \brief Обновить регистр после проверки остановки и сохранённого значения. */
    static void writeRegister(ProbeLink link, DebugData map, int index, int old, int value) throws IOException
    {
        if (index < 0 || index >= NAMES.length || index == 13 || index == 16)
        {
            throw new IOException("Регистр доступен только для чтения.");
        }
        if (index == 15)
        {
            map.check(value, 2, false);
        }
        if (index >= 17 && ((value & 3) != 0 || DebugData.u32(value) < DebugData.u32(map.ram)
            || DebugData.u32(value) > DebugData.u32(map.ram) + map.ramSize))
        {
            throw new IOException("Адрес стека должен быть выровнен и находиться в ОЗУ.");
        }
        checkCore(link);
        requireHalted(link);
        if (readRegister(link, index) != old)
        {
            throw new IOException("Значение изменилось после снимка. Обновите регистры.");
        }
        link.write32(DCRDR, value);
        link.write32(DCRSR, (1 << 16) | index);
        waitReady(link);
        if (readRegister(link, index) != value)
        {
            throw new IOException("Контрольное чтение регистра не совпало.");
        }
    }

    /*! \return Текущее состояние и активное исключение по ICSR. */
    String summary()
    {
        String model = ((cpu >>> 4) & 4095) == 0xC23 ? "Cortex-M3" : "Cortex-M4";
        String state = halted() ? "пауза" : (status & (1 << 19)) != 0 ? "Lockup" : (status & (1 << 18)) != 0 ? "сон" : "работает";
        return model + "  ·  " + state + "  ·  " + exception(icsr & 511);
    }

    /*! \brief Различить исключения системы и аппаратные прерывания. */
    static String exception(int number)
    {
        String[] names =
            {"поток", "Reset", "NMI", "HardFault", "MemManage", "BusFault", "UsageFault", "7", "8", "9", "10", "SVCall", "DebugMon", "13", "PendSV", "SysTick"};
        return number < names.length ? names[number] : "IRQ " + (number - 16);
    }

    /*! \return Имена и значения регистров в две колонки. */
    String format(ElfImage symbols)
    {
        StringBuilder text = new StringBuilder("CPUID ").append(hex(cpu)).append("  VTOR ").append(hex(vtor))
            .append("\nDHCSR ").append(hex(status)).append("  ICSR ").append(hex(icsr));
        if (registers == null)
        {
            return text.append("\n\nДля R0…R12, SP, LR и PC нужна пауза.").toString();
        }
        text.append('\n');
        for (int i = 0; i < registers.length; ++i)
        {
            text.append(i % 2 == 0 ? "\n" : "  ");
            text.append(String.format(Locale.ROOT, "%-4s %08X", NAMES[i], registers[i]));
        }
        if (symbols != null)
        {
            for (int i : new int[] {14, 15})
            {
                String name = symbols.symbol(registers[i] & ~1);
                if (!name.isEmpty())
                {
                    text.append('\n').append(NAMES[i]).append("  ").append(name);
                }
            }
        }
        return text.toString();
    }

    /*! \brief Показывать только указатели Thumb в заявленный диапазон ПЗУ при включённом фильтре. */
    static String stack(ProbeLink link, DebugData map, ElfImage symbols, boolean returns) throws IOException
    {
        checkCore(link);
        requireHalted(link);
        int sp = readRegister(link, 13);
        map.check(sp, 4, true);
        int length = Math.min(256, DebugData.remaining(map.ram, map.ramSize, sp)) & ~3;
        byte[] bytes = DebugData.read(link, sp, length);
        StringBuilder text = new StringBuilder();
        for (int offset = 0; offset < bytes.length; offset += 4)
        {
            int value = DebugData.word(bytes, offset);
            boolean code = (value & 1) != 0 && DebugData.remaining(map.flash, map.flashSize, value & ~1) >= 2;
            if (!returns || code)
            {
                text.append(String.format(Locale.ROOT, "%08X  %08X", sp + offset, value));
                if (code)
                {
                    text.append("  ↩ ").append(symbols == null ? "" : symbols.symbol(value & ~1));
                }
                text.append('\n');
            }
        }
        return text.length() == 0 ? "В данном фрагменте нет подходящих адресов." : text.toString().trim();
    }
}
