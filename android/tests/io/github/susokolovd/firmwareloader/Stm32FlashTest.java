/*!
 * \file Stm32FlashTest.java
 * \brief Проверка прямой записи основной Flash на модели регистров STM32F103 и STM32F405/407.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/*! \brief Синтетическая память, блокировка, адреса секторов, признаки BSY и отказы. */
public final class Stm32FlashTest
{
    private static final int BANK = 0x08000000;
    private static final int F4 = 0x413;
    private static final int F1 = 0x410;
    private static final int[] OFFSETS = {0, 16384, 32768, 49152, 65536, 131072, 262144, 393216, 524288, 655360, 786432, 917504, 1048576};

    /*! \brief Операция с ожидаемым отказом. */
    private interface Checked
    {
        void run() throws IOException;
    }

    /*! \brief Проверить условие независимо от Java assert. */
    private static void check(boolean value, String message)
    {
        if (!value)
        {
            throw new AssertionError(message);
        }
    }

    /*! \brief Запретить незамеченный успех и случайный отказ по другой причине. */
    private static void rejected(Checked action, String message) throws IOException
    {
        try
        {
            action.run();
            throw new AssertionError("Expected failure " + message);
        }
        catch (IOException expected)
        {
            check(expected.getMessage().contains(message), expected.getMessage());
        }
    }

    /*! \brief Строгая модель разрешённых регистров. За пределами Flash доступны только служебные операции. */
    static final class Chip implements ProbeLink
    {
        final int device;
        final boolean f4;
        final int base;
        final int lock;
        final byte[] memory;
        final List<Integer> programAddresses = new ArrayList<>();
        int kib;
        int hardwareId;
        int status;
        int control;
        int cache = 0x705;
        int options;
        int writeMask = -1;
        int page;
        int writes;
        int key1;
        int width;
        int erases;
        int busy;
        int busyReads;
        boolean halted = true;
        boolean invalidCoreStatus;
        boolean bytes = true;
        boolean halfwords = true;
        boolean failWrite;
        boolean failLock;
        boolean injectStatus;
        boolean shortRead;
        boolean badKey;

        /*! \brief Инициализировать память нестертым шаблоном, чтобы проверять границы. */
        Chip(int id, int kib)
        {
            device = id;
            hardwareId = id;
            f4 = id == F4;
            this.kib = kib;
            base = f4 ? 0x40023C00 : 0x40022000;
            lock = f4 ? 0x80000000 : 0x80;
            control = lock | (f4 ? 0x3000000 : 0x1400);
            options = f4 ? 0x0FFFAA01 : 0;
            memory = new byte[kib * 1024];
            Arrays.fill(memory, (byte)0x36);
        }

        /*! \return Свидетельство о поддержке режима x8. */
        @Override
        public boolean supportsByteWrite()
        {
            return bytes;
        }

        /*! \return Свидетельство о поддержке режима x16. */
        @Override
        public boolean supportsHalfwordWrite()
        {
            return halfwords;
        }

        /*! \brief Прочитать заводской размер либо заранее проверенную область основной Flash. */
        @Override
        public byte[] read(int address, int length)
        {
            if (address == (f4 ? 0x1FFF7A22 : 0x1FFFF7E0))
            {
                check(length == 2, "wrong size address width");
                return new byte[] {(byte)kib, (byte)(kib >>> 8)};
            }
            int offset = address - BANK;
            check(offset >= 0 && offset + length <= memory.length, "out-of-range read");
            return Arrays.copyOfRange(memory, offset, offset + length - (shortRead ? 1 : 0));
        }

        /*! \brief Отвечать только на чтение ID, защит, режима отладки, статуса и настройки Flash. */
        @Override
        public int read32(int address)
        {
            if (address == 0xE0042000)
            {
                return 0x100F6000 | hardwareId;
            }
            if (address == 0xE000EDF0)
            {
                return invalidCoreStatus ? -1 : halted ? 0x30003 : 0x10000;
            }
            if (address == base + 12)
            {
                if (busy > 0)
                {
                    --busy;
                    ++busyReads;
                    return f4 ? 0x10000 : 1;
                }
                return status;
            }
            if (address == base + 16)
            {
                return control;
            }
            if (address == base + (f4 ? 20 : 28))
            {
                return options;
            }
            if (address == base + 32 && !f4)
            {
                return writeMask;
            }
            check(f4 && address == base, "unexpected read " + Integer.toHexString(address));
            return cache;
        }

