/*!
 * \file DebugTest.java
 * \brief Проверка функций отладчика на локальной модели Cortex-M.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Random;

/*! \brief Самодостаточные тесты без USB, Android, JUnit или физической платы. */
public final class DebugTest
{
    private static final int FLASH = 0x08000000;
    private static final int RAM = 0x20000000;
    private static final DebugData MAP = new DebugData("STM32F405RG", FLASH, 1024 * 1024, RAM, 128 * 1024);
    private static int assertions;

    /*! \brief Операция c ожидаемой ошибкой. */
    private interface Checked
    {
        /*! \brief Запустить проверяемое действие. */
        void run() throws IOException;
    }

    /*! \brief Модель памяти и команд DCRSR с контролем доступа. */
    private static final class FakeLink implements ProbeLink
    {
        final Map<Integer, Byte> memory = new HashMap<>();
        final List<Integer> reads = new ArrayList<>();
        final List<Integer> writes = new ArrayList<>();
        final int[] registers = new int[19];
        int shortAddress = -1;
        int forbidden = -1;

        /*! \brief Подготовить идентификатор Cortex-M4 и область тестовых данных. */
        FakeLink()
        {
            put(CortexDebug.CPUID, 0x410FC241);
            put(CortexDebug.DHCSR, 1);
            put(CortexDebug.VTOR, FLASH);
            put(0xE0042000, 0x100F6413);
            put(0xE0002000, 0x20);
            put(0xE0001000, 0x20000000);
            registers[13] = RAM;
            registers[14] = FLASH + 5;
            registers[15] = FLASH;
            registers[16] = 0x01000000;
            registers[17] = RAM + 64;
            registers[18] = RAM + 128;
        }

        /*! \brief Переключить модель в состояние паузы. */
        void halt()
        {
            put(CortexDebug.DHCSR, 0x30003);
        }

        /*! \brief Записать тестовую величину без регистрации операции отладчика. */
        void put(int address, int value)
        {
            for (int i = 0; i < 4; ++i)
            {
                memory.put(address + i, (byte)(value >>> (8 * i)));
            }
        }

        /*! \brief Вернуть нули для неинициализированных байт. */
        @Override
        public byte[] read(int address, int length) throws IOException
        {
            if (address == forbidden)
            {
                throw new AssertionError("Unexpected read " + DebugData.hex(address));
            }
            reads.add(address);
            byte[] data = new byte[address == shortAddress ? length - 1 : length];
            for (int i = 0; i < data.length; ++i)
            {
                data[i] = memory.getOrDefault(address + i, (byte)0);
            }
            return data;
        }

        /*! \brief Эмулировать выбор регистра процессора без доступа к устройству. */
        @Override
        public void write(int address, byte[] bytes) throws IOException
        {
            writes.add(address);
            if (address == 0x40020018)
            {
                int data = DebugData.word(bytes, 0);
                put(0x40020014, (read32(0x40020014) | (data & 0xFFFF)) & ~(data >>> 16));
            }
            else if (address == 0xE0002000)
            {
                put(address, (read32(address) & ~3) | (DebugData.word(bytes, 0) & 1));
            }
            else if (address == 0xE000EDF4)
            {
                int command = DebugData.word(bytes, 0);
                if ((command & 0x10000) == 0)
                {
                    put(0xE000EDF8, registers[command]);
                }
                else
                {
                    registers[command & 31] = read32(0xE000EDF8);
                }
            }
            else
            {
                for (int i = 0; i < bytes.length; ++i)
                {
                    memory.put(address + i, bytes[i]);
                }
            }
        }

        /*! \brief У модели нет открытых ресурсов. */
        @Override
        public void close()
        {
        }
    }

    /*! \brief Проверка не зависит от ключа JVM -ea. */
    private static void check(boolean value, String test)
    {
        ++assertions;
        if (!value)
        {
            throw new AssertionError(test);
        }
    }

    /*! \brief Требовать контролируемый отказ без необработанных ошибок. */
    private static void fails(Checked action)
    {
        try
        {
            action.run();
            throw new AssertionError("Expected IOException");
        }
        catch (IOException expected)
        {
            ++assertions;
        }
    }

