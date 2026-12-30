/*!
 * \file AdiProbeTest.java
 * \brief Проверка SWD, JTAG и AHB-AP на модели USB-программаторов без подключения к плате.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.Arrays;

/*! \brief Эмуляция линий USB и JTAG с проверкой ответов на уровне битов, а не подменой результата ProbeLink. */
public final class AdiProbeTest
{
    private static final int ARM = 0x4BA00477;
    private static final int BS = 0x06413041;
    private static final int BASE = 0x20000000;

    /*! \brief Проверка, действующая и в обычной JVM без параметра -ea. */
    private static void check(boolean condition, String reason)
    {
        if (!condition)
        {
            throw new AssertionError(reason);
        }
    }

    /*! \brief Тестируемое действие, которое может завершиться ошибкой транспорта. */
    private interface Operation
    {
        /*! \brief Выполнить один сценарий. */
        void run() throws IOException;
    }

    /*! \brief Убедиться, что некорректный ответ не был выдан за успех. */
    private static void rejects(Operation operation, String fragment) throws IOException
    {
        try
        {
            operation.run();
            throw new AssertionError("Expected failure " + fragment);
        }
        catch (IOException expected)
        {
            check(expected.getMessage().contains(fragment), expected.getMessage());
        }
    }

    /*! \return Такт, считанный непосредственно из USB-пакета, младшим битом вперёд. */
    private static int bit(byte[] bytes, int index)
    {
        return (bytes[index / 8] >> (index % 8)) & 1;
    }

    /*! \brief Модель регистров ADIv5 и SRAM с автоинкрементом внутри каждого окна 1024 байта. */
    private static final class Chip
    {
        final byte[] ram = new byte[4096];
        int select;
        int ctrl;
        int csw;
        int address;
        int writes;
        int width;
        boolean wordOnly;
        boolean sticky;
        boolean disabled;
        boolean overrun;
        boolean refuseMode;
        boolean refuseClear;
        boolean powerSeen;
        boolean signalOnStatus;
        boolean disableOnStatus;
        int apRequests;
        int waitAfterWrites = -1;
        int overrunClears;

        /*! \return Сгенерировать WAIT ровно один раз после требуемого числа принятых записей. */
        boolean stalled()
        {
            if (waitAfterWrites != writes)
            {
                return false;
            }
            waitAfterWrites = -1;
            overrun = (ctrl & 1) != 0;
            return true;
        }

        /*! \brief Моделировать W1C в JTAG и ORUNERRCLR в SWD, в том числе отказ при очистке. */
        private void clearOverrun()
        {
            if (overrun)
            {
                ++overrunClears;
                overrun = refuseClear;
            }
        }

        /*! \brief Исполнить одну транзакцию после декодирования USB и битового протокола. */
        int operation(boolean ap, boolean read, int reg, int value)
        {
            if (!ap)
            {
                if (read)
                {
                    if (reg == 0)
                    {
                        return 0x2BA01477;
                    }
                    if (reg == 4)
                    {
                        if (signalOnStatus)
                        {
                            overrun = true;
                            signalOnStatus = false;
                        }
                        if (disableOnStatus)
                        {
                            ctrl &= ~1;
                            disableOnStatus = false;
                        }
                        powerSeen |= (ctrl & 0xA0000000) == 0xA0000000;
                        return ctrl | (sticky ? 0x20 : 0) | (overrun ? 2 : 0);
                    }
                    return 0;
                }
                if (reg == 8)
                {
                    select = value;
                }
                else if (reg == 4)
                {
                    check((value & 0x50000000) == 0x50000000, "Power request");
                    check((value & 0x04000000) == 0, "Debug reset not allowed");
                    check((value & 1) == 0 || powerSeen, "ORUNDETECT before power ACK");
                    check(!overrun || (value & 1) != 0, "disabled overrun while STICKYORUN was set");
                    if ((value & 2) != 0)
                    {
                        clearOverrun();
                    }
                    ctrl = 0xF0000000 | (refuseMode ? 0 : value & 1);
                }
                else
                {
                    check(reg == 0 && (value == 0x1E || value == 0x10), "Unexpected DP request or DAPABORT");
                    clearOverrun();
                }
                return 0;
            }

            ++apRequests;
            check(powerSeen && (ctrl & 1) != 0, "AP access before power acknowledgement and ORUNDETECT");
            if (overrun)
            {
                return 0;
            }
            if (select == 0xF0 && reg == 12 && read)
            {
                return 0x24770011;
            }
            check(select == 0, "AP bank");
            if (reg == 0)
            {
                if (!read)
                {
                    check((value & 0x30) == 0x10, "Single increment");
                    csw = wordOnly ? (value & ~7) | 2 : value;
                }
                return disabled ? csw : csw | 0x40;
            }
            if (reg == 4)
            {
                check(!read, "Expected TAR write");
                address = value;
                return 0;
            }
            check(reg == 12, "Unexpected AP register");
            width = 1 << (csw & 7);
            check(width <= 4 && address % width == 0, "Invalid AHB alignment");
            int response = 0;
            for (int i = 0; i < width; ++i)
            {
                int index = address - BASE + i;
                int shift = 8 * (index % 4);
                if (read)
                {
                    response |= (ram[index] & 255) << shift;
                }
                else
                {
                    ram[index] = (byte)(value >>> shift);
                }
            }
            if (!read)
            {
                ++writes;
            }
            address = (address & ~1023) | ((address + width) & 1023);
            return response;
        }
    }

