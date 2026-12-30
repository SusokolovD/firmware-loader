/*!
 * \file SmartFusionFlashTest.java
 * \brief Проверка eNVM SmartFusion на модели двух блоков со страницами по 128 байт.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;

/*! \brief Проверки без обращения к USB и реальному контроллеру. */
public final class SmartFusionFlashTest
{
    /*! \brief Команда, для которой ожидается отказ. */
    private interface Checked
    {
        void run() throws IOException;
    }

    /*! \brief Сделать провал условия видимым даже без параметра java -ea. */
    private static void check(boolean value, String message)
    {
        if (!value)
        {
            throw new AssertionError(message);
        }
    }

    /*! \brief Убедиться, что отказ вызван ожидаемой причиной. */
    private static void rejected(Checked action, String message) throws IOException
    {
        try
        {
            action.run();
            throw new AssertionError("Unexpected success " + message);
        }
        catch (IOException expected)
        {
            check(expected.getMessage().contains(message), expected.getMessage());
        }
    }

    /*! \brief Модель разделяет физически записанные данные и страничный буфер, как UG0250. */
    static final class Envm implements ProbeLink
    {
        final int page;
        final int address;
        final int block;
        final int shift;
        final byte[] array = new byte[128];
        final byte[] buffer = new byte[128];
        final byte[] ram = new byte[16];
        int cpuid = 0x411FC231;
        int dhcsr = 0x30003;
        int deviceStatus = 0x47;
        int esramControl;
        int envmControl = 0x72;
        int configuration;
        int flags;
        int command;
        int reads;
        int arrayReads;
        int ramWrites;
        int queries;
        int stores;
        int programs;
        int discards;
        int busy;
        int count = 9;
        int idleStatus = 0x80;
        int injectProgramStatus;
        int failWord = -1;
        boolean staged;
        boolean rejectControl;
        boolean rejectDiscard;
        boolean skipCount;
        boolean damaged;
        boolean corruptBuffer;
        boolean shortRead;
        int readStatus;

        /*! \brief Разрешить модели работу ровно с одной страницей выбранного номера. */
        Envm(int page)
        {
            this.page = page;
            address = 0x60000000 + page * 128;
            block = page / 2048;
            shift = 16 * block;
            Arrays.fill(array, (byte)0xCC);
        }

        /*! \brief Реализовать аппаратные статусы и чтение только собственных регистров блока. */
        @Override
        public int read32(int addr)
        {
            ++reads;
            if (addr == 0xE000ED00)
            {
                return cpuid;
            }
            if (addr == 0xE000EDF0)
            {
                return dhcsr;
            }
            if (addr == 0xE0042000)
            {
                return esramControl;
            }
            if (addr == 0xE0042004)
            {
                return envmControl;
            }
            if (addr == 0xE0042034)
            {
                return deviceStatus;
            }
            if (addr == 0x60100010 + 4 * block)
            {
                return configuration;
            }
            if (addr == 0x60100018 + 4 * block)
            {
                check((command >>> 24) == 0x88 && busy == 0, "stale page status");
                return (count << 8) | flags;
            }
            if (addr == 0x60100004)
            {
                return rejectControl ? 0 : command;
            }
            check(addr == 0x60100000, "unexpected read " + Integer.toHexString(addr));
            int state = idleStatus;
            if (busy > 0)
            {
                --busy;
                state = 1;
            }
            /* Противоположный блок содержит несвязанные с операцией признаки ошибки. */
            return (state << shift) | (0xFFFF << (16 - shift));
        }

        /*! \brief Чтение последней записи сначала идёт из буфера, после DISCARD_PAGE из основной eNVM. */
        @Override
        public byte[] read(int addr, int length)
        {
            if (addr == 0x20000000 && length <= ram.length)
            {
                return Arrays.copyOf(ram, length);
            }
            check((flags & 7) == 0, "read a protected page");
            check(addr == address && length == 128 && busy == 0, "bad page read");
            ++arrayReads;
            idleStatus |= readStatus;
            byte[] data = staged ? buffer.clone() : array.clone();
            if ((staged && corruptBuffer) || (!staged && damaged))
            {
                data[0] ^= 0x20;
            }
            return shortRead ? Arrays.copyOf(data, 127) : data;
        }