    /*! \brief Диапазоны, байтовое представление, значения, поиск и история измерений. */
    private static void data() throws IOException
    {
        check(DebugData.remaining(-16, 16, -1) == 1, "end uint32");
        check(DebugData.remaining(-16, 17, -1) == 0, "wrapped map");
        check(DebugData.address(" FfFfFfFf ") == -1, "unsigned address");
        fails(() -> DebugData.address("0x100000000"));
        fails(() -> MAP.check(FLASH, 4, true));
        fails(() -> MAP.check(RAM + 1, 2, true));
        fails(() -> MAP.check(RAM + MAP.ramSize, 1, true));

        String[] limits = {"255", "-128", "65535", "-32768", "4294967295", "-2147483648", "1.25"};
        for (int type = 0; type < limits.length; ++type)
        {
            int value = DebugData.parse(type, limits[type]);
            check(DebugData.display(type, value).equals(limits[type]), "number " + type);
            check(DebugData.bits(DebugData.encode(type, value), 0, type) == value, "bits " + type);
        }
        check(DebugData.display(3, DebugData.parse(3, "0xFFFF")).equals("-1"), "signed hex");
        check(DebugData.number(6, DebugData.parse(6, "1,5")) == 1.5, "float comma");
        fails(() -> DebugData.parse(0, "-1"));
        fails(() -> DebugData.parse(1, "128"));
        fails(() -> DebugData.parse(2, "65536"));
        fails(() -> DebugData.parse(3, "-32769"));
        fails(() -> DebugData.parse(4, "4294967296"));
        fails(() -> DebugData.parse(5, "2147483648"));
        fails(() -> DebugData.parse(6, "NaN"));
        fails(() -> DebugData.parse(6, "Infinity"));

        DebugData.Search first = new DebugData.Search(RAM, 0, new byte[] {1, 25, 4, 25, 2}, 0, 25, null);
        check(first.found.cardinality() == 2, "search");
        DebugData.Search next = new DebugData.Search(RAM, 0, new byte[] {27, 24, 4, 27, 27}, 6, 0, first);
        check(next.found.cardinality() == 1 && next.found.get(3), "refinement");
        fails(() -> new DebugData.Search(RAM, 0, new byte[3], 0, 0, first));
        fails(() -> new DebugData.Search(RAM, 2, new byte[3], 0, 0, null));
        fails(() -> new DebugData.Search(RAM, 0, new byte[DebugData.SEARCH_LIMIT + 1], 0, 0, null));
        DebugWatch watch = new DebugWatch(MAP, RAM, 4);
        watch.condition = 4;
        check(!watch.fresh && !watch.append(0, 42) && watch.append(1, 43) && watch.fresh, "watch condition and fresh value");
        for (int i = 0; i < DebugWatch.CAPACITY; ++i)
        {
            watch.append(i + 2, i);
        }
        check(watch.count == 4096 && watch.last() == 4095 && watch.series(256)[0] == 3840, "ring");
        String csv = new String(watch.csv(), StandardCharsets.UTF_8);
        check(csv.startsWith("unix_ms,address,type,value\n2,0x20000000,uint32,0\n") && csv.endsWith("4097,0x20000000,uint32,4095\n"), "csv");
        FakeLink link = new FakeLink();
        link.put(RAM, 5);
        check(DebugWatch.sample(link, MAP, Collections.singletonList(watch))[0] == 5 && link.writes.isEmpty(), "read-only sample");
        fails(() -> watch.write(link, MAP, 5, 6));
        check(link.writes.isEmpty(), "no running memory write");
        link.halt();
        fails(() -> watch.write(link, MAP, 12, 6));
        check(link.writes.isEmpty(), "no stale write");
        watch.write(link, MAP, 5, 6);
        check(link.read32(RAM) == 6, "memory verified");
        link.shortAddress = RAM;
        fails(() -> DebugData.read(link, RAM, 4));
    }

