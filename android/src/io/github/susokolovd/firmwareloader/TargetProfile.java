/*!
 * \file TargetProfile.java
 * \brief Профиль МК, проверка карты памяти и принадлежности к поддерживаемому семейству.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.Locale;

/*! \brief Выбранная модель задаёт ограничения. Идентификатор семейства не гарантирует точную модель. */
final class TargetProfile
{
    static final int F4 = 0x413;
    static final int F1 = 0x410;

    final String id;
    final String name;
    final int chipId;
    final int uidAddress;
    final boolean microsemi;
    final Region flash;
    final Region[] ram;
    final String[] probes;

    /*! \brief Принять только непересекающиеся банки памяти и явно указанные интерфейсы. */
    TargetProfile(String id, String name, int chipId, int uidAddress, boolean microsemi,
                  Region flash, Region[] ram, String[] probes) throws IOException
    {
        if (id.isEmpty() || name.trim().isEmpty() || chipId < 0 || chipId > 0xFFF || probes.length == 0 || ram.length > 16)
        {
            throw new IOException("Проверьте имя, ID, банки ОЗУ и список программаторов.");
        }
        for (int i = 0; i < ram.length; ++i)
        {
            if (ram[i].overlaps(flash))
            {
                throw new IOException("ОЗУ пересекается с ПЗУ.");
            }
            for (int j = 0; j < i; ++j)
            {
                if (ram[i].overlaps(ram[j]))
                {
                    throw new IOException("Два банка ОЗУ перекрываются.");
                }
            }
        }
        this.id = id;
        this.name = name;
        this.chipId = chipId;
        this.uidAddress = uidAddress;
        this.microsemi = microsemi;
        this.flash = flash;
        this.ram = ram.clone();
        this.probes = probes.clone();
    }

    /*! \return Доступно ли подключение профиля через указанный адаптер и протокол. */
    boolean accepts(String probe, String protocol)
    {
        if (!"jtag".equals(protocol) && (!"swd".equals(protocol) || microsemi || (!"stlink".equals(probe) && !"jlink".equals(probe))))
        {
            return false;
        }
        for (String id : probes)
        {
            if (id.equals(probe))
            {
                return true;
            }
        }
        return false;
    }

    /*! \return Поддерживаемая геометрия драйвера STM32, проверенная независимо от введённых пользователем границ. */
    boolean stm32Writable()
    {
        if (microsemi || flash.base != 0x08000000)
        {
            return false;
        }
        if (chipId == F1)
        {
            return (flash.size == 65536 || flash.size == 131072) && flash.pageSize == 1024;
        }
        if (chipId != F4 || (flash.size != 524288 && flash.size != 1048576) || flash.pages != (flash.size == 524288 ? 8 : 12))
        {
            return false;
        }
        for (int i = 0; i < flash.pages; ++i)
        {
            if (flash.start(i + 1) - flash.start(i) != (i < 4 ? 16384 : i == 4 ? 65536 : 131072))
            {
                return false;
            }
        }
        return true;
    }

    /*! \brief Ограничить запись ОЗУ известным диапазоном физического банка, даже после ручной правки карты. */
    void checkRam(int address, int length) throws IOException
    {
        int capacity = chipId == F4 ? 131072 : chipId == F1 ? 20480 : 0;
        if (microsemi)
        {
            capacity = id.equals("A2F060") ? 16384 : id.equals("A2F200") || id.equals("A2F500") ? 65536 : 0;
        }
        long delta = Region.unsigned(address) - 0x20000000L;
        if (length <= 0 || delta < 0 || delta + length > capacity)
        {
            throw new IOException("Адрес записи выходит за подтверждённый банк ОЗУ этого семейства.");
        }
        for (Region bank : ram)
        {
            long offset = Region.unsigned(address) - Region.unsigned(bank.base);
            if (offset >= 0 && offset + length <= bank.size)
            {
                return;
            }
        }
        throw new IOException("Выбранный диапазон не помещается в одном банке карты ОЗУ.");
    }

    /*! \brief Проверить ядро и семейство, не останавливая контроллер. */
    int identify(ProbeLink link) throws IOException
    {
        if (chipId != 0)
        {
            int value = link.read32(0xE0042000);
            if ((value & 0xFFF) != chipId)
            {
                throw new IOException(String.format(Locale.ROOT, "Получен ID %s · DEV_ID 0x%03X, ожидается 0x%03X. Выберите другой профиль.",
                                                    Region.hex(value), value & 0xFFF, chipId));
            }
            return value;
        }
        int cpu = link.read32(0xE000ED00);
        int part = (cpu >>> 4) & 0xFFF;
        if ((cpu >>> 24) != 0x41 || (microsemi && part != 0xC23) || (part & 0xF00) != 0xC00 && (part & 0xF00) != 0xD00)
        {
            throw new IOException("Ядро не соответствует профилю. Получен CPUID " + Region.hex(cpu) + ".");
        }
        return cpu;
    }
}