        /*! \brief Проверить команды и запретить выход за границы одной страницы, запись конфигурации и снятие защит. */
        @Override
        public void write32(int addr, int value) throws IOException
        {
            check(busy == 0, "eNVM busy");
            if (addr == 0x60100000)
            {
                check(value == (0x80 << shift), "wrong W1C mask");
                idleStatus &= ~0x80;
                return;
            }
            if (addr == 0x60100004)
            {
                check((value & 0xFFFFFF) == page * 128, "command page mismatch");
                command = value;
                switch (value >>> 24)
                {
                    case 0x88:
                        ++queries;
                        return;
                    case 0x10:
                        check(staged && stores == 32 && idleStatus == 0, "incomplete buffer or stale OP_DONE");
                        ++programs;
                        busy = 1;
                        idleStatus = 0x80 | injectProgramStatus;
                        if (!skipCount)
                        {
                            ++count;
                        }
                        System.arraycopy(buffer, 0, array, 0, array.length);
                        return;
                    case 0x04:
                        check(queries > 0 && (flags & 7) == 0, "discard before protection check");
                        if (rejectDiscard)
                        {
                            command = 0;
                            return;
                        }
                        ++discards;
                        staged = false;
                        return;
                    default:
                        throw new AssertionError("Unexpected erase, unprotect or other command");
                }
            }
            check(addr == address + stores * 4 && stores < 32 && queries != 0, "page crossing or missing preflight");
            if (stores == failWord)
            {
                throw new IOException("USB test error");
            }
            staged = true;
            ByteBuffer.wrap(buffer).order(ByteOrder.LITTLE_ENDIAN).putInt(stores * 4, value);
            if ((stores & 3) == 0)
            {
                busy = 1;
            }
            ++stores;
        }

        /*! \brief Запретить неявное преобразование в несогласованные пакетные записи. */
        @Override
        public void write(int addr, byte[] bytes)
        {
            if (addr == 0x20000000 && bytes.length <= ram.length)
            {
                ++ramWrites;
                System.arraycopy(bytes, 0, ram, 0, bytes.length);
                return;
            }
            throw new AssertionError("Unchecked buffer write");
        }

        /*! \brief Освобождать аппаратные ресурсы не требуется. */
        @Override
        public void close()
        {
        }
    }

    /*! \return Полнобайтный образ одной страницы. */
    private static byte[] image()
    {
        byte[] bytes = new byte[128];
        for (int i = 0; i < bytes.length; ++i)
        {
            bytes[i] = (byte)(0xF9 - i);
        }
        return bytes;
    }

    /*! \brief Проверить первый и второй блоки, последний доступный адрес и начало резерва Libero. */
    private static void boundaries() throws IOException
    {
        for (int page : new int[] {0, 1000, 1024, 2047, 2048, 4094})
        {
            String id = page < 1024 ? "A2F060" : page < 2048 ? "A2F200" : "A2F500";
            Envm chip = new Envm(page);
            SmartFusionFlash flash = new SmartFusionFlash(chip, id, (page + 1) * 128);
            rejected(() -> flash.program(-1, image()), "границей");
            rejected(() -> flash.program(page + 1, image()), "границей");
            rejected(() -> flash.program(Integer.MAX_VALUE, image()), "границей");
            rejected(() -> flash.program(page, new byte[127]), "128");
            check(chip.reads == 0 && chip.queries == 0, "invalid target accessed");
            flash.checkWritable(page);
            check(chip.queries == 1 && chip.stores == 0 && chip.programs == 0, "check wrote memory");
            flash.program(page, image());
            check(chip.programs == 1 && chip.discards == 1 && !chip.staged && chip.count == 10, "bad commit sequence");
            check(Arrays.equals(chip.array, image()), "bad data");
        }
        Envm chip = new Envm(0);
        rejected(() -> new SmartFusionFlash(chip, "M2S010", 128), "профиль");
        rejected(() -> new SmartFusionFlash(chip, "A2F060", 131200), "размер");
        rejected(() -> new SmartFusionFlash(chip, "A2F200", 262272), "размер");
        rejected(() -> new SmartFusionFlash(chip, "A2F500", 524416), "размер");
        rejected(() -> new SmartFusionFlash(chip, "A2F200", 129), "размер");
        rejected(() -> new SmartFusionFlash(chip, "A2F500", 0).checkWritable(0), "границей");
        check(chip.reads == 0, "disabled eNVM touched");
    }