        /*! \brief Обработать запись регистров, исключая любые изменения защиты, RAM и состояния ядра. */
        @Override
        public void write32(int address, int value) throws IOException
        {
            check(busy == 0 && halted, "write while busy or running");
            ++writes;
            int reg = address - base;
            if (reg == 4)
            {
                if (value == 0x45670123)
                {
                    ++key1;
                    return;
                }
                check(key1 == 1 && value == 0xCDEF89AB, "invalid unlock");
                key1 = 0;
                if (!badKey)
                {
                    control &= ~lock;
                }
                return;
            }
            if (reg == 12)
            {
                check((value & ~(f4 ? 0xF3 : 0x34)) == 0, "unauthorized status bit");
                status &= ~value;
                return;
            }
            if (reg == 0 && f4)
            {
                check((value & 0x1FF) == 0x105, "changed wait states");
                check((value & 0x1800) == 0 || (cache & 0x600) == 0, "reset enabled cache");
                cache = value;
                return;
            }
            if (reg == 20 && !f4)
            {
                check((control & 2) != 0, "missing PER");
                page = value;
                return;
            }
            check(reg == 16, "attempt to write option bytes or unrelated address " + Integer.toHexString(address));
            if ((value & lock) != 0)
            {
                if (failLock)
                {
                    throw new IOException("lock error");
                }
                control = value;
                return;
            }
            check((control & lock) == 0, "locked");
            check((value & 4) == 0, "mass erase");
            control = value;
            width = f4 ? 1 << ((value >>> 8) & 3) : 2;
            if ((value & (f4 ? 0x10000 : 0x40)) != 0)
            {
                check((value & 2) != 0 && (value & 1) == 0, "invalid erase");
                int sector = f4 ? (value >>> 3) & 15 : (page - BANK) / 1024;
                int first = f4 ? OFFSETS[sector] : sector * 1024;
                int end = f4 ? OFFSETS[sector + 1] : first + 1024;
                check(f4 || (page & 1023) == 0, "unaligned F1 page");
                Arrays.fill(memory, first, end, (byte)0xFF);
                ++erases;
                busy = 1;
                status = injectStatus ? 0x10 : f4 ? 1 : 0x20;
            }
        }

        /*! \brief Разрешить только выровненные, согласованные с PSIZE записи после снятия BSY. */
        @Override
        public void write(int address, byte[] bytes) throws IOException
        {
            check((control & 1) != 0 && (control & lock) == 0 && halted && busy == 0, "unsafe program");
            check(bytes.length == width && (address & (width - 1)) == 0, "program width");
            if (failWrite)
            {
                throw new IOException("wire fault");
            }
            for (int i = 0; i < bytes.length; ++i)
            {
                check(memory[address - BANK + i] == (byte)0xFF, "non-blank");
                memory[address - BANK + i] = bytes[i];
            }
            programAddresses.add(address);
            busy = 1;
            status = injectStatus ? (f4 ? 0x80 : 4) : f4 ? 1 : 0x20;
        }

        /*! \brief Убедиться, что шина свободна, защитный бит и конфигурация возвращены на место. */
        void locked()
        {
            check(control == (lock | (f4 ? 0x3000000 : 0x1400)), "lock or IRQ flags lost");
            check(cache == 0x705 && busy == 0 && status == 0, "incomplete cleanup");
        }

        /*! \brief Модель не открывает физическое устройство. */
        @Override
        public void close()
        {
        }
    }

    /*! \brief Проверить границы каждого физического сектора обеих конфигураций F4 и крайних страниц F1. */
    private static void geometry() throws IOException
    {
        for (int capacity : new int[] {512, 1024, 64, 128})
        {
            boolean f4 = capacity >= 512;
            Chip chip = new Chip(f4 ? F4 : F1, capacity);
            int size = Stm32Flash.detectSize(chip, chip.device);
            check(size == capacity * 1024, "capacity");
            Stm32Flash flash = new Stm32Flash(chip, chip.device, size);
            int count = f4 ? (capacity == 1024 ? 12 : 8) : capacity;
            rejected(() -> flash.erase(-1), "номер");
            rejected(() -> flash.erase(count), "номер");
            rejected(() -> flash.program(0, new byte[1], null), "Размер");
            check(chip.writes == 0, "invalid range changed chip");
            for (int sector = 0; sector < count; ++sector)
            {
                if (!f4 && sector != 0 && sector != count - 1)
                {
                    continue;
                }
                int first = f4 ? OFFSETS[sector] : sector * 1024;
                int stop = f4 ? OFFSETS[sector + 1] : first + 1024;
                Arrays.fill(chip.memory, (byte)0x36);
                flash.erase(sector);
                chip.locked();
                for (int i = 0; i < chip.memory.length; ++i)
                {
                    check(chip.memory[i] == (i >= first && i < stop ? (byte)0xFF : (byte)0x36), "erase bounds");
                }
            }
        }
        Chip chip = new Chip(F4, 1024);
        rejected(() -> new Stm32Flash(chip, F4, 262144), "размер");
        rejected(() -> new Stm32Flash(chip, F1, 1024), "размер");
        rejected(() -> new Stm32Flash(chip, 0x415, 1024 * 1024), "DEV_ID");
        chip.kib = 65535;
        rejected(() -> Stm32Flash.detectSize(chip, F4), "размер");
        check(chip.writes == 0, "unsupported part was changed");
    }