    /*! \brief Диагностика, обычный и расширенный кадры, защита от чтения по ложному PC. */
    private static void processor() throws IOException
    {
        FakeLink link = new FakeLink();
        link.put(CortexDebug.ICSR, 3);
        link.put(0xE000ED28, 0x8200);
        link.put(0xE000ED2C, 0x40000000);
        link.put(0xE000ED38, 0xDEADBEEF);
        CortexFault live = new CortexFault(link, MAP, null);
        String report = live.report.toString();
        check(report.contains("HardFault") && report.contains("PRECISERR") && report.contains("0xDEADBEEF"), "fault flag");
        check(link.writes.isEmpty() && !live.canInspect, "running fault is read-only");
        fails(() -> CortexDebug.stack(link, MAP, null, false));
        check(link.writes.isEmpty(), "stack requires halt");

        link.halt();
        link.registers[14] = 0xFFFFFFFD;
        link.registers[16] = 0x01000003;
        link.put(RAM, FLASH + 33);
        link.put(RAM + 4, 0xFF000001);
        link.put(RAM + 128 + 20, FLASH + 5);
        link.put(RAM + 128 + 24, FLASH + 256);
        link.put(RAM + 128 + 28, 0x01000000);
        link.put(FLASH, 0xF87EF000);
        link.put(FLASH + 256, -1);
        CortexFault halted = new CortexFault(link, MAP, null);
        check(halted.canInspect && halted.pc == FLASH + 256, "stacked PC");
        check(halted.report.toString().contains("FF") && halted.report.toString().contains("Прямой вызов"), "BL and erased flash");
        check(link.writes.stream().allMatch(address -> address == 0xE000EDF4), "register selection only");
        String stack = CortexDebug.stack(link, MAP, null, true);
        check(stack.contains("08000021") && !stack.contains("FF000001"), "return filter");
        link.registers[14] = 0xFFFFFFED;
        CortexFault fpu = new CortexFault(link, MAP, null);
        check(fpu.canInspect && fpu.report.toString().contains("FPU") && fpu.report.toString().contains("0x200000E8"), "extended frame");
        link.put(0xE000ED28, 0x1000);
        link.forbidden = RAM + 128;
        check(!new CortexFault(link, MAP, null).canInspect, "stacking fault");
        link.put(0xE000ED28, 0);
        link.registers[18] = RAM + MAP.ramSize - 32;
        check(!new CortexFault(link, MAP, null).canInspect, "extended frame bounds");
        link.forbidden = FLASH + 256;
        link.registers[18] = RAM + 128;
        link.put(RAM + 128 + 28, 0);
        check(!new CortexFault(link, MAP, null).canInspect, "invalid xPSR");

        CortexDebug.writeRegister(link, MAP, 0, 0, 0x1234);
        check(link.registers[0] == 0x1234, "DCRSR write");
        fails(() -> CortexDebug.writeRegister(link, MAP, 0, 0, 5));
        fails(() -> CortexDebug.writeRegister(link, MAP, 15, FLASH, 0x40000000));
        fails(() -> CortexDebug.writeRegister(link, MAP, 16, 0x01000003, 0));
        link.put(CortexDebug.CPUID, 0x410FC600);
        fails(() -> CortexDebug.checkCore(link));
    }

