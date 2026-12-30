/*!
 * \file CortexFault.java
 * \brief Анализ отказов SCB и сохранённого кадра Cortex-M3/M4.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;

import static io.github.susokolovd.firmwareloader.DebugData.hex;
import static io.github.susokolovd.firmwareloader.DebugData.word;

/*! \brief Разделяет живой снимок SCB и проверку стека на остановленном МК. */
final class CortexFault
{
    private static final String[] FLAGS =
    {
        "IACCVIOL · исполнение запрещено MPU", "DACCVIOL · доступ к данным запрещён", null, "MUNSTKERR · ошибка MPU при возврате",
        "MSTKERR · ошибка MPU при сохранении", "MLSPERR · сбой отложенного сохранения FPU", null, null,
        "IBUSERR · сбой выборки инструкции", "PRECISERR · точная ошибка данных", "IMPRECISERR · отложенная ошибка шины",
        "UNSTKERR · сбой шины при возврате", "STKERR · сбой записи стека", "LSPERR · отложенный сбой сохранения FPU", null, null,
        "UNDEFINSTR · неизвестная команда", "INVSTATE · проверьте бит Thumb", "INVPC · неверный EXC_RETURN",
        "NOCP · проверьте разрешение FPU", null, null, null, null, "UNALIGNED · невыровненный доступ", "DIVBYZERO · деление на ноль"
    };
    private static final String[] FRAME = {"R0", "R1", "R2", "R3", "R12", "LR", "PC", "xPSR"};

    final CortexDebug core;
    final StringBuilder report = new StringBuilder();
    int pc;
    boolean canInspect;

    /*! \brief Прочитать регистры SCB, не сбрасывая зафиксированные флаги. */
    CortexFault(ProbeLink link, DebugData map, ElfImage symbols) throws IOException
    {
        core = new CortexDebug(link, true);
        byte[] scb = DebugData.read(link, 0xE000ED24, 24);
        int cfsr = word(scb, 4);
        int hfsr = word(scb, 8);
        report.append(core.summary()).append("\n\nSHCSR ").append(hex(word(scb, 0))).append("\nCFSR  ").append(hex(cfsr))
            .append("\nHFSR  ").append(hex(hfsr)).append("\nDFSR  ").append(hex(word(scb, 12))).append('\n');

        if ((cfsr & 0x80) != 0)
        {
            report.append("MMFAR ").append(hex(word(scb, 16))).append('\n');
        }
        if ((cfsr & 0x8000) != 0)
        {
            report.append("BFAR  ").append(hex(word(scb, 20))).append('\n');
        }
        report.append('\n');
        if ((hfsr & 0x40000000) != 0)
        {
            report.append("FORCED · ошибка перешла в HardFault.\n");
        }
        if ((hfsr & 2) != 0)
        {
            report.append("VECTTBL · сбой чтения вектора.\n");
        }
        if ((hfsr & 0x80000000) != 0)
        {
            report.append("DEBUGEVT · событие отладки.\n");
        }
        for (int bit = 0; bit < FLAGS.length; ++bit)
        {
            if (FLAGS[bit] != null && (cfsr & (1 << bit)) != 0)
            {
                report.append(FLAGS[bit]).append(".\n");
            }
        }
        if (cfsr == 0 && hfsr == 0)
        {
            report.append("Флаги CFSR и HFSR не установлены.\n");
        }

        int active = core.icsr & 511;
        if (active < 3 || active > 6)
        {
            report.append("\nНет активного обработчика отказа.\nФлаги могут остаться от прошлых ошибок.");
        }
        else if (core.registers == null)
        {
            report.append("\nДля проверки кадра нужна пауза\nна входе в обработчик.");
        }
        else if ((core.registers[16] & 511) != active)
        {
            report.append("\nИсключение изменилось при чтении.");
        }
        else
        {
            try
            {
                inspect(link, map, symbols, cfsr, hfsr);
            }
            catch (IOException error)
            {
                report.append("\nДополнительное чтение не удалось.\n").append(error.getMessage());
            }
        }
    }

    /*! \brief Проверить EXC_RETURN, границы стека и согласованность xPSR перед чтением по PC. */
    private void inspect(ProbeLink link, DebugData map, ElfImage symbols, int cfsr, int hfsr) throws IOException
    {
        int exceptionReturn = core.registers[14];
        int basic = exceptionReturn | 16;
        if (basic != 0xFFFFFFF1 && basic != 0xFFFFFFF9 && basic != 0xFFFFFFFD)
        {
            report.append("\nLR не содержит EXC_RETURN.\nОстановитесь на входе в обработчик.");
            return;
        }
        int index = (exceptionReturn & 4) == 0 ? 17 : 18;
        int sp = core.registers[index];
        int size = (exceptionReturn & 16) == 0 ? 104 : 32;
        report.append("\nEXC_RETURN  ").append(hex(exceptionReturn)).append("\n").append(CortexDebug.NAMES[index])
            .append("         ").append(hex(sp)).append(size == 104 ? "  FPU\n" : "\n");
        if ((cfsr & 0x1010) != 0)
        {
            report.append("Стек не сохранён. Кадр недостоверен.");
            return;
        }
        int room = DebugData.remaining(map.ram, map.ramSize, sp);
        if ((sp & 3) != 0 || room < size)
        {
            report.append("Кадр вне ОЗУ либо не выровнен.");
            return;
        }
        CortexDebug.requireHalted(link);
        /* R0…xPSR лежат в начале и базового, и расширенного кадра. */
        byte[] frame = DebugData.read(link, sp, 32);
        for (int i = 0; i < FRAME.length; ++i)
        {
            report.append(FRAME[i]).append("  ").append(hex(word(frame, 4 * i))).append('\n');
        }
        pc = word(frame, 24);
        int psr = word(frame, 28);
        int used = size + ((psr & 0x200) == 0 ? 0 : 4);
        if ((psr & 0x01000000) == 0 || ((psr & 511) == 0) != ((exceptionReturn & 8) != 0) || (pc & 1) != 0 || used > room)
        {
            report.append("Проверьте PC, xPSR и смещение SP.\nДостоверность кадра низкая.");
            return;
        }
        report.append("SP до сбоя  ").append(hex(sp + used)).append('\n');
        if ((cfsr & 0x2C28) != 0 || (hfsr & 0x80000002) != 0)
        {
            report.append("PC может указывать на более позднюю\nинструкцию. Проверьте ранние записи.\n");
        }
        else
        {
            report.append("Кадр согласован с EXC_RETURN.\nУбедитесь, что обработчик не менял SP.\n");
        }
        if (map.available(pc) < 4)
        {
            report.append("Сохранённый PC вне карты памяти.");
            return;
        }
        canInspect = true;
        byte[] code = DebugData.read(link, pc, 4);
        report.append('\n').append(Thumb.listing(pc, code, 1, symbols)).append('\n');
        if (word(code, 0) == -1)
        {
            report.append("Все четыре байта FF.\nСверьте образ и границы Flash.\n");
        }

        int savedLr = word(frame, 20);
        int caller = (savedLr & ~1) - 4;
        if ((savedLr & 1) != 0 && DebugData.remaining(map.flash, map.flashSize, caller) >= 4
            && Thumb.calls(caller, DebugData.read(link, caller, 4), pc))
        {
            report.append("Прямой вызов ").append(hex(caller)).append(" BL ").append(hex(pc));
        }
    }
}
