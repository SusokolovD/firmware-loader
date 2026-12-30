/*!
 * \file MemoryJobsTest.java
 * \brief Полный путь от разбора BIN и Intel HEX до команды сброса на модели Cortex-M с Flash и ОЗУ.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.BitSet;

/*! \brief Проверка операций без Android, USB, JTAG и реального контроллера. */
public final class MemoryJobsTest
{
    private static final int BANK = 0x08000000;
    private static final int SRAM = 0x20000000;
    private static final int CPUID = 0xE000ED00;
    private static final int AIRCR = 0xE000ED0C;
    private static final int DHCSR = 0xE000EDF0;
    private static final Progress PROGRESS = (current, total, label) ->
    {
        check(total > 0 && current >= 0 && current <= total && !label.isEmpty(), "progress range");
    };

    /*! \brief Операция, которая обязана завершиться отказом. */
    private interface Operation
    {
        void run() throws IOException;
    }

    /*! \brief Проверять инварианты независимо от параметров виртуальной машины Java. */
    private static void check(boolean value, String message)
    {
        if (!value)
        {
            throw new AssertionError(message);
        }
    }

    /*! \brief Отличать ожидаемый отказ от неожиданного исключения. */
    private static void reject(Operation operation, String text) throws IOException
    {
        try
        {
            operation.run();
            throw new AssertionError("Expected failure " + text);
        }
        catch (IOException expected)
        {
            check(expected.getMessage().contains(text), expected.getMessage());
        }
    }

    /*! \brief Использовать ту же строгую модель контроллера Flash, что и при тесте непосредственных команд. */
    private static final class Board implements ProbeLink
    {
        final Stm32FlashTest.Chip chip;
        final TargetProfile target;
        final byte[] ram;
        final BitSet verified = new BitSet();
        final BitSet erased = new BitSet();
        int cpu;
        int halts;
        int resets;
        int ramWrites;
        int shortAt = -1;
        int corruptFlash = -1;
        boolean corruptRam;

        /*! \brief Исходно ядро работает, Flash пуста, ОЗУ заполнено контрольным шаблоном. */
        Board(boolean f4) throws IOException
        {
            int id = f4 ? TargetProfile.F4 : TargetProfile.F1;
            chip = new Stm32FlashTest.Chip(id, f4 ? 512 : 64);
            cpu = f4 ? 0x410FC241 : 0x411FC231;
            chip.halted = false;
            Arrays.fill(chip.memory, (byte)0xFF);
            ram = new byte[f4 ? 131072 : 20480];
            Arrays.fill(ram, (byte)0x7C);
            Region flash = new Region("Flash", BANK, chip.memory.length, 1024,
                f4 ? new int[] {16384, 16384, 16384, 16384, 65536, 131072, 131072, 131072} : null);
            Region bank = new Region("SRAM", SRAM, ram.length, 1024, null);
            String name = f4 ? "STM32F405" : "STM32F103C8";
            target = new TargetProfile(name, name, id, 0, false, flash, new Region[] {bank}, new String[] {"st-link"});
        }

        /*! \return Минимальный BIN с явным смещением в основной Flash. */
        FirmwareImage bin(int offset, byte... data) throws IOException
        {
            return FirmwareImage.parse(target.flash, "sample.bin", BANK + offset, data);
        }

        /*! \return Доступно ли полуслово на виртуальной шине. */
        @Override
        public boolean supportsHalfwordWrite()
        {
            return chip.halfwords;
        }

        /*! \brief Учитывать все прочитанные после закрытия Flash байты, включая отсутствующие в файле. */
        @Override
        public byte[] read(int address, int length)
        {
            if (address >= SRAM && address < SRAM + ram.length)
            {
                check(address + length <= SRAM + ram.length, "RAM read out of range");
                return Arrays.copyOfRange(ram, address - SRAM, address - SRAM + length);
            }
            byte[] data = chip.read(address, length);
            if (address >= BANK && address < BANK + chip.memory.length)
            {
                int offset = address - BANK;
                if (offset <= shortAt && shortAt < offset + length)
                {
                    return Arrays.copyOf(data, length - 1);
                }
                if (chip.erases > 0 && (chip.control & chip.lock) != 0)
                {
                    verified.set(offset, offset + length);
                }
            }
            return data;
        }