    /*! \brief Не перезаписывать занятые FPB или DWT, восстанавливать исходное состояние. */
    private static void points() throws IOException
    {
        FakeLink link = new FakeLink();
        CortexPoints points = new CortexPoints();
        fails(() -> points.breakpoint(link, MAP, FLASH));
        check(link.writes.isEmpty(), "points require pause");
        link.halt();
        fails(() -> points.breakpoint(link, MAP, RAM));
        fails(() -> points.breakpoint(link, MAP, FLASH + 1));
        points.breakpoint(link, MAP, FLASH);
        points.breakpoint(link, MAP, FLASH + 2);
        check(link.read32(0xE0002008) == 0x48000001 && link.read32(0xE000200C) == 0x88000001, "FPB halves");
        fails(() -> points.breakpoint(link, MAP, FLASH));
        fails(() -> points.breakpoint(link, MAP, FLASH + 4));
        points.remove(link, points.items().get(0));
        check((link.read32(0xE0002000) & 1) != 0, "FPB retained");
        points.remove(link, points.items().get(0));
        check((link.read32(0xE0002000) & 1) == 0, "FPB restored");
        link.put(0xE0002000, 0x10000011);
        points.breakpoint(link, MAP, RAM);
        check(link.read32(0xE0002008) == 0x20000001, "FPB v2");
        link.put(0xE0002008, 0x20000005);
        fails(() -> points.remove(link, points.items().get(0)));
        check(link.read32(0xE0002008) == 0x20000005, "do not clear someone else's slot");
        link.put(0xE000EDFC, 4);
        link.put(0xE0001028, 7);
        link.put(0xE0001030, 5);
        fails(() -> points.watchpoint(link, MAP, RAM + 1, 4));
        fails(() -> points.watchpoint(link, MAP, FLASH, 4));
        points.watchpoint(link, MAP, RAM, 4);
        check(link.read32(0xE0001030) == RAM && link.read32(0xE0001034) == 2 && link.read32(0xE0001038) == 6, "DWT write");
        points.catchFault(link);
        check((link.read32(0xE000EDFC) & 0x01000404) == 0x01000404, "DEMCR enables");
        points.remove(link, points.items().get(1));
        check((link.read32(0xE000EDFC) & 0x404) == 4, "vector catch removed");
        link.put(0xE0001038, 0x01000206);
        points.remove(link, points.items().get(0));
        check(link.read32(0xE0001030) == 5 && link.read32(0xE0001028) == 7, "DWT restored, other slot retained");
        link.put(0xE0001000, -1);
        link.forbidden = 0xE0001028;
        fails(() -> points.watchpoint(link, MAP, RAM, 4));
        link.put(0xE000EDFC, -1);
        int before = link.writes.size();
        fails(() -> points.watchpoint(link, MAP, RAM, 4));
        fails(() -> points.catchFault(link));
        check(link.writes.size() == before, "invalid DEMCR cannot be rewritten");
    }

    /*! \brief Проверка кодировок, прямых переходов и обрезанного 32-битного кода. */
    private static void thumb()
    {
        check(Thumb.decode(FLASH, 0xB510, 0).equals("push {r4, lr}"), "push");
        check(Thumb.decode(FLASH, 0xBD10, 0).equals("pop {r4, pc}"), "pop");
        check(Thumb.decode(FLASH, 0x4770, 0).equals("bx lr"), "bx");
        check(Thumb.decode(FLASH, 0x202A, 0).equals("movs r0, #42"), "movs");
        check(Thumb.decode(FLASH, 0xE7FE, 0).endsWith("0x08000000"), "negative b");
        check(Thumb.decode(FLASH, 0xF000, 0xF87E).equals("bl 0x08000100"), "positive BL");
        check(Thumb.decode(FLASH, 0xF7FF, 0xFFFE).equals("bl 0x08000000"), "negative BL");
        check(Thumb.decode(FLASH, 0xF3BF, 0x8F4F).equals("dsb"), "barrier");
        check(Thumb.decode(FLASH, 0xF8D0, 0x1004).equals("ldr.w r1, [r0, #4]"), "ldr.w");
        check(Thumb.decode(FLASH, 0xF240, 0x0130).equals("movw r1, #48"), "movw");
        check(!Thumb.calls(FLASH, new byte[] {0, (byte)0xF0, 0x7E, (byte)0xF8}, FLASH + 2), "wrong BL target");
        check(Thumb.listing(FLASH, new byte[] {0, (byte)0xF0}, 1, null).contains("…"), "truncated wide");
        for (int value = 0; value < 65536; ++value)
        {
            if (Thumb.decode(FLASH, value, value ^ 65535).isEmpty())
            {
                throw new AssertionError("Undecoded word " + value);
            }
        }
    }