    /*! \brief Переходы IEEE 1149.1 и конвейер данных для цепочки из одного или двух узлов. */
    private static final class Chain
    {
        private static final int[] LOW = {1, 1, 3, 4, 4, 6, 6, 4, 1, 10, 11, 11, 13, 13, 11, 1};
        private static final int[] HIGH = {0, 2, 9, 5, 5, 8, 7, 8, 2, 0, 12, 12, 15, 14, 15, 2};
        final Chip chip;
        final int[] ids;
        final int[] ir;
        long shift;
        long pending;
        int length;
        int state;
        boolean wait;
        boolean discarded;

        /*! \brief Выбрать порядок узлов, ближайший к TDO задаётся первым. */
        Chain(Chip chip, int... ids)
        {
            this.chip = chip;
            this.ids = ids;
            ir = new int[ids.length];
        }

        /*! \return Длина текущего DR или IR конкретного TAP. */
        private int size(int index, boolean instruction)
        {
            if (instruction)
            {
                return ids[index] == BS ? 5 : 4;
            }
            switch (ir[index])
            {
                case 0xE:
                    return 32;
                case 0xA:
                case 0xB:
                    return 35;
                default:
                    return 1;
            }
        }

        /*! \brief Захватить IDCODE, ответ порта или сигнатуру инструкций. */
        private void capture(boolean instruction)
        {
            shift = 0;
            length = 0;
            for (int i = 0; i < ids.length; ++i)
            {
                int count = size(i, instruction);
                long value = instruction ? 1 : count == 32 ? ids[i] & 0xFFFFFFFFL : count == 35 ? pending : 0;
                if (count == 35)
                {
                    discarded = wait || chip.stalled();
                    if (discarded)
                    {
                        value = 1;
                    }
                }
                shift |= value << length;
                length += count;
            }
        }

        /*! \brief Обновить регистры в состоянии Update-DR или Update-IR. */
        private void update(boolean instruction)
        {
            long bits = shift;
            for (int i = 0; i < ir.length; ++i)
            {
                int count = size(i, instruction);
                if (instruction)
                {
                    ir[i] = (int)bits & ((1 << count) - 1);
                }
                else if (count == 35 && !discarded)
                {
                    check(ids[i] == ARM, "Selected a non-DAP TAP");
                    int result = chip.operation(ir[i] == 11, (bits & 1) != 0, (int)(bits << 1) & 12, (int)(bits >>> 3));
                    pending = ((result & 0xFFFFFFFFL) << 3) | 2;
                }
                bits >>>= count;
            }
        }

        /*! \return Уровень TDO на очередном фронте TCK. */
        int clock(int tms, int tdi)
        {
            int tdo = 0;
            switch (state)
            {
                case 0:
                    Arrays.fill(ir, 14);
                    break;
                case 3:
                case 10:
                    capture(state == 10);
                    break;
                case 4:
                case 11:
                    tdo = (int)shift & 1;
                    shift = (shift >>> 1) | ((long)tdi << (length - 1));
                    break;
                case 8:
                case 15:
                    update(state == 15);
                    break;
                default:
                    break;
            }
            state = (tms == 0 ? LOW : HIGH)[state];
            return tdo;
        }
    }

