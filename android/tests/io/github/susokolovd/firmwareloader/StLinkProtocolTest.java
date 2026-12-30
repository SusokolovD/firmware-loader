/*!
 * \file StLinkProtocolTest.java
 * \brief Проверка команд ST-Link/V2, ST-Link/V2-1 и STLINK-V3 без USB-оборудования.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/*! \brief Контроль протокола на уровне отдельных команд USB и полезной нагрузки. */
public final class StLinkProtocolTest
{
    /*! \brief Завершить тест ошибкой независимо от настроек Java assert. */
    private static void check(boolean value, String what)
    {
        if (!value)
        {
            throw new AssertionError(what);
        }
    }

    /*! \brief Синтетический ST-Link с отдельными фазами команд, данных и чтения статуса. */
    private static final class Wire implements StLinkReader.Transport
    {
        final int pid;
        final int revision;
        final List<Integer> commands = new ArrayList<>();
        final List<Integer> writes = new ArrayList<>();
        final List<Integer> sizes = new ArrayList<>();
        int clock;
        int divisor;
        int bus;
        int status = 0x80;
        int apStatus = 0x80;
        int reference = 2400;
        int adc = 3300;
        boolean flashRegisters;
        boolean debug;
        boolean waitingStatus;
        boolean released;

        /*! \brief Задать USB PID и номер отладочной прошивки. */
        Wire(int pid, int revision)
        {
            this.pid = pid;
            this.revision = revision;
        }

        /*! \return Тестовый идентификатор устройства. */
        @Override
        public int productId()
        {
            return pid;
        }

        /*! \brief Сверить служебные поля пакета и адресный диапазон блока. */
        private int validateMemory(byte[] cmd, int width)
        {
            ByteBuffer input = ByteBuffer.wrap(cmd).order(ByteOrder.LITTLE_ENDIAN);
            int address = input.getInt(2);
            int count = input.getShort(6) & 0xFFFF;
            check(debug && !waitingStatus && cmd[0] == (byte)0xF2 && cmd.length == 16, "memory state");
            check((address & (width - 1)) == 0 && count % width == 0 && count != 0, "alignment");
            check((address & 1023) + count <= 1024, "crosses auto-increment boundary");
            check(width != 1 || count <= 64, "byte mode overflow");
            check(input.getLong(8) == 0L, "nonzero AP or CSW");
            waitingStatus = true;
            sizes.add(count);
            return address;
        }

        /*! \brief Проверить пакет записи и каждый переданный байт. */
        @Override
        public void send(byte[] cmd, byte[] payload)
        {
            int op = cmd[1] & 0xFF;
            check(op == 0x08 || op == 0x0D || op == 0x48, "unexpected write request");
            int address = validateMemory(cmd, op == 0x08 ? 4 : op == 0x48 ? 2 : 1);
            check(payload.length == sizes.get(sizes.size() - 1), "write payload length");
            for (int i = 0; i < payload.length; ++i)
            {
                check(payload[i] == (byte)(address + i), "write data");
            }
            writes.add(op);
        }