        /*! \brief Принять запрос только к эмулируемым регистрам. */
        @Override
        public int read32(int address)
        {
            if (address == CPUID)
            {
                return cpu;
            }
            if (address == AIRCR)
            {
                return 0xFA050300;
            }
            return chip.read32(address);
        }

        /*! \brief Разрешать сброс лишь после полной сверки изменённых секторов, включая их незатронутые байты. */
        @Override
        public void write32(int address, int value) throws IOException
        {
            if (address == DHCSR)
            {
                check(value == 0xA05F0003 && !chip.halted, "unexpected CPU control");
                ++halts;
                chip.halted = true;
                return;
            }
            if (address == AIRCR)
            {
                chip.locked();
                check(value == 0x05FA0304 && chip.halted && resets == 0, "incorrect reset sequence");
                check(verified.equals(erased), "reset before full verification");
                ++resets;
                chip.halted = false;
                return;
            }
            int before = chip.erases;
            chip.write32(address, value);
            if (chip.erases != before)
            {
                int index = chip.f4 ? (value >>> 3) & 15 : (chip.page - BANK) / 1024;
                int first = target.flash.start(index);
                int last = target.flash.start(index + 1);
                check(erased.nextSetBit(first) < 0, "duplicate or out-of-order erase");
                erased.set(first, last);
                verified.clear(first, last);
            }
        }

        /*! \brief Смоделировать потерю данных вне файла или несовпадение при чтении ОЗУ. */
        @Override
        public void write(int address, byte[] bytes) throws IOException
        {
            if (address >= SRAM && address < SRAM + ram.length)
            {
                check(chip.halted && address + bytes.length <= SRAM + ram.length, "unsafe RAM write");
                System.arraycopy(bytes, 0, ram, address - SRAM, bytes.length);
                if (corruptRam)
                {
                    ram[address - SRAM] ^= 1;
                }
                ++ramWrites;
                return;
            }
            chip.write(address, bytes);
            int sector = target.flash.page(address - BANK);
            verified.clear(target.flash.start(sector), target.flash.start(sector + 1));
            if (corruptFlash >= 0)
            {
                chip.memory[corruptFlash] ^= 1;
                corruptFlash = -1;
            }
        }

        /*! \brief Убедиться, что ни одна команда Flash или сброса не прошла. */
        void untouched()
        {
            check(chip.erases == 0 && chip.writes == 0 && chip.programAddresses.isEmpty(), "preflight changed Flash");
            check(resets == 0 && ramWrites == 0, "unexpected CPU reset or RAM access");
        }

        /*! \brief Для виртуального транспорта закрывать нечего. */
        @Override
        public void close()
        {
        }
    }

    /*! \brief HEX в секторах 0, 1, 4. Сектор 1 уже совпадает. Явное FF должно перезаписать прежнее значение. */
    private static void sparseHex() throws IOException
    {
        Board board = new Board(true);
        byte[] content = board.chip.memory;
        content[0] = 0x12;
        content[3] = 0x34;
        content[0x300] = 0x23;
        content[0x3FFF] = 0x11;
        content[0x4010] = 0x5C;
        content[0x8002] = 0x35;
        content[0x10000] = 0x13;
        content[0x1FFFF] = 0x55;
        byte[] expected = content.clone();
        expected[1] = (byte)0xAA;
        expected[2] = 0x55;
        expected[0x300] = (byte)0xFF;
        expected[0x10100] = 0x42;
        String hex = ":020000040800F2\n:02000100AA55FE\n:01030000FFFD\n:014010005C53\n:020000040801F1\n:0101000042BC\n:00000001FF\n";
        FirmwareImage image = FirmwareImage.parse(board.target.flash, "sparse.hex", 0, hex.getBytes(StandardCharsets.US_ASCII));
        check(image.pages.cardinality() == 3 && image.occupied.cardinality() == 5, "invalid sparse image");
        MemoryJobs.program(board, board.target, image, true, true, PROGRESS);
        check(Arrays.equals(content, expected), "HEX holes or neighbors overwritten");
        check(board.erased.cardinality() == 16384 + 65536 && !board.erased.get(0x4010), "unchanged sector erased");
        check(board.halts == 1 && board.resets == 1 && board.chip.erases == 2, "wrong command count");
        int writes = board.chip.writes;
        MemoryJobs.compare(board, image, PROGRESS);
        MemoryJobs.program(board, board.target, image, true, false, PROGRESS);
        check(board.chip.writes == writes && board.resets == 1 && board.chip.halted, "repeated image modified Flash or reset");
        board.chip.locked();
    }