    /*! \brief Имитация коротких ответов Bulk и отдельных пакетов статуса USB. */
    private abstract static class Wire implements AdiTransport
    {
        final Chip chip = new Chip();
        final Chain chain;
        byte[] response = new byte[0];
        int consumed;
        boolean closed;

        /*! \brief Настроить модель целевой платы. */
        Wire(int... ids)
        {
            chain = new Chain(chip, ids);
        }

        /*! \brief Не разрешать очередной запрос, пока предыдущий ответ не считан. */
        void reply(byte[] data)
        {
            check(consumed == response.length && !closed, "Outstanding USB response");
            response = data;
            consumed = 0;
        }

        /*! \brief Имитировать фрагментацию ответа адаптера. */
        @Override
        public int receive(byte[] buffer, int offset, int count)
        {
            int size = Math.min(Math.min(count, 7), response.length - consumed);
            System.arraycopy(response, consumed, buffer, offset, size);
            consumed += size;
            return size;
        }

        /*! \brief Запрет на незапланированные управляющие запросы. */
        @Override
        public void control(int request, int value)
        {
            throw new AssertionError("Unexpected USB control");
        }

        /*! \return Размер тестового канала USB. */
        @Override
        public int packetSize()
        {
            return 64;
        }

        /*! \brief Убедиться в освобождении сеанса. */
        @Override
        public void close()
        {
            closed = true;
        }
    }

    /*! \brief Эмулятор запросов J-Link и отложенного чтения ответов SWD. */
    private static final class JLink extends Wire
    {
        int selected = -1;
        int ackOffset = 8;
        int ack = 1;
        int status;
        int posted;
        int hz;
        int waits;
        boolean badParity;
        boolean registered;
        boolean zeroHandle;
        boolean legacy;

        /*! \brief Выбрать порядок видимых IDCODE в JTAG. */
        JLink(int... ids)
        {
            super(ids);
        }

        /*! \brief Управление строкой SWJ и разбор пакетов SWD в представлении J-Link. */
        private void swd(byte[] packet, int bits, int size, byte[] result)
        {
            if (bits == 136)
            {
                check((packet[4 + size + 7] & 255) == 0x9E && (packet[4 + size + 8] & 255) == 0xE7, "SWJ select");
                for (int i = 0; i < bits; ++i)
                {
                    check(bit(packet, 32 + i) == 1, "SWJ direction");
                }
                return;
            }
            check(bits % 54 == 0, "SWD command length");
            for (int pos = 0; pos < bits; pos += 54)
            {
                int payload = 32 + size * 8 + pos;
                int header = 0;
                for (int i = 0; i < 8; ++i)
                {
                    header |= bit(packet, payload + i) << i;
                }
                check((header & 0xC1) == 0x81 && (Integer.bitCount(header) & 1) == 0, "Malformed SWD header");
                boolean ap = (header & 2) != 0;
                boolean read = (header & 4) != 0;
                for (int i = 0; i < 54; ++i)
                {
                    boolean drive = i < 8 || i >= (read ? 46 : 13);
                    check(bit(packet, 32 + pos + i) == (drive ? 1 : 0), "SWD direction");
                }

                int input = 0;
                if (!read)
                {
                    for (int i = 0; i < 32; ++i)
                    {
                        input |= bit(packet, payload + 13 + i) << i;
                    }
                    check(bit(packet, payload + 45) == (Integer.bitCount(input) & 1), "Write parity");
                }
                int replyAck = ack;
                int reg = (header >>> 1) & 12;
                if (ap && (waits > 0 || chip.stalled()))
                {
                    waits = Math.max(0, waits - 1);
                    chip.overrun = (chip.ctrl & 1) != 0;
                    replyAck = 2;
                }
                else if (chip.overrun && (ap || (read && reg == 12)))
                {
                    replyAck = 4;
                }
                int response = 0;
                if (replyAck == 1)
                {
                    response = chip.operation(ap, read, reg, input);
                    if (ap && read)
                    {
                        int old = posted;
                        posted = response;
                        response = old;
                    }
                    else if (!ap && read && reg == 12)
                    {
                        response = posted;
                    }
                }
                int parity = (Integer.bitCount(response) & 1) ^ (badParity ? 1 : 0);
                long data = replyAck | ((response & 0xFFFFFFFFL) << 3) | ((long)parity << 35);
                for (int i = 0; i < (read ? 36 : 3); ++i)
                {
                    int offset = pos + ackOffset + i;
                    result[offset / 8] |= (byte)(((data >>> i) & 1) << (offset % 8));
                }
            }
        }

