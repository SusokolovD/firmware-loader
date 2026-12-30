/*!
 * \file DebugPeripheral.java
 * \brief Чтение аппаратных настроек STM32F405/407 и сравнение снимков.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

import static io.github.susokolovd.firmwareloader.DebugData.hex;

/*! \brief Снимок SCB, NVIC и доступной периферии. Учитывается тактирование блоков. */
final class DebugPeripheral
{
    private static final int RCC = 0x40023800;
    private static final int[] AHB = {1, 1, 1, 1, 1, 1, 1, 1, 2, 4, 8, 16, 64, 128, 256, 512};
    private static final int[] APB = {1, 1, 1, 1, 2, 4, 8, 16};
    private static final int[] UART = {0x40011000, 0x40004400, 0x40004800, 0x40004C00, 0x40005000, 0x40011400};
    private static final int[] GATE = {4, 17, 18, 19, 20, 5};
    private static final String[] MODES = {"IN", "OUT", "AF", "Analog"};
    private static final String[] PULLS = {"—", "↑", "↓", "?"};
    final Map<String, String> values = new LinkedHashMap<>();
    final List<Output> outputs = new ArrayList<>();
    private final String target;

    /*! \brief Снимок выхода GPIO, режим которого уже установлен самой программой МК. */
    static final class Output
    {
        final String name;
        final int port;
        final int pin;
        final int level;

        /*! \brief Запомнить состояние ODR до подтверждения. */
        private Output(String name, int port, int pin, int level)
        {
            this.name = name;
            this.port = port;
            this.pin = pin;
            this.level = level;
        }

        /*! \brief Изменить ровно одну линию через BSRR и проверить результат по ODR. */
        void toggle(ProbeLink link) throws IOException
        {
            CortexDebug.checkCore(link);
            CortexDebug.requireHalted(link);
            if ((link.read32(0xE0042000) & 0xFFF) != 0x413 || (link.read32(RCC + 0x30) & (1 << port)) == 0)
            {
                throw new IOException("Проверьте семейство МК и тактирование GPIO.");
            }
            int base = 0x40020000 + 1024 * port;
            if (((link.read32(base) >>> (2 * pin)) & 3) != 1 || ((link.read32(base + 20) >>> pin) & 1) != level)
            {
                throw new IOException("Режим или значение выхода изменились после чтения.");
            }
            link.write32(base + 24, 1 << (pin + 16 * level));
            if (((link.read32(base + 20) >>> pin) & 1) == level)
            {
                throw new IOException("Изменение не подтвердилось по ODR.");
            }
        }
    }

    /*! \return Есть ли вывод в указанном исполнении МК по карте настольной версии. */
    private boolean bonded(int port, int pin)
    {
        char variant = target.length() > 9 ? target.charAt(9) : 0;
        if (variant == 'R')
        {
            return port < 3 || (port == 3 && pin == 2) || (port == 7 && pin < 2);
        }
        if (variant == 'V')
        {
            return port < 5 || (port == 7 && pin < 2);
        }
        return port < 8 || pin < 12;
    }

    /*! \return Есть ли встроенное описание периферии для профиля. */
    static boolean builtin(DebugData map)
    {
        return map.target.startsWith("STM32F405") || map.target.startsWith("STM32F407");
    }

    /*! \brief Снять основные системные регистры и при необходимости контрольную сумму всей Flash. */
    DebugPeripheral(ProbeLink link, DebugData map, int hse, boolean hash) throws IOException
    {
        target = map.target;
        CortexDebug cpu = new CortexDebug(link, false);
        values.put("CPUID", hex(cpu.cpu));
        values.put("VTOR", hex(cpu.vtor));
        values.put("ICSR", hex(cpu.icsr));
        values.put("CFSR", hex(link.read32(0xE000ED28)));
        values.put("HFSR", hex(link.read32(0xE000ED2C)));
        int banks = Math.min(8, 1 + (link.read32(0xE000E004) & 15));
        StringBuilder active = new StringBuilder();
        for (int i = 0; i < banks; ++i)
        {
            int bitmap = link.read32(0xE000E300 + i * 4);
            for (int bit = 0; bit < 32; ++bit)
            {
                if ((bitmap & (1 << bit)) != 0)
                {
                    active.append(i * 32 + bit).append(' ');
                }
            }
        }
        values.put("Активные IRQ", active.length() == 0 ? "—" : active.toString().trim());
        if (builtin(map))
        {
            readF4(link, hse);
        }
        if (hash)
        {
            values.put("SHA-256 Flash", hash(link, map));
        }
    }