        /*! \brief Сгенерировать ответ только на разрешённые команды. */
        @Override
        public byte[] exchange(byte[] cmd, int length) throws IOException
        {
            check(cmd.length == 16 && !released, "invalid packet or session");
            int op = (cmd[0] & 0xFF) == 0xF2 ? cmd[1] & 0xFF : cmd[0] & 0xFF;
            check(!waitingStatus || op == 0x3E || op == 0x3B, "missing immediate status");
            commands.add(op);
            byte[] data = new byte[length];
            ByteBuffer out = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
            ByteBuffer in = ByteBuffer.wrap(cmd).order(ByteOrder.LITTLE_ENDIAN);
            if (length != 0)
            {
                data[0] = (byte)0x80;
            }
            switch (op)
            {
                case 0xF1:
                    check(length == 6, "get version");
                    boolean v3 = pid == 0x374E || pid == 0x3757;
                    data[0] = (byte)(pid == 0x3757 ? 0x40 : v3 ? 0x30 : 0x20 | (revision >>> 2));
                    data[1] = (byte)(v3 ? 0 : (revision << 6) | (pid == 0x3748 ? 4 : 26));
                    out.putShort(2, (short)0x0483).putShort(4, (short)pid);
                    break;
                case 0xFB:
                    check(length == 12, "v3 version");
                    data[0] = (byte)(pid == 0x3757 ? 4 : 3);
                    data[2] = (byte)revision;
                    data[3] = 5;
                    data[4] = 7;
                    break;
                case 0xF5:
                    check(length == 2, "mode");
                    data[0] = (byte)(debug ? 2 : 1);
                    break;
                case 0xF7:
                    check(length == 8, "voltage");
                    out.putInt(0, reference).putInt(4, adc);
                    break;
                case 0x43:
                case 0x44:
                    check(!debug && length == 2, "V2 clock");
                    divisor = in.getShort(2) & 0xFFFF;
                    break;
                case 0x62:
                    check(!debug && length == 52, "V3 clock table");
                    bus = cmd[2];
                    data[8] = 4;
                    out.putInt(12, 24000).putInt(16, 200).putInt(20, 2000).putInt(24, 1000);
                    break;
                case 0x61:
                    check(!debug && length == 8 && bus == cmd[2] && cmd[3] == 0, "V3 clock request");
                    clock = in.getInt(4);
                    break;
                case 0x30:
                    check(!debug && length == 2 && (cmd[2] == (byte)0xA3 || cmd[2] == (byte)0xA4), "enter without reset");
                    bus = cmd[2] == (byte)0xA4 ? 1 : 0;
                    debug = true;
                    break;
                case 0x31:
                    check(debug && length == 12 && bus == 1, "JTAG ID");
                    out.putInt(4, 0x4BA00477);
                    break;
                case 0x4B:
                case 0x4C:
                    check(debug && cmd[2] == 0 && length == 2, "access port");
                    data[0] = (byte)apStatus;
                    break;
                case 0x07:
                case 0x47:
                case 0x0C:
                    int addr = validateMemory(cmd, op == 0x07 ? 4 : op == 0x47 ? 2 : 1);
                    check(length == Math.max(2, sizes.get(sizes.size() - 1)), "read response length");
                    if (flashRegisters)
                    {
                        switch (addr)
                        {
                            case 0xE000EDF0:
                                out.putInt(0x30003);
                                break;
                            case 0xE0042000:
                                out.putInt(0x10006413);
                                break;
                            case 0x1FFF7A22:
                                out.putShort((short)1024);
                                break;
                            case 0x40023C14:
                                out.putInt(0x0FFFAA01);
                                break;
                            case 0x40023C0C:
                                out.putInt(0);
                                break;
                            case 0x40023C10:
                                out.putInt(0x80000000);
                                break;
                            default:
                                throw new AssertionError("Unexpected register " + Integer.toHexString(addr));
                        }
                        break;
                    }
                    for (int i = 0; i < length; ++i)
                    {
                        data[i] = (byte)(addr + i);
                    }
                    break;
                case 0x3E:
                case 0x3B:
                    check(waitingStatus && length == (op == 0x3E ? 12 : 2), "status");
                    waitingStatus = false;
                    data[0] = (byte)status;
                    break;
                case 0x21:
                    check(debug && length == 0, "debug exit");
                    debug = false;
                    break;
                default:
                    throw new AssertionError("Unexpected command " + op);
            }
            return data;
        }

        /*! \brief Проверить штатный выход из сеанса. */
        @Override
        public void close()
        {
            check(!debug && !waitingStatus && !released, "bad cleanup");
            released = true;
        }
    }

    /*! \brief Создать эталонный блок с известным значением каждого байта. */
    private static byte[] block(int address, int size)
    {
        byte[] data = new byte[size];
        for (int i = 0; i < size; ++i)
        {
            data[i] = (byte)(address + i);
        }
        return data;
    }

    /*! \brief Проверить невыровненные края и разбиение по границе MEM-AP в сеансе V2J17S4. */
    private static void legacy() throws IOException
    {
        Wire wire = new Wire(0x3748, 17);
        try (StLinkProtocol link = new StLinkProtocol(wire))
        {
            link.connect("swd", 1000, -1);
            check(!link.supportsHalfwordWrite() && !wire.commands.contains(0x43), "unsupported J17 features");
            check(link.version().startsWith("V2J17S4") && link.taps().length == 0, "old SWD version");
            check(link.voltageMillivolts() == 3300, "voltage");
            int address = 0x200003F9;
            byte[] expected = block(address, 1032);
            check(Arrays.equals(link.read(address, 1032), expected), "unaligned data");
            check(wire.sizes.equals(Arrays.asList(3, 4, 1024, 1)), "split at 1 KiB");
            link.write(address, expected);
            check(wire.writes.equals(Arrays.asList(0x0D, 0x08, 0x08, 0x0D)), "unaligned write widths");
            link.writeBytes(0x2000003F, block(0x2000003F, 66));
            check(wire.sizes.subList(8, 11).equals(Arrays.asList(1, 64, 1)), "byte batches");
            check(link.read(0xFFFFFFFF, 1)[0] == (byte)0xFF, "last byte");
            int before = wire.commands.size();
            try
            {
                link.read(0xFFFFFFFE, 3);
                throw new AssertionError("overflow");
            }
            catch (IOException expectedFailure)
            {
                check(wire.commands.size() == before, "overflow accessed USB");
            }
        }
        check(wire.released, "V2 release");
    }