        /*! \brief Распознать команды возможностей, регистрации, установки частоты и направления тактов. */
        @Override
        public void send(byte[] data)
        {
            switch (data[0] & 255)
            {
                case 0xE8:
                    reply(legacy ? new byte[4] : new byte[] {2, 8, 2, 8});
                    break;
                case 0xF0:
                    reply(new byte[] {(byte)0x80, 0x38, 1, 0});
                    break;
                case 0x09:
                    check(data.length == 14, "Registration size");
                    registered = data[1] == 0x64;
                    if (!registered)
                    {
                        check(data[1] == 0x65 && data[12] == 4, "Unregister");
                        check(!Thread.currentThread().isInterrupted(), "Cancellation prevented unregister");
                    }
                    byte[] info = new byte[76];
                    info[0] = (byte)(zeroHandle ? 0 : 4);
                    info[2] = 1;
                    info[4] = 16;
                    info[18] = info[0];
                    reply(info);
                    break;
                case 0xC7:
                    if ((data[1] & 255) == 255)
                    {
                        reply(new byte[] {3, 0, 0, 0});
                    }
                    else
                    {
                        selected = data[1];
                        reply(new byte[4]);
                    }
                    break;
                case 0xD4:
                    reply(new byte[] {0, 4, 0, 0});
                    break;
                case 0x05:
                    hz = ((data[1] & 255) + ((data[2] & 255) << 8)) * 1000;
                    break;
                case 0xCE:
                case 0xCF:
                    check((data[0] & 255) == (legacy ? 0xCE : 0xCF), "Command version");
                    int ticks = (data[2] & 255) + ((data[3] & 255) << 8);
                    int bytes = (ticks + 7) / 8;
                    check(data.length == 4 + 2 * bytes && data[1] == 0, "Bit count");
                    byte[] result = new byte[bytes + (legacy ? 0 : 1)];
                    if (selected == 1)
                    {
                        swd(data, ticks, bytes, result);
                    }
                    else
                    {
                        for (int i = 0; i < ticks; ++i)
                        {
                            int out = chain.clock(bit(data, 32 + i), bit(data, 32 + bytes * 8 + i));
                            result[i / 8] |= (byte)(out << (i % 8));
                        }
                    }
                    if (!legacy)
                    {
                        result[bytes] = (byte)status;
                    }
                    reply(result);
                    break;
                default:
                    throw new AssertionError("Unexpected J-Link command");
            }
        }
    }

    /*! \brief Исполнение MPSSE на виртуальном канале A. */
    private static final class Tiny extends Wire
    {
        int controls;
        int tms = 1;
        boolean headerOnly;
        boolean configured;
        boolean embedded;

        /*! \brief Устройство ST с ARM TAP со стороны TDI. */
        Tiny()
        {
            super(BS, ARM);
        }

        /*! \brief Проверить последовательность настройки FTDI без переключения nSRST и nTRST. */
        @Override
        public void control(int request, int value)
        {
            int[] expected = {0x90002, 0xB020B, 1, 2};
            check(((request << 16) | value) == expected[controls++], "FTDI configuration");
        }