    /*! \brief BIN пересекает границу страниц F103 и начинается с нечётного адреса. */
    private static void partialBin() throws IOException
    {
        Board board = new Board(false);
        byte[] content = board.chip.memory;
        content[0] = 0x36;
        content[1022] = 0x04;
        content[1026] = 0x02;
        content[2047] = 0x37;
        byte[] expected = content.clone();
        byte[] file = {1, 2, 3};
        System.arraycopy(file, 0, expected, 1023, file.length);
        MemoryJobs.program(board, board.target, board.bin(1023, file), false, false, PROGRESS);
        check(Arrays.equals(content, expected) && board.chip.erases == 2, "BIN crossed page boundary incorrectly");
        check(board.chip.halted && board.resets == 0 && board.erased.equals(board.verified), "missing page verification");
        board.chip.locked();
    }

    /*! \brief Не записывать устаревшие правки, если последний байт уже изменился с момента чтения. */
    private static void staleBuffer() throws IOException
    {
        Board board = new Board(false);
        Region flash = board.target.flash;
        byte[] before = Arrays.copyOfRange(board.chip.memory, 1023, 1026);
        byte[] after = {17, 18, 19};
        FirmwareImage image = FirmwareImage.edited(flash, flash.base + 1023, before, after);
        board.chip.memory[1025] ^= 1;
        reject(() -> MemoryJobs.program(board, board.target, image, false, true, PROGRESS), "0x08000401");
        check(board.chip.erases == 0 && board.resets == 0, "stale Flash snapshot modified first page");
        board.chip.memory[1025] ^= 1;
        MemoryJobs.program(board, board.target, image, false, false, PROGRESS);
        check(Arrays.equals(Arrays.copyOfRange(board.chip.memory, 1023, 1026), after), "valid edited page rejected");
        Region ram = board.target.ram[0];
        byte[] oldRam = Arrays.copyOf(board.ram, 1025);
        byte[] updated = oldRam.clone();
        updated[0] ^= 1;
        board.ram[1024] ^= 1;
        reject(() -> MemoryJobs.writeRam(board, board.target, ram, SRAM, updated, oldRam, PROGRESS), "0x20000400");
        check(board.ramWrites == 0, "stale RAM snapshot modified first block");
        board.ram[1024] ^= 1;
        MemoryJobs.writeRam(board, board.target, ram, SRAM, updated, oldRam, PROGRESS);
        check(board.ram[0] == updated[0] && board.ramWrites == 2, "edited RAM was not verified");
    }

    /*! \brief Не начинать стирание при ошибке любого этапа подготовки, включая чтение последней страницы. */
    private static void preflight() throws IOException
    {
        Board board = new Board(false);
        FirmwareImage image = board.bin(1023, (byte)1, (byte)2);
        Operation program = () -> MemoryJobs.program(board, board.target, image, false, true, PROGRESS);
        board.cpu = 0x410FC241;
        reject(program, "Ядро");
        board.cpu = 0x991FC231;
        reject(program, "Ядро");
        board.cpu = 0x411FC231;
        board.chip.hardwareId = 0x413;
        reject(program, "Модель");
        board.chip.hardwareId = 0x410;
        board.chip.kib = 128;
        reject(program, "Модель");
        board.chip.kib = 64;
        board.chip.halfwords = false;
        reject(program, "полусловами");
        board.chip.halfwords = true;
        board.chip.writeMask &= ~1;
        reject(program, "защищена");
        reject(() -> MemoryJobs.erase(board, board.target, 0, 1, PROGRESS), "защищена");
        board.chip.writeMask = -1;
        board.chip.options = 2;
        reject(program, "защита");
        board.chip.options = 0;
        board.shortAt = 2047;
        reject(program, "Неполный");
        check(board.chip.halted && board.halts == 1, "failed to halt before backup");
        board.untouched();
    }