    /*! \brief Тестовый ELF с функцией Thumb, объектом ОЗУ и физическим размещением .data во Flash. */
    private static byte[] image()
    {
        ByteBuffer data = ByteBuffer.allocate(320).order(ByteOrder.LITTLE_ENDIAN);
        data.putInt(0, 0x464C457F).put(4, (byte)1).put(5, (byte)1).put(6, (byte)1);
        data.putShort(16, (short)2).putShort(18, (short)40).putInt(20, 1).putInt(28, 52).putInt(32, 96);
        data.putShort(40, (short)52).putShort(42, (short)32).putShort(44, (short)1);
        data.putShort(46, (short)40).putShort(48, (short)4);
        data.putInt(52, 1).putInt(56, 84).putInt(60, RAM).putInt(64, FLASH).putInt(68, 4).putInt(72, 12);
        data.putInt(84, 0x12345678);
        data.putInt(140, 1).putInt(152, 84).putInt(156, 4);
        data.putInt(180, 3).putInt(192, 256).putInt(196, 16);
        data.putInt(220, 2).putInt(232, 272).putInt(236, 48).putInt(240, 2).putInt(252, 16);
        System.arraycopy("\0foo\0counter\0".getBytes(StandardCharsets.UTF_8), 0, data.array(), 256, 13);
        data.putInt(288, 1).putInt(292, FLASH + 1).putInt(296, 32).put(300, (byte)2).putShort(302, (short)1);
        data.putInt(304, 5).putInt(308, RAM).putInt(312, 4).put(316, (byte)1).putShort(318, (short)1);
        return data.array();
    }

    /*! \brief Разбор ELF и MAP и запрет выхода за границы файла при повреждениях. */
    private static void symbols() throws IOException
    {
        ElfImage file = new ElfImage("demo.elf", image(), MAP);
        check(file.symbol(FLASH + 1).equals("foo") && file.symbol(FLASH + 4).equals("foo+0x4"), "Thumb symbols");
        check(file.symbol(RAM).equals("counter") && file.symbol(RAM + 6).isEmpty(), "VMA object");
        FakeLink link = new FakeLink();
        link.put(FLASH, 0x12345678);
        check(file.verify(link).complete && link.reads.equals(Collections.singletonList(FLASH)), "LMA verification");
        link.put(FLASH, 0x12AB5678);
        ElfImage.Check mismatch = file.verify(link);
        check(mismatch.mismatch && mismatch.report.contains("0x08000002") && link.writes.isEmpty(), "ELF mismatch");
        byte[] limited = image();
        ByteBuffer.wrap(limited).order(ByteOrder.LITTLE_ENDIAN).putInt(64, FLASH - 2);
        link.put(FLASH, 0x1234);
        ElfImage.Check partial = new ElfImage("small.axf", limited, MAP).verify(link);
        check(!partial.complete && !partial.mismatch, "partial verification");
        byte[] invalid = image();
        ByteBuffer.wrap(invalid).order(ByteOrder.LITTLE_ENDIAN).putInt(56, -1);
        fails(() -> new ElfImage("bad.elf", invalid, MAP));
        for (int length = 0; length < 320; ++length)
        {
            byte[] truncated = Arrays.copyOf(image(), length);
            fails(() -> new ElfImage("cut.elf", truncated, MAP));
        }
        Random random = new Random(0x413);
        for (int i = 0; i < 500; ++i)
        {
            byte[] data = image();
            data[random.nextInt(data.length)] = (byte)random.nextInt();
            try
            {
                new ElfImage("input.elf", data, MAP);
            }
            catch (IOException expected)
            {
                /* Отказ ожидается только для повреждённых служебных полей. */
            }
        }
        byte[] text = "  0x08000001   main\ncounter 0x20000020 Data 4\n0xF0000000 unsafe\n".getBytes(StandardCharsets.UTF_8);
        ElfImage names = new ElfImage("example.MAP", text, MAP);
        check(names.symbols.size() == 2 && names.symbol(FLASH).equals("main") && names.symbol(RAM + 32).equals("counter"), "MAP");
        fails(() -> names.verify(link));
        byte[] bom = "\uFEFF08000001 start\r\n020000000 skip\r20000000 value".getBytes(StandardCharsets.UTF_8);
        ElfImage mixed = new ElfImage("mixed.map", bom, MAP);
        check(mixed.symbols.size() == 2 && mixed.symbol(FLASH).equals("start") && mixed.symbol(RAM).equals("value"), "MAP UTF-8 CRLF");
        fails(() -> new ElfImage("huge.map", new byte[65537], MAP));
    }