        /*! \brief Модель команд TMS, тактирования байтов и коротких последовательностей. */
        @Override
        public void send(byte[] data)
        {
            headerOnly = true;
            if (!configured)
            {
                byte[] setup = {(byte)0x8A, (byte)0x97, (byte)0x8D, (byte)0x85, (byte)0x80, 8, 0x1B,
                    (byte)0x82, 8, 0x0A, (byte)0x86, 29, 0, (byte)0xAA, (byte)0x87};
                if (embedded)
                {
                    setup[5] = 0x18;
                    setup[6] = (byte)0xFB;
                    setup[8] = 0;
                    setup[9] = (byte)0xFD;
                }
                check(controls == 4 && Arrays.equals(setup, data), "MPSSE setup");
                reply(new byte[] {(byte)0xFA, (byte)0xAA});
                configured = true;
                return;
            }
            ByteArrayOutputStream responses = new ByteArrayOutputStream();
            int pos = 0;
            while (pos < data.length)
            {
                int op = data[pos++] & 255;
                if (op == 0x87)
                {
                    check(pos == data.length, "Trailing MPSSE command");
                    reply(responses.toByteArray());
                    return;
                }
                int count = 1 + (data[pos++] & 255);
                if (op == 0x39)
                {
                    count += (data[pos++] & 255) << 8;
                    for (int i = 0; i < count; ++i)
                    {
                        int result = 0;
                        for (int j = 0; j < 8; ++j)
                        {
                            result |= chain.clock(tms, (data[pos] >> j) & 1) << j;
                        }
                        ++pos;
                        responses.write(result);
                    }
                }
                else
                {
                    check((op == 0x6B && count <= 6) || (op == 0x3B && count <= 7), "MPSSE opcode");
                    int input = data[pos++] & 255;
                    int result = 0;
                    for (int i = 0; i < count; ++i)
                    {
                        int tdi = (input >>> i) & 1;
                        if (op == 0x6B)
                        {
                            tms = tdi;
                            tdi = input >>> 7;
                        }
                        result |= chain.clock(tms, tdi) << i;
                    }
                    responses.write(result << (8 - count));
                }
            }
            throw new AssertionError("Missing send immediate");
        }

        /*! \brief Добавить служебные байты к каждой порции, включая пакет без полезных данных. */
        @Override
        public int receive(byte[] buffer, int offset, int count)
        {
            check(count == 64, "Read FTDI by endpoint packet size");
            buffer[offset] = 1;
            buffer[offset + 1] = 0x60;
            if (headerOnly)
            {
                headerOnly = false;
                return 2;
            }
            int size = Math.min(count - 2, response.length - consumed);
            System.arraycopy(response, consumed, buffer, offset + 2, size);
            consumed += size;
            return size + 2;
        }
    }

    /*! \brief Провести через каждый адаптер одинаковые операции, включая два перехода через границу автоинкремента. */
    private static void memory(ProbeLink link, Chip chip) throws IOException
    {
        check(link.supportsByteWrite() && link.supportsHalfwordWrite(), "AHB width capabilities");
        byte[] source = new byte[1070];
        for (int i = 0; i < source.length; ++i)
        {
            source[i] = (byte)(97 * i + 55);
        }
        Arrays.fill(chip.ram, (byte)0xCC);
        link.write(BASE + 1019, source);
        check(chip.ram[1018] == (byte)0xCC && chip.ram[2089] == (byte)0xCC, "Adjacent bytes were damaged");
        check(Arrays.equals(Arrays.copyOfRange(chip.ram, 1019, 2089), source), "Write wrapped around TAR boundary");
        check(Arrays.equals(link.read(BASE + 1019, source.length), source), "Incorrect unaligned read");
        link.write(BASE + 2, new byte[] {0x13, 0x37});
        check(chip.width == 2 && chip.ram[2] == 0x13 && chip.ram[3] == 0x37, "Halfword lane");
        link.write32(BASE + 4, 0xA577DDEC);
        check(chip.width == 4 && link.read32(BASE + 4) == 0xA577DDEC, "Word");
        int writes = chip.writes;
        link.writeBytes(BASE + 3, source);
        check(chip.writes == writes + source.length && chip.width == 1, "Byte writes were widened");
        check(Arrays.equals(link.read(BASE + 3, source.length), source), "Byte order");
        check(link.read(BASE, 0).length == 0, "Empty read");
        rejects(() -> link.read(0xFFFFFFFE, 4), "адресного пространства");
        rejects(() -> link.write(0xFFFFFFFF, new byte[2]), "адресного пространства");
        chip.sticky = true;
        rejects(() -> link.read(BASE, 4), "CTRL/STAT");
    }