    /*! \brief Не принимать произвольный Cortex-M3 за MSS и не трактовать remap как физический объём. */
    private static void identity() throws IOException
    {
        Envm chip = new Envm(0);
        rejected(() -> SmartFusionFlash.verifyDevice(chip, "M2S090"), "профиль");
        check(chip.reads == 0, "unknown profile accessed");
        chip.dhcsr = 1;
        for (String id : new String[] {"A2F060", "A2F200", "A2F500"})
        {
            for (int window = 13; window <= 18; ++window)
            {
                chip.esramControl = window & 1;
                chip.envmControl = 0x40 | window;
                SmartFusionFlash.verifyDevice(chip, id);
            }
        }
        chip.esramControl = 0x10006410;
        rejected(() -> SmartFusionFlash.verifyDevice(chip, "A2F060"), "регистры");
        chip.esramControl = 0;
        for (int bad : new int[] {0, 12, 19, -1})
        {
            chip.envmControl = bad;
            rejected(() -> SmartFusionFlash.verifyDevice(chip, "A2F060"), "регистры");
        }
        check(chip.queries == 0 && chip.discards == 0 && chip.stores == 0 && chip.ramWrites == 0, "identification changed memory");
    }

    /*! \brief Не изменять массив при блокировке, ограничении ресурса, отказе питания и неверном ядре. */
    private static void protections() throws IOException
    {
        Envm chip = new Envm(2048);
        SmartFusionFlash flash = new SmartFusionFlash(chip, "A2F500", 3000 * 128);
        chip.cpuid = 0x410FC241;
        rejected(() -> flash.program(2048, image()), "Cortex-M3");
        chip.cpuid = 0x410FC231;
        chip.dhcsr = 1;
        rejected(() -> flash.program(2048, image()), "остановленный");
        chip.dhcsr = 0x30003;
        chip.deviceStatus = 0x27;
        rejected(() -> flash.program(2048, image()), "питание");
        chip.deviceStatus = 0x02;
        rejected(() -> flash.program(2048, image()), "питание");
        chip.deviceStatus = 7;
        chip.configuration = 4;
        rejected(() -> flash.program(2048, image()), "JTAG");
        check(chip.queries == 0, "control accessed before permission");
        chip.configuration = 0;
        chip.rejectControl = true;
        rejected(() -> flash.program(2048, image()), "адрес");
        chip.rejectControl = false;
        for (int protection : new int[] {1, 2, 4, 8})
        {
            chip.flags = protection;
            rejected(() -> flash.program(2048, image()), protection == 8 ? "ресурс" : "защищена");
        }
        check(chip.stores == 0 && chip.programs == 0, "protection changed data");
    }

    /*! \brief Проверить защиту до DISCARD_PAGE и ошибки ECC после чтения, в том числе для уже совпадающей страницы. */
    private static void backup() throws IOException
    {
        for (int page : new int[] {0, 2048})
        {
            Envm chip = new Envm(page);
            SmartFusionFlash flash = new SmartFusionFlash(chip, "A2F500", (page + 1) * 128);
            chip.flags = 4;
            rejected(() -> flash.readForUpdate(page), "защищена");
            check(chip.discards == 0 && chip.arrayReads == 0, "discarded protected buffer");
            chip.flags = 0;
            chip.rejectDiscard = true;
            rejected(() -> flash.readForUpdate(page), "адрес");
            check(chip.arrayReads == 0, "read despite rejected discard");
            chip.rejectDiscard = false;
            chip.shortRead = true;
            rejected(() -> flash.readForUpdate(page), "целую");
            chip.shortRead = false;
            check(Arrays.equals(flash.readForUpdate(page), chip.array), "wrong eNVM backup");
            chip.readStatus = 0x40;
            rejected(() -> flash.readForUpdate(page), "ECC");
            check(chip.stores == 0 && chip.programs == 0 && chip.discards == 1, "unexpected initial discard count");
        }
    }