    /*! \brief При потере связи или порче соседнего байта не сбрасывать ядро и не трогать следующую страницу. */
    private static void failures() throws IOException
    {
        for (boolean brokenLink : new boolean[] {false, true})
        {
            Board board = new Board(false);
            board.chip.failWrite = brokenLink;
            board.corruptFlash = 15;
            FirmwareImage image = board.bin(1023, (byte)1, (byte)2);
            reject(() -> MemoryJobs.program(board, board.target, image, false, true, PROGRESS), brokenLink ? "wire fault" : "0x0800000F");
            check(board.chip.halted && board.resets == 0 && board.chip.erases == 1, "reset or further erase after failure");
            board.chip.locked();
        }
    }

    /*! \brief Стереть запрошенный диапазон, пропустить пустую страницу и сохранить соседние. */
    private static void erase() throws IOException
    {
        Board board = new Board(false);
        reject(() -> MemoryJobs.erase(board, board.target, -1, 0, PROGRESS), "границы");
        reject(() -> MemoryJobs.erase(board, board.target, 1, 0, PROGRESS), "границы");
        reject(() -> MemoryJobs.erase(board, board.target, 1, 64, PROGRESS), "границы");
        board.untouched();
        byte[] content = board.chip.memory;
        content[1023] = 1;
        content[1024] = 2;
        content[4095] = 3;
        content[4096] = 4;
        byte[] expected = content.clone();
        Arrays.fill(expected, 1024, 4096, (byte)0xFF);
        MemoryJobs.erase(board, board.target, 1, 3, PROGRESS);
        check(Arrays.equals(content, expected) && board.chip.erases == 2, "incorrect page erase");
        check(board.chip.programAddresses.isEmpty() && board.verified.equals(board.erased), "erase wrote data or skipped verify");
        check(board.resets == 0 && board.chip.halted, "unrequested reset");
        board.chip.locked();
    }

    /*! \brief Ограничить запись ОЗУ выбранным банком при остановленном ядре, проверять каждый блок отдельно. */
    private static void ram() throws IOException
    {
        Board board = new Board(false);
        Region area = board.target.ram[0];
        Region fake = new Region("Fake", SRAM, board.ram.length, 1024, null);
        byte[] data = new byte[1025];
        Arrays.fill(data, (byte)0x5A);
        Operation write = () -> MemoryJobs.writeRam(board, board.target, area, SRAM + 3, data, PROGRESS);
        reject(write, "остановите");
        check(board.halts == 0, "implicitly halted CPU");
        board.chip.halted = true;
        reject(() -> MemoryJobs.writeRam(board, board.target, fake, SRAM, data, PROGRESS), "банк");
        reject(() -> MemoryJobs.writeRam(board, board.target, area, SRAM + area.size - 1024, data, PROGRESS), "пределами");
        board.chip.hardwareId = 0x413;
        reject(write, "DEV_ID");
        board.untouched();
        board.chip.hardwareId = 0x410;
        byte[] expected = board.ram.clone();
        System.arraycopy(data, 0, expected, 3, data.length);
        write.run();
        check(Arrays.equals(board.ram, expected) && board.ramWrites == 2, "RAM neighbors or chunk boundary");
        board.corruptRam = true;
        reject(write, "0x20000003");
        check(board.ramWrites == 3 && board.resets == 0 && board.chip.writes == 0, "continued after failed RAM verify");
        board.corruptRam = false;
        Progress unexpectedResume = (done, total, text) -> board.chip.halted = false;
        reject(() -> MemoryJobs.writeRam(board, board.target, area, SRAM, data, unexpectedResume), "остановите");
        check(board.ramWrites == 4 && !board.chip.halted, "RAM transfer continued after CPU resumed");
    }