    /*! \brief Проверить запись x8, x16, x32 и пропуск единиц, целиком заполненных FF. */
    private static void sparsePrograms() throws IOException
    {
        for (int unit : new int[] {1, 2, 4})
        {
            Chip chip = unit == 2 ? new Chip(F1, 64) : new Chip(F4, 1024);
            Stm32Flash flash = new Stm32Flash(chip, chip.device, chip.memory.length, unit == 4);
            flash.checkWritable();
            check(chip.writes == 0, "preflight changed state");
            int sector = unit == 2 ? 63 : 4;
            int offset = unit == 2 ? 63 * 1024 : 65536;
            byte[] data = new byte[unit == 2 ? 1024 : 65536];
            Arrays.fill(data, (byte)0xFF);
            data[0] = 0x13;
            data[data.length - 1] = (byte)0xA5;
            rejected(() -> flash.program(sector, data, null), "не стёрт");
            check(chip.writes == 0, "program attempted without erase");
            flash.erase(sector);
            chip.shortRead = true;
            rejected(() -> flash.program(sector, data, null), "Неполный");
            chip.shortRead = false;
            int[] progress = {0};
            flash.program(sector, data, (n, total, text) ->
            {
                check(total == data.length && n > progress[0] && n <= total, "progress");
                progress[0] = n;
            });
            check(progress[0] == data.length && chip.width == unit, "missing progress or wrong width");
            check(chip.programAddresses.equals(Arrays.asList(BANK + offset, BANK + offset + data.length - unit)), "non-sparse write");
            check(Arrays.equals(chip.read(BANK + offset, data.length), data), "mismatch");
            check(chip.busyReads == 3 && chip.erases == 1, "missing busy polls");
            chip.locked();
        }
    }

    /*! \brief Отказать до первого изменения при защите, неподходящей ширине или другой модели. */
    private static void protection() throws IOException
    {
        Chip f4 = new Chip(F4, 1024);
        Stm32Flash flash = new Stm32Flash(f4, F4, f4.memory.length);
        f4.bytes = false;
        rejected(() -> flash.erase(0), "побайтовую");
        f4.bytes = true;
        f4.options &= ~(1 << 27);
        rejected(() -> flash.erase(0), "защищена");
        f4.options = 0x0FFFCC01;
        rejected(() -> flash.erase(0), "защищён");
        f4.options = 0x0FFFAA01;
        f4.hardwareId = F1;
        rejected(() -> flash.erase(0), "Модель");
        f4.hardwareId = F4;
        f4.kib = 512;
        rejected(() -> flash.erase(0), "Модель");
        f4.kib = 1024;
        f4.halted = false;
        rejected(() -> flash.erase(0), "Ядро");
        f4.halted = true;
        f4.invalidCoreStatus = true;
        rejected(() -> flash.erase(0), "Ядро");
        f4.invalidCoreStatus = false;
        f4.busy = 1;
        rejected(() -> flash.erase(0), "занят");
        check(f4.writes == 0, "unsafe F4 operation");

        Chip f1 = new Chip(F1, 64);
        Stm32Flash medium = new Stm32Flash(f1, F1, f1.memory.length);
        rejected(() -> new Stm32Flash(f1, F1, f1.memory.length, true), "x32");
        f1.halfwords = false;
        rejected(() -> medium.erase(0), "полусловами");
        f1.halfwords = true;
        f1.options = 2;
        rejected(() -> medium.erase(0), "защита");
        f1.options = 0;
        f1.writeMask &= ~(1 << 15);
        rejected(() -> medium.erase(0), "защищена");
        check(f1.writes == 0, "unsafe F1 operation");
    }

    /*! \brief При отказах программирования и отмене проверить закрытие контроллера и восстановление состояния. */
    private static void errors() throws IOException
    {
        for (Chip chip : new Chip[] {new Chip(F4, 512), new Chip(F1, 128)})
        {
            Stm32Flash flash = new Stm32Flash(chip, chip.device, chip.memory.length);
            chip.badKey = true;
            rejected(() -> flash.erase(0), "открыть");
            chip.locked();
            chip.badKey = false;
            chip.injectStatus = true;
            rejected(() -> flash.erase(0), "FLASH_SR");
            chip.locked();
            byte[] bytes = new byte[chip.f4 ? 16384 : 1024];
            rejected(() -> flash.program(0, bytes, null), "FLASH_SR");
            check(chip.programAddresses.size() == 1, "ignored program error");
            chip.locked();
            chip.injectStatus = false;
            flash.erase(0);
            chip.failWrite = true;
            rejected(() -> flash.program(0, bytes, null), "wire fault");
            chip.locked();
            chip.failWrite = false;
            rejected(() -> flash.program(0, bytes, (n, total, message) -> Thread.currentThread().interrupt()), "прервана");
            check(Thread.interrupted(), "interrupt lost");
            chip.locked();
            chip.failLock = true;
            rejected(() -> flash.erase(0), "Блокировка");
        }
    }

    /*! \brief Выполнить все проверки на синтетическом контроллере. */
    public static void main(String[] args) throws IOException
    {
        geometry();
        sparsePrograms();
        protection();
        errors();
        System.out.println("OK: STM32 F1/F4 sector geometry, writes x8/x16/x32, protection, errors and relocking");
    }
}