    /*! \brief Ограничения SVD, декодирование UART, расчёт тактирования и контрольная сумма. */
    private static void peripheral() throws IOException
    {
        String start = "<device><size>32</size><peripherals><peripheral><name>Test</name><baseAddress>0x40000000</baseAddress><registers>";
        String end = "</registers></peripheral></peripherals></device>";
        String contents = "<register><name>CR</name><addressOffset>4</addressOffset><fields><field><name>MODE</name>"
            + "<bitRange>[7:4]</bitRange></field></fields></register>"
            + "<register><name>FIFO</name><addressOffset>8</addressOffset><readAction>clear</readAction></register>"
            + "<register><name>WO</name><addressOffset>12</addressOffset><access>write-only</access></register>"
            + "<register><name>BAD</name><addressOffset>0xA0000000</addressOffset></register>";
        DebugSvd svd = new DebugSvd("test.svd", (start + contents + end).getBytes(StandardCharsets.UTF_8));
        check(svd.entries.size() == 1 && svd.skipped == 3, "SVD limits");
        FakeLink link = new FakeLink();
        link.put(0x40000004, 0xA0);
        check(svd.entries.get(0).read(link).contains("[7:4]  10"), "SVD field");
        check(link.reads.size() == 1 && link.writes.isEmpty(), "SVD one read");
        fails(() -> new DebugSvd("bad.svd", ("<!DOCTYPE device>" + start + contents + end).getBytes(StandardCharsets.UTF_8)));
        fails(() -> new DebugSvd("bad.svd", (start + end).getBytes(StandardCharsets.UTF_8)));
        fails(() -> new DebugSvd("bad.svd", (start + contents).getBytes(StandardCharsets.UTF_8)));

        link.put(0x40023804, 8 | (336 << 6) | (1 << 22));
        link.put(0x40023808, (2 << 2) | (5 << 10) | (4 << 13));
        link.put(0x40023840, 1 << 17);
        link.put(0x40004408, 365);
        link.put(0x4000440C, 0x2000);
        link.put(0x40023830, 1);
        link.put(0x40020000, 1);
        link.forbidden = 0x40011008;
        DebugPeripheral reference = new DebugPeripheral(link, MAP, 8000000, false);
        check(reference.values.get("SYSCLK").equals("168000000 Гц") && reference.values.get("APB1").equals("42000000 Гц"), "PLL");
        check(reference.values.get("USART2").equals("115068 бод") && reference.values.get("PA0").startsWith("OUT"), "baud and GPIO");
        link.put(0x40020014, 1);
        DebugPeripheral next = new DebugPeripheral(link, MAP, 8000000, false);
        check(next.report(reference, true).contains("PA0") && !next.report(reference, true).contains("SYSCLK"), "comparison");
        DebugData small = new DebugData("STM32F103C8", FLASH, 4, RAM, 1000);
        DebugPeripheral hash = new DebugPeripheral(link, small, 0, true);
        check(hash.values.get("SHA-256 Flash").equals("df3f619804a92fdb4057192dc43dd748ea778adc52bc498ce80524c014b81119"), "Flash SHA-256");
        check(link.writes.isEmpty(), "read-only snapshot");
        check(reference.outputs.size() == 1 && reference.outputs.get(0).name.equals("PA0"), "available GPIO");
        check(!reference.values.containsKey("PD0") && !reference.values.containsKey("PE0"), "bonded pins");
        fails(() -> next.outputs.get(0).toggle(link));
        link.halt();
        fails(() -> reference.outputs.get(0).toggle(link));
        check(link.writes.isEmpty(), "no stale or running GPIO write");
        next.outputs.get(0).toggle(link);
        check(link.read32(0x40020014) == 0, "GPIO reset");
        reference.outputs.get(0).toggle(link);
        check(link.read32(0x40020014) == 1 && link.writes.equals(Arrays.asList(0x40020018, 0x40020018)), "only BSRR touched");
        link.put(0x40020000, 1 << 26);
        check(new DebugPeripheral(link, MAP, 8000000, false).outputs.isEmpty(), "debug pins omitted");
    }

    /*! \brief Запустить все сценарии без Android. */
    public static void main(String[] args) throws IOException
    {
        data();
        processor();
        points();
        thumb();
        symbols();
        peripheral();
        System.out.println("OK: Cortex-M debug, FPB/DWT, Thumb, ELF/MAP, SVD, faults, watches, RAM and clocks (" + assertions + " checks)");
    }
}
