/*!
 * \file Thumb.java
 * \brief Декодирование распространённых инструкций Thumb и прямых вызовов BL.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.util.Locale;

/*! \brief Локальный декодер Thumb для Cortex-M с явным выводом неизвестного кода. */
final class Thumb
{
    private static final String[] REG = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc"};
    private static final String[] SHIFT = {"lsls", "lsrs", "asrs"};
    private static final String[] IMM = {"movs", "cmp", "adds", "subs"};
    private static final String[] ALU =
        {"ands", "eors", "lsls", "lsrs", "asrs", "adcs", "sbcs", "rors", "tst", "rsbs", "cmp", "cmn", "orrs", "muls", "bics", "mvns"};
    private static final String[] HIGH = {"add", "cmp", "mov"};
    private static final String[] LOAD_REG = {"str", "strh", "strb", "ldrsb", "ldr", "ldrh", "ldrb", "ldrsh"};
    private static final String[] LOAD_IMM = {"str", "ldr", "strb", "ldrb", "strh", "ldrh"};
    private static final String[] EXTEND = {"sxth", "sxtb", "uxth", "uxtb"};
    private static final String[] REVERSE = {"rev", "rev16", "", "revsh"};
    private static final String[] COND = {"eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le"};
    private static final String[] HINT = {"nop", "yield", "wfe", "wfi", "sev"};

    /*! \brief Используются только статические функции. */
    private Thumb()
    {
    }

    /*! \return Размер инструкции в байтах по первому полуслову. */
    static int length(int op)
    {
        return (op & 0xF800) >= 0xE800 ? 4 : 2;
    }

    /*! \return Полуслово из кода Cortex-M. */
    static int half(byte[] data, int offset)
    {
        return (data[offset] & 255) | ((data[offset + 1] & 255) << 8);
    }

    /*! \return Список регистров для групповых пересылок. */
    private static String list(int mask)
    {
        StringBuilder text = new StringBuilder("{");
        for (int i = 0; i < REG.length; ++i)
        {
            if ((mask & (1 << i)) != 0)
            {
                if (text.length() > 1)
                {
                    text.append(", ");
                }
                text.append(REG[i]);
            }
        }
        return text.append('}').toString();
    }

    /*! \brief Расширить знак смещения заданной ширины. */
    private static int signed(int value, int width)
    {
        return (value << (32 - width)) >> (32 - width);
    }

    /*! \return Цель BL T1 или B.W T4 с восстановленными разрядами I1 и I2. */
    private static int destination(int address, int first, int second)
    {
        int sign = (first >>> 10) & 1;
        int i1 = ~(sign ^ (second >>> 13)) & 1;
        int i2 = ~(sign ^ (second >>> 11)) & 1;
        int displacement = (sign << 24) | (i1 << 23) | (i2 << 22) | ((first & 1023) << 12) | ((second & 2047) << 1);
        return address + 4 + signed(displacement, 25);
    }

    /*! \brief Распознать прямой вызов ровно по сохранённому адресу сбоя. */
    static boolean calls(int address, byte[] code, int target)
    {
        if ((address & 1) != 0 || code.length != 4)
        {
            return false;
        }
        int first = half(code, 0);
        int second = half(code, 2);
        return (first & 0xF800) == 0xF000 && (second & 0xD000) == 0xD000 && destination(address, first, second) == target;
    }