    /*! \brief Оба варианта положения ACK, отложенные чтения, проверка паритета и ошибки адаптера. */
    private static void swd() throws IOException
    {
        for (int offset : new int[] {8, 9})
        {
            JLink usb = new JLink(ARM);
            usb.ackOffset = offset;
            JayLinkDevice probe = new JayLinkDevice(usb, true, 1250);
            check(usb.hz == 1250000 && usb.selected == 1 && usb.registered, "Select SWD and speed");
            try (ProbeLink link = new AdiMemory(new JayLinkSwd(probe), true))
            {
                check(link.taps().length == 0, "SWD has no TAP chain");
                usb.waits = 1;
                rejects(() -> link.read32(BASE), "WAIT");
                check(usb.chip.overrunClears == 1 && !usb.chip.overrun, "SWD WAIT was replayed or not cleared");
                check(link.read32(BASE) == 0, "bus unavailable after clearing overflow");
                usb.badParity = true;
                rejects(() -> link.read32(BASE), "чётности");
                usb.badParity = false;
                usb.ack = 4;
                rejects(() -> link.read32(BASE), "FAULT");
                usb.ack = 1;
                usb.status = 6;
                rejects(() -> link.read32(BASE), "0x06");
                usb.status = 0;
                memory(link, usb.chip);
            }
            check(!usb.registered && usb.closed, "SWD release");
        }
        JLink legacy = new JLink(ARM);
        legacy.legacy = true;
        rejects(() -> new JayLinkDevice(legacy, true, 0), "SWD");
        check(legacy.closed, "Connection leak");
        JLink invalid = new JLink(ARM);
        invalid.zeroHandle = true;
        rejects(() -> new JayLinkDevice(invalid, true, 0), "не выдал сеанс");
        check(invalid.closed, "USB release after invalid session");
        JLink cancelled = new JLink(ARM);
        JayLinkDevice probe = new JayLinkDevice(cancelled, true, 0);
        Thread.currentThread().interrupt();
        probe.close();
        check(Thread.interrupted() && cancelled.closed && !cancelled.registered, "Unregister on interrupted thread");
    }

    /*! \brief Проверить отдельные и составные цепочки и запрет автоматического выбора между двумя DAP. */
    private static void jtag() throws IOException
    {
        JLink usb = new JLink(ARM, BS);
        try (ProbeLink link = new AdiMemory(new JtagPort(new JayLinkDevice(usb, false, 0), -1), false))
        {
            check(usb.hz == 1000000 && usb.selected == 0, "JTAG frequency");
            check(link.taps()[0].contains("0x4BA00477") && link.taps()[1].contains("0x06413041"), "TDO first");
            memory(link, usb.chip);
        }
        check(usb.closed && !usb.registered, "JTAG release");

        Tiny tiny = new Tiny();
        try (ProbeLink link = new AdiMemory(new JtagPort(new FtdiMpsse(tiny, 0, false), 1), false))
        {
            check(link.taps()[1].contains("ARM"), "Tiny-H TAP selection");
            memory(link, tiny.chip);
        }
        check(tiny.closed, "FTDI release");

        Tiny embedded = new Tiny();
        embedded.embedded = true;
        try (ProbeLink link = new AdiMemory(new JtagPort(new FtdiMpsse(embedded, 0, true), -1), false))
        {
            check(link.version().contains("Embedded FlashPro5"), "Embedded profile");
            memory(link, embedded.chip);
        }

        JLink pair = new JLink(ARM, ARM);
        try (JayLinkDevice device = new JayLinkDevice(pair, false, 1000))
        {
            check(JtagPort.scan(device).length == 2 && pair.chip.ctrl == 0, "Passive TAP discovery");
            rejects(() -> new JtagPort(device, -1), "несколько");
            rejects(() -> new JtagPort(device, 2), "индекс");
            try (ProbeLink chosen = new AdiMemory(new JtagPort(device, 1), false))
            {
                check(chosen.read32(BASE) == 0, "Explicit TAP selection");
                pair.chain.wait = true;
                rejects(() -> chosen.read32(BASE), "WAIT");
            }
        }

        JLink legacy = new JLink(ARM);
        legacy.legacy = true;
        legacy.chip.wordOnly = true;
        try (ProbeLink link = new AdiMemory(new JtagPort(new JayLinkDevice(legacy, false, 0), -1), false))
        {
            check(!link.supportsByteWrite() && !link.supportsHalfwordWrite(), "Unconfirmed CSW sizes");
            rejects(() -> link.write(BASE, new byte[] {1, 2}), "полусловам");
            rejects(() -> link.writeBytes(BASE, new byte[] {1}), "побайтовый");
            check(legacy.chip.writes == 0, "Unsupported width must not write");
        }

        JLink locked = new JLink(ARM);
        locked.chip.disabled = true;
        try (JayLinkDevice device = new JayLinkDevice(locked, false, 0))
        {
            rejects(() -> new AdiMemory(new JtagPort(device, -1), false), "не разрешает");
            check(locked.chip.writes == 0, "No writes on access denial");
        }
        try (JayLinkDevice device = new JayLinkDevice(new JLink(0x05A111CF), false, 0))
        {
            rejects(() -> new JtagPort(device, -1), "MSS");
        }
    }