    /*! \brief Не обращаться к отключённым GPIO/UART и регистрам данных с побочными эффектами. */
    private void readF4(ProbeLink link, int hse) throws IOException
    {
        if ((link.read32(0xE0042000) & 0xFFF) != 0x413)
        {
            throw new IOException("Ожидается DEV_ID 0x413. Чтение периферии пропущено.");
        }
        int pll = link.read32(RCC + 4);
        int cfgr = link.read32(RCC + 8);
        int ahb1 = link.read32(RCC + 0x30);
        int apb1 = link.read32(RCC + 0x40);
        int apb2 = link.read32(RCC + 0x44);
        values.put("RCC.PLLCFGR", hex(pll));
        values.put("RCC.CFGR", hex(cfgr));
        values.put("RCC.AHB1ENR", hex(ahb1));
        values.put("RCC.APB1ENR", hex(apb1));
        values.put("RCC.APB2ENR", hex(apb2));

        int source = (cfgr >>> 2) & 3;
        int m = pll & 63;
        int n = (pll >>> 6) & 511;
        int p = 2 * (1 + ((pll >>> 16) & 3));
        double input = (pll & (1 << 22)) == 0 ? 16000000 : hse;
        double pllHz = m >= 2 && n >= 50 && n <= 432 ? input * n / (m * p) : 0;
        double sys = source == 0 ? 16000000 : source == 1 ? hse : source == 2 ? pllHz : 0;
        double ahbHz = sys / AHB[(cfgr >>> 4) & 15];
        double apb1Hz = ahbHz / APB[(cfgr >>> 10) & 7];
        double apb2Hz = ahbHz / APB[(cfgr >>> 13) & 7];
        if (sys > 0)
        {
            values.put("SYSCLK", Math.round(sys) + " Гц");
            values.put("AHB", Math.round(ahbHz) + " Гц");
            values.put("APB1", Math.round(apb1Hz) + " Гц");
            values.put("APB2", Math.round(apb2Hz) + " Гц");
        }
        else
        {
            values.put("SYSCLK", "Уточните HSE и PLL");
        }
        for (int i = 0; i < UART.length; ++i)
        {
            boolean fast = i == 0 || i == 5;
            if (((fast ? apb2 : apb1) & (1 << GATE[i])) == 0)
            {
                continue;
            }
            int brr = link.read32(UART[i] + 8) & 65535;
            int cr1 = link.read32(UART[i] + 12);
            String name = ((i == 3 || i == 4) ? "UART" : "USART") + (i + 1);
            values.put(name + ".BRR", hex(brr));
            values.put(name + ".CR1", hex(cr1));
            boolean over8 = (cr1 & 0x8000) != 0;
            int divisor = over8 ? ((brr >>> 4) * 8 + (brr & 7)) : brr;
            if (sys > 0 && (cr1 & 0x2000) != 0 && brr >= 16 && !(over8 && (brr & 8) != 0))
            {
                values.put(name, Math.round((fast ? apb2Hz : apb1Hz) / divisor) + " бод");
            }
        }

        for (int port = 0; port <= 8; ++port)
        {
            if ((ahb1 & (1 << port)) == 0 || (!bonded(port, 0) && !bonded(port, 2)))
            {
                continue;
            }
            int base = 0x40020000 + 1024 * port;
            int mode = link.read32(base);
            int pull = link.read32(base + 12);
            int in = link.read32(base + 16);
            int out = link.read32(base + 20);
            String name = "P" + (char)('A' + port);
            for (int pin = 0; pin < 16; ++pin)
            {
                if (!bonded(port, pin))
                {
                    continue;
                }
                int pinMode = (mode >>> (pin * 2)) & 3;
                int output = (out >>> pin) & 1;
                String config = MODES[pinMode] + " " + PULLS[(pull >>> (pin * 2)) & 3];
                values.put(name + pin, config + "  IN " + ((in >>> pin) & 1) + "  OUT " + output);
                boolean debugPin = (port == 0 && pin >= 13) || (port == 1 && (pin == 3 || pin == 4));
                if (pinMode == 1 && !debugPin)
                {
                    outputs.add(new Output(name + pin, port, pin, output));
                }
            }
        }
    }

    /*! \brief Рассчитать контрольную сумму по частям без выделения буфера размером со Flash. */
    private static String hash(ProbeLink link, DebugData map) throws IOException
    {
        if (map.flashSize <= 0 || map.flashSize > 16 * 1024 * 1024 || DebugData.u32(map.flash) + map.flashSize > 0x100000000L)
        {
            throw new IOException("Сравнение поддерживает Flash до 16 МиБ.");
        }
        try
        {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            for (int i = 0; i < map.flashSize; i += 1024)
            {
                digest.update(DebugData.read(link, map.flash + i, Math.min(1024, map.flashSize - i)));
            }
            StringBuilder result = new StringBuilder();
            for (byte value : digest.digest())
            {
                result.append(String.format(Locale.ROOT, "%02x", value & 255));
            }
            return result.toString();
        }
        catch (NoSuchAlgorithmException exception)
        {
            throw new IOException("SHA-256 недоступен.", exception);
        }
    }

    /*! \brief Вывести текущие поля либо только отличия от эталона. */
    String report(DebugPeripheral previous, boolean changesOnly)
    {
        if (previous != null && !previous.target.equals(target))
        {
            return "Для сравнения нужен эталон этого же профиля.";
        }
        Set<String> names = new LinkedHashSet<>(values.keySet());
        if (previous != null)
        {
            names.addAll(previous.values.keySet());
        }
        int differences = 0;
        StringBuilder report = new StringBuilder();
        for (String name : names)
        {
            String actual = values.getOrDefault(name, "нет");
            String old = previous == null ? actual : previous.values.getOrDefault(name, "нет");
            if (!old.equals(actual))
            {
                ++differences;
                report.append(name).append("\n  ").append(old).append("\n→ ").append(actual).append('\n');
            }
            else if (!changesOnly || previous == null)
            {
                report.append(String.format(Locale.ROOT, "%-13s %s\n", name, actual));
            }
        }
        if (previous != null)
        {
            report.insert(0, "Отличий в снимке — " + differences + ".\n\n");
        }
        return report.toString().trim();
    }
}