    /*! \return Текст известной длинной инструкции или пара полуслов. */
    private static String wide(int address, int first, int second)
    {
        if ((first & 0xF800) == 0xF000)
        {
            int branch = second & 0xD000;
            if (branch == 0xD000 || branch == 0x9000)
            {
                return (branch == 0xD000 ? "bl " : "b.w ") + DebugData.hex(destination(address, first, second));
            }
            int cond = (first >>> 6) & 15;
            if (branch == 0x8000 && cond < COND.length)
            {
                int displacement = ((first & 0x400) << 10) | ((second & 0x800) << 8) | ((second & 0x2000) << 5)
                    | ((first & 63) << 12) | ((second & 2047) << 1);
                return "b" + COND[cond] + ".w " + DebugData.hex(address + 4 + signed(displacement, 21));
            }
            if ((first & 0xFB70) == 0xF240 && (second & 0x8000) == 0)
            {
                int value = ((first & 15) << 12) | ((first & 0x400) << 1) | ((second & 0x7000) >>> 4) | (second & 255);
                return ((first & 0x80) == 0 ? "movw " : "movt ") + REG[(second >>> 8) & 15] + ", #" + value;
            }
        }
        if (first == 0xE92D || first == 0xE8BD)
        {
            return (first == 0xE92D ? "push.w " : "pop.w ") + list(second);
        }
        if (first == 0xF3BF)
        {
            switch (second)
            {
                case 0x8F4F:
                    return "dsb";
                case 0x8F5F:
                    return "dmb";
                case 0x8F6F:
                    return "isb";
                default:
                    break;
            }
        }
        if ((first & 0xFF80) == 0xF880 && (first & 0x60) != 0x60 && (first & 15) != 15 && (second >>> 12) != 15)
        {
            int kind = (first >>> 4) & 7;
            int index = kind < 4 ? kind + 2 : kind - 4;
            return LOAD_IMM[index] + ".w " + REG[second >>> 12] + ", [" + REG[first & 15] + ", #" + (second & 4095) + "]";
        }
        return String.format(Locale.ROOT, ".hword 0x%04X, 0x%04X", first, second);
    }