    /*! \brief Проверить сохранение соседних данных eNVM, проверку прав до чтения и границу резерва MSS. */
    private static void smartFusion() throws IOException
    {
        Region envm = new Region("eNVM", 0x60000000, 524288, 128, null);
        Region ram = new Region("eSRAM", SRAM, 65536, 256, null);
        TargetProfile target = new TargetProfile("A2F500", "A2F500", 0, -1, true, envm, new Region[] {ram}, new String[] {"jlink"});
        SmartFusionFlashTest.Envm chip = new SmartFusionFlashTest.Envm(2048);
        int writable = (chip.page + 1) * 128;
        byte[] replacement = {0, 1, 2, 3};
        byte[] expected = chip.array.clone();
        System.arraycopy(replacement, 0, expected, 7, replacement.length);
        FirmwareImage image = FirmwareImage.parse(envm, "partial.bin", chip.address + 7, replacement);
        reject(() -> MemoryJobs.programMss(chip, target, image, 0, false, PROGRESS), "Libero");
        reject(() -> MemoryJobs.programMss(chip, target, image, writable - 128, false, PROGRESS), "Libero");
        check(chip.reads == 0 && chip.queries == 0, "accessed reserved area");
        chip.esramControl = 0x10006410;
        reject(() -> MemoryJobs.writeRam(chip, target, ram, SRAM, replacement, PROGRESS), "регистры");
        chip.dhcsr = 1;
        reject(() -> MemoryJobs.programMss(chip, target, image, writable, false, PROGRESS), "регистры");
        check(chip.queries == 0 && chip.ramWrites == 0 && chip.discards == 0, "unidentified Cortex-M3 modified");
        chip.esramControl = 0;
        chip.dhcsr = 0x30003;
        chip.deviceStatus = 2;
        reject(() -> MemoryJobs.writeRam(chip, target, ram, SRAM, replacement, PROGRESS), "питание");
        chip.deviceStatus = 0x47;
        MemoryJobs.writeRam(chip, target, ram, SRAM, replacement, PROGRESS);
        check(chip.ramWrites == 1 && Arrays.equals(Arrays.copyOf(chip.ram, replacement.length), replacement), "MSS RAM");
        check(chip.discards == 0 && chip.queries == 0, "RAM operation touched eNVM");
        /* Прерванная запись оставила в буфере запрошенные байты, но в массиве остались старые данные. */
        chip.staged = true;
        Arrays.fill(chip.buffer, (byte)0x55);
        System.arraycopy(replacement, 0, chip.buffer, 7, replacement.length);
        MemoryJobs.programMss(chip, target, image, writable, false, PROGRESS);
        check(Arrays.equals(chip.array, expected) && chip.programs == 1 && chip.discards == 2, "stale buffer mistaken for physical page");
        chip.staged = true;
        Arrays.fill(chip.buffer, (byte)0xAA);
        MemoryJobs.programMss(chip, target, image, writable, false, PROGRESS);
        check(chip.programs == 1 && chip.discards == 3 && !chip.staged, "unchanged eNVM page written twice");
        chip.flags = 4;
        reject(() -> MemoryJobs.programMss(chip, target, image, writable, true, PROGRESS), "защищена");
        check(chip.programs == 1 && chip.discards == 3 && Arrays.equals(chip.array, expected), "protected page changed");
    }

    /*! \brief Пройти все сценарии без Android и оборудования. */
    public static void main(String[] args) throws IOException
    {
        sparseHex();
        partialBin();
        staleBuffer();
        preflight();
        failures();
        erase();
        ram();
        smartFusion();
        System.out.println("OK: MemoryJobs sparse HEX and BIN, full verification, erase, preflight, failures, halted RAM and eNVM");
    }
}