    /*! \brief Не повторять принятые слова и не разрешать запись по смещённому TAR при WAIT внутри пакета. */
    private static void overrun(boolean swd) throws IOException
    {
        JLink adapter = new JLink(ARM);
        Chip chip = adapter.chip;
        chip.ctrl = 0xF0000001;
        chip.overrun = true;
        JayLinkDevice device = new JayLinkDevice(adapter, swd, 1000);
        try (ProbeLink link = new AdiMemory(swd ? new JayLinkSwd(device) : new JtagPort(device, -1), swd))
        {
            check(chip.overrunClears == 1 && !chip.overrun, "stale STICKYORUN at connect");
            byte[] data = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
            chip.waitAfterWrites = 1;
            rejects(() -> link.write(BASE, data), "WAIT");
            check(chip.overrunClears == 2 && !chip.overrun && chip.writes == 1, "partial batch replayed");
            check(link.read32(BASE) == 0x04030201 && link.read32(BASE + 4) == 0 && link.read32(BASE + 8) == 0, "data shifted on WAIT");
            link.write32(BASE + 12, 0x12345678);
            check(link.read32(BASE + 12) == 0x12345678, "next independent transfer failed");

            chip.signalOnStatus = true;
            rejects(() -> link.write32(BASE, 0), "STICKYORUN");
            check(chip.overrunClears == 3 && !chip.overrun && chip.writes == 2, "missed overrun without WAIT");
            chip.refuseClear = true;
            chip.waitAfterWrites = chip.writes;
            rejects(() -> link.write32(BASE, 0), "WAIT");
            check(chip.overrun && chip.overrunClears == 4 && chip.writes == 2, "ignored sticky overrun");
            int before = chip.apRequests;
            rejects(() -> link.write32(BASE, 0), "подключение");
            check(chip.apRequests == before, "continued after failed recovery");
        }

        JLink unsupported = new JLink(ARM);
        unsupported.chip.refuseMode = true;
        try (JayLinkDevice unavailable = new JayLinkDevice(unsupported, swd, 1000))
        {
            AdiMemory.Bus bus = swd ? new JayLinkSwd(unavailable) : new JtagPort(unavailable, -1);
            rejects(() -> new AdiMemory(bus, swd), "ORUNDETECT");
            check(unsupported.chip.apRequests == 0, "AP accessed without overrun detection");
        }

        JLink lostMode = new JLink(ARM);
        JayLinkDevice lost = new JayLinkDevice(lostMode, swd, 1000);
        try (ProbeLink link = new AdiMemory(swd ? new JayLinkSwd(lost) : new JtagPort(lost, -1), swd))
        {
            lostMode.chip.disableOnStatus = true;
            rejects(() -> link.write32(BASE, 0), "ORUNDETECT");
            rejects(() -> link.read32(BASE), "подключение");
            check(lostMode.chip.writes == 0, "data sent after losing ORUNDETECT");
        }
    }

    /*! \brief Запустить все сценарии. Физические устройства и системные драйверы не используются. */
    public static void main(String[] args) throws IOException
    {
        swd();
        jtag();
        overrun(true);
        overrun(false);
        System.out.println("OK: J-Link SWD/JTAG, Tiny-H and Embedded FlashPro5 MPSSE, TAP scan, ADIv5 access, WAIT and STICKYORUN");
    }
}