    /*! \return Текст инструкции; неподдерживаемые кодировки показаны без догадок. */
    static String decode(int address, int op, int second)
    {
        if (length(op) == 4)
        {
            return wide(address, op, second);
        }
        int rd = op & 7;
        int rn = (op >>> 3) & 7;
        int rt = (op >>> 8) & 7;
        int immediate = (op >>> 6) & 31;
        if (op < 0x1800)
        {
            int kind = op >>> 11;
            if (kind == 0 && immediate == 0)
            {
                return "movs " + REG[rd] + ", " + REG[rn];
            }
            return SHIFT[kind] + " " + REG[rd] + ", " + REG[rn] + ", #" + (immediate == 0 ? 32 : immediate);
        }
        if (op < 0x2000)
        {
            String rhs = (op & 0x400) == 0 ? REG[immediate & 7] : "#" + (immediate & 7);
            return ((op & 0x200) == 0 ? "adds " : "subs ") + REG[rd] + ", " + REG[rn] + ", " + rhs;
        }
        if (op < 0x4000)
        {
            return IMM[(op >>> 11) & 3] + " " + REG[rt] + ", #" + (op & 255);
        }
        if (op < 0x4400)
        {
            int kind = (op >>> 6) & 15;
            return ALU[kind] + " " + REG[rd] + ", " + REG[rn] + (kind == 9 ? ", #0" : "");
        }
        if (op < 0x4800)
        {
            int kind = (op >>> 8) & 3;
            String source = REG[(op >>> 3) & 15];
            if (kind == 3)
            {
                return ((op & 128) == 0 ? "bx " : "blx ") + source;
            }
            return HIGH[kind] + " " + REG[rd | ((op >>> 4) & 8)] + ", " + source;
        }
        if (op < 0x5000)
        {
            return "ldr " + REG[rt] + ", [pc, #" + (4 * (op & 255)) + "]  ·  " + DebugData.hex(((address + 4) & ~3) + 4 * (op & 255));
        }
        if (op < 0x6000)
        {
            return LOAD_REG[(op >>> 9) & 7] + " " + REG[rd] + ", [" + REG[rn] + ", " + REG[immediate & 7] + "]";
        }
        if (op < 0x9000)
        {
            int kind = (op - 0x6000) >>> 11;
            int scale = kind < 2 ? 4 : kind < 4 ? 1 : 2;
            return LOAD_IMM[kind] + " " + REG[rd] + ", [" + REG[rn] + ", #" + (immediate * scale) + "]";
        }
        if (op < 0xA000)
        {
            return ((op & 0x800) == 0 ? "str " : "ldr ") + REG[rt] + ", [sp, #" + (4 * (op & 255)) + "]";
        }
        if (op < 0xB000)
        {
            return (op & 0x800) == 0 ? "adr " + REG[rt] + ", " + DebugData.hex(((address + 4) & ~3) + (4 * (op & 255)))
                : "add " + REG[rt] + ", sp, #" + (4 * (op & 255));
        }
        if ((op & 0xFF00) == 0xB000)
        {
            return ((op & 128) == 0 ? "add sp, #" : "sub sp, #") + (4 * (op & 127));
        }
        if ((op & 0xF500) == 0xB100)
        {
            int offset = ((op & 0x200) >>> 3) | ((op & 0xF8) >>> 2);
            return ((op & 0x800) == 0 ? "cbz " : "cbnz ") + REG[rd] + ", " + DebugData.hex(address + 4 + offset);
        }
        if ((op & 0xFF00) == 0xB200 || ((op & 0xFF00) == 0xBA00 && (op & 0xC0) != 0x80))
        {
            String[] names = (op & 0x800) == 0 ? EXTEND : REVERSE;
            return names[(op >>> 6) & 3] + " " + REG[rd] + ", " + REG[rn];
        }
        if ((op & 0xF600) == 0xB400)
        {
            boolean pop = (op & 0x800) != 0;
            int high = (op & 0x100) == 0 ? 0 : pop ? 0x8000 : 0x4000;
            return (pop ? "pop " : "push ") + list((op & 255) | high);
        }
        if (op == 0xB672 || op == 0xB662)
        {
            return op == 0xB672 ? "cpsid i" : "cpsie i";
        }
        if ((op & 0xFF00) == 0xBE00)
        {
            return "bkpt #" + (op & 255);
        }
        if ((op & 0xFF0F) == 0xBF00 && ((op >>> 4) & 15) < HINT.length)
        {
            return HINT[(op >>> 4) & 15];
        }
        if ((op & 0xF000) == 0xC000)
        {
            return ((op & 0x800) == 0 ? "stmia " : "ldmia ") + REG[rt] + "!, " + list(op & 255);
        }
        if ((op & 0xF000) == 0xD000)
        {
            int cond = (op >>> 8) & 15;
            if (cond < COND.length)
            {
                return "b" + COND[cond] + " " + DebugData.hex(address + 4 + (byte)op * 2);
            }
            return (cond == 15 ? "svc #" : "udf #") + (op & 255);
        }
        if ((op & 0xF800) == 0xE000)
        {
            return "b " + DebugData.hex(address + 4 + signed(op & 2047, 11) * 2);
        }
        return String.format(Locale.ROOT, ".hword 0x%04X", op);
    }

    /*! \brief Показать инструкции, не читая следующее полуслово за границей снимка. */
    static String listing(int base, byte[] code, int limit, ElfImage symbols)
    {
        StringBuilder text = new StringBuilder();
        for (int offset = 0; offset + 2 <= code.length && limit > 0; --limit)
        {
            int first = half(code, offset);
            int size = length(first);
            int address = base + offset;
            String label = symbols == null ? "" : symbols.symbol(address);
            if (!label.isEmpty() && (offset == 0 || !label.contains("+0x")))
            {
                text.append(label).append('\n');
            }
            text.append(String.format(Locale.ROOT, "%08X  %04X", address, first));
            if (offset + size > code.length)
            {
                text.append(" …");
                break;
            }
            int second = size == 4 ? half(code, offset + 2) : 0;
            text.append(size == 4 ? String.format(Locale.ROOT, " %04X", second) : "     ");
            text.append("  ").append(decode(address, first, second)).append('\n');
            offset += size;
        }
        return text.toString().trim();
    }
}