    /*! \brief Проверить допуск x32 до обращения к ключам и до стирания, включая дробные значения выше 3,6 В. */
    private static void power() throws IOException
    {
        Wire wire = new Wire(0x3748, 17);
        wire.flashRegisters = true;
        try (StLinkProtocol link = new StLinkProtocol(wire))
        {
            link.connect("swd", 0, -1);
            Stm32Flash flash = new Stm32Flash(link, 0x413, 1024 * 1024, true);
            for (int mv : new int[] {2700, 3300, 3600})
            {
                wire.adc = mv;
                flash.checkWritable();
            }
            for (int[] pair : new int[][] {{2400, 0}, {0, 3300}, {2400, 2699}, {2400, 3601}, {2401, 3602}, {-1, -1}})
            {
                wire.reference = pair[0];
                wire.adc = pair[1];
                try
                {
                    flash.erase(0);
                    throw new AssertionError("unsafe x32");
                }
                catch (IOException expected)
                {
                    check(expected.getMessage().contains("VTref") && wire.writes.isEmpty(), "failed x32 preflight");
                }
            }
        }
    }

    /*! \brief Проверить настройки V2.1, команды полуслова и запрет повтора записи при WAIT. */
    private static void composite() throws IOException
    {
        Wire wire = new Wire(0x374B, 37);
        try (StLinkProtocol link = new StLinkProtocol(wire))
        {
            link.connect("SWD", 1000, -1);
            check(link.version().startsWith("V2J37M26") && wire.divisor == 3, "SWD 950 kHz");
            check(link.supportsHalfwordWrite() && wire.commands.contains(0x4B), "MEM-AP0");
            check(Arrays.equals(link.read(0x1FFF7A22, 2), block(0x1FFF7A22, 2)), "read16");
            check(wire.commands.contains(0x47), "wrong read width");
            link.write(0x08000000, block(0x08000000, 2));
            check(wire.writes.equals(Arrays.asList(0x48)), "write16");
            wire.status = 0x10;
            try
            {
                link.write(0x08000002, block(0x08000002, 2));
                throw new AssertionError("write wait");
            }
            catch (IOException expected)
            {
                check(expected.getMessage().contains("0x10") && wire.writes.size() == 2, "write replayed");
            }
        }
        check(wire.commands.contains(0x4C) && wire.released, "V2.1 cleanup");
    }

    /*! \brief Проверить JTAG на V2 и V3, выбор частоты и явно недоступного TAP. */
    private static void jtag() throws IOException
    {
        for (int pid : new int[] {0x3748, 0x374E, 0x3757})
        {
            Wire wire = new Wire(pid, pid == 0x3748 ? 25 : 9);
            try (StLinkProtocol link = new StLinkProtocol(wire))
            {
                link.connect("JTAG", 1500, 0);
                check(wire.bus == 1 && link.taps()[0].contains("0x4BA00477"), "JTAG scan");
                if (pid == 0x3748)
                {
                    check(wire.divisor == 32 && wire.commands.contains(0x44), "V2 JTAG 1125 kHz");
                }
                else
                {
                    check(link.version().startsWith(pid == 0x3757 ? "V4J9M5B7" : "V3J9M5B7") && wire.clock == 1000, "V3/V3P dynamic clock");
                    check(wire.commands.contains(0xFB) && wire.commands.contains(0x4B), "V3 version and AP");
                }
            }
        }
        Wire wire = new Wire(0x3748, 17);
        try (StLinkProtocol link = new StLinkProtocol(wire))
        {
            link.connect("jtag", 0, 1);
            throw new AssertionError("wrong TAP accepted");
        }
        catch (IOException expectedFailure)
        {
            check(wire.commands.isEmpty() && wire.released, "unexpected USB on invalid TAP");
        }
    }

    /*! \brief Проверить выход из отладки при отказе MEM-AP после входа в SWD. */
    private static void apFailure() throws IOException
    {
        Wire wire = new Wire(0x3757, 9);
        wire.apStatus = 0x11;
        try (StLinkProtocol link = new StLinkProtocol(wire))
        {
            link.connect("swd", 0, -1);
            throw new AssertionError("opened failed AP");
        }
        catch (IOException expected)
        {
            check(wire.released && wire.commands.contains(0x21) && !wire.commands.contains(0x4C), "AP failure cleanup");
        }
    }

    /*! \brief Запустить тесты протокола. */
    public static void main(String[] args) throws IOException
    {
        legacy();
        power();
        composite();
        jtag();
        apFailure();
        System.out.println("OK: ST-Link V2/V2.1/V3/V3P, SWD/JTAG, transfer widths, clocks, status, cleanup");
    }
}