    /*! \brief За один сеанс A2F500 очистить оба физических буфера ровно один раз независимо от порядка обращений. */
    private static void bothBuffers() throws IOException
    {
        Envm lower = new Envm(2047);
        Envm upper = new Envm(2048);
        lower.staged = true;
        upper.staged = true;
        Arrays.fill(lower.array, (byte)0x12);
        Arrays.fill(upper.array, (byte)0x34);
        ProbeLink pair = new ProbeLink()
        {
            private Envm selected;

            /*! \return Два физических статуса и последний адрес общей команды. */
            @Override
            public int read32(int addr)
            {
                if (addr == 0x60100000)
                {
                    return (lower.read32(addr) & 0xFFFF) | (upper.read32(addr) & 0xFFFF0000);
                }
                if (addr == 0x60100004)
                {
                    return selected == null ? 0 : selected.read32(addr);
                }
                return (addr == 0x60100014 || addr == 0x6010001C ? upper : lower).read32(addr);
            }

            /*! \brief Выбрать блок по абсолютному смещению команды. */
            @Override
            public void write32(int addr, int value) throws IOException
            {
                check(addr == 0x60100004, "unexpected access during preparation");
                selected = (value & 0x40000) == 0 ? lower : upper;
                selected.write32(addr, value);
            }

            /*! \return Байты физической страницы или её незавершённого буфера. */
            @Override
            public byte[] read(int addr, int length)
            {
                return (addr == upper.address ? upper : lower).read(addr, length);
            }

            /*! \brief Подготовка данных не включает запись в массив. */
            @Override
            public void write(int addr, byte[] bytes)
            {
                throw new AssertionError("unexpected page write");
            }

            /*! \brief Модель не открывает физическое подключение. */
            @Override
            public void close()
            {
            }
        };
        SmartFusionFlash flash = new SmartFusionFlash(pair, "A2F500", 2049 * 128);
        for (Envm chip : new Envm[] {upper, lower, lower, upper})
        {
            check(Arrays.equals(flash.readForUpdate(chip.page), chip.array), "wrong physical page");
        }
        check(lower.discards == 1 && upper.discards == 1, "wrong discard count per block");
    }

    /*! \brief Проверить W1C, ошибки программирования, отклонение недостоверного отчёта и чтение именно из массива. */
    private static void errors() throws IOException
    {
        for (int status : new int[] {2, 4, 8, 16, 32, 64, 0x100, 0x200, 0x300, 0x8000})
        {
            Envm chip = new Envm(0);
            chip.injectProgramStatus = status;
            SmartFusionFlash flash = new SmartFusionFlash(chip, "A2F060", 128);
            rejected(() -> flash.program(0, image()), "статус");
            check(chip.programs == 1 && chip.discards == 0, "repeated an uncertain commit");
        }
        Envm chip = new Envm(0);
        SmartFusionFlash flash = new SmartFusionFlash(chip, "A2F060", 128);
        chip.failWord = 5;
        rejected(() -> flash.program(0, image()), "USB");
        check(chip.programs == 0 && chip.discards == 1, "failed staging left buffer");
        Envm stale = new Envm(0);
        stale.skipCount = true;
        rejected(() -> new SmartFusionFlash(stale, "A2F060", 128).program(0, image()), "счётчика");
        Envm partial = new Envm(0);
        partial.corruptBuffer = true;
        rejected(() -> new SmartFusionFlash(partial, "A2F060", 128).program(0, image()), "Несовпадение");
        check(partial.programs == 0 && partial.discards == 1, "corrupt staging committed");
        Envm damaged = new Envm(0);
        damaged.damaged = true;
        rejected(() -> new SmartFusionFlash(damaged, "A2F060", 128).program(0, image()), "Несовпадение");
        check(damaged.programs == 1 && damaged.discards == 1, "physical read skipped");
    }

    /*! \brief Выполнить все сценарии SmartFusion. */
    public static void main(String[] args) throws IOException
    {
        boundaries();
        identity();
        protections();
        backup();
        bothBuffers();
        errors();
        System.out.println("OK: SmartFusion A2F page bounds, both blocks, verification, lock, ECC and status");
    }
}
