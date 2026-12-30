/*!
 * \file StLinkReaderTest.java
 * \brief Проверка USB-пакетов ST-Link/V2 и отображения дампа без Android и без платы.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.Locale;
import java.util.Queue;

/*! \brief Эталонные пакеты заданы независимо от реализации протокола. */
public final class StLinkReaderTest
{
    private static final String READ_ID = "F2 07 00 20 04 E0 04 00";
    private static final String READ_FLASH = "F2 07 00 00 00 08 00 01";
    private static final String STATUS = "F2 3E";
    private static final String ENTER = "F2 30 A3";
    private static final String EXIT = "F2 21";
    private static final byte[] ID = hex("13 64 0F 10");
    private static final byte[] OK = status(0x80);
    private static final byte[] EMPTY = new byte[0];

    /*! \brief Ожидаемые команда и ответ. */
    private static final class Step
    {
        final String command;
        final int length;
        final byte[] data;

        /*! \brief Запомнить длину запроса отдельно от фактического размера тестового ответа. */
        Step(String command, int length, byte[] data)
        {
            this.command = command;
            this.length = length;
            this.data = data;
        }
    }

    /*! \brief Любая лишняя команда, включая запись или сброс, немедленно завершает тест с ошибкой. */
    private static final class Probe implements StLinkReader.Transport
    {
        private final Queue<Step> steps = new ArrayDeque<>();
        final StLinkReader reader = new StLinkReader(this);

        /*! \brief Добавить ожидаемый обмен. */
        Probe expect(String command, byte[] reply)
        {
            steps.add(new Step(command, reply.length, reply));
            return this;
        }

        /*! \brief Добавить короткое чтение или обрыв USB. */
        Probe broken(String command, int size, byte[] reply)
        {
            steps.add(new Step(command, size, reply));
            return this;
        }

        /*! \brief Сверить все 16 байт, длину ответа и порядок операций. */
        @Override
        public byte[] exchange(byte[] command, int length) throws IOException
        {
            Step step = steps.poll();
            check(step != null, "Unexpected command " + Arrays.toString(command));
            check(Arrays.equals(command, Arrays.copyOf(hex(step.command), 16)), "Expected " + step.command + ", got " + Arrays.toString(command));
            check(step.length == length, "Incorrect receive length for " + step.command);
            if (step.data == null)
            {
                throw new IOException("USB disconnected");
            }
            return step.data.clone();
        }

        /*! \brief Убедиться, что ни одна обязательная команда не пропущена. */
        void finished()
        {
            check(steps.isEmpty(), "Missing request");
        }

        /*! \brief Потребовать ошибку без возврата ошибочных байтов приложению. */
        void fails(String message, Integer identifier)
        {
            try
            {
                reader.read();
                throw new AssertionError("Unexpected success");
            }
            catch (IOException expected)
            {
                check(expected.getMessage().contains(message), expected.getMessage());
            }
            check(identifier == null ? reader.idCode() == null : identifier.equals(reader.idCode()), "Unexpected partial ID");
            finished();
        }
    }

    /*! \brief Создать массив по записи байт в шестнадцатеричном виде. */
    private static byte[] hex(String text)
    {
        String[] parts = text.split(" ");
        byte[] bytes = new byte[parts.length];
        for (int i = 0; i < parts.length; ++i)
        {
            bytes[i] = (byte)Integer.parseInt(parts[i], 16);
        }
        return bytes;
    }

    /*! \brief Ответ GETLASTRWSTATUS2. */
    private static byte[] status(int code)
    {
        byte[] result = new byte[12];
        result[0] = (byte)code;
        return result;
    }

    /*! \brief Проверка работает и при отключённых assert в JVM. */
    private static void check(boolean value, String message)
    {
        if (!value)
        {
            throw new AssertionError(message);
        }
    }

    /*! \brief Эмуляция ST-Link/V2J17S4 в режиме ожидания. */
    private static Probe ready()
    {
        return new Probe().expect("F1", hex("24 44 83 04 48 37")).expect("F5", hex("01 00"));
    }

    /*! \brief Успешный вход в SWD без сброса. */
    private static Probe connected()
    {
        return ready().expect(ENTER, hex("80 00")).expect("F5", hex("02 00"));
    }

    /*! \brief Успешное чтение DBGMCU_IDCODE. */
    private static Probe identified()
    {
        return connected().expect(READ_ID, ID).expect(STATUS, OK);
    }

    /*! \brief Основной сценарий с проверкой всех значений от 0x00 до 0xFF. */
    private static void readAllBytes(byte[] flash) throws IOException
    {
        Probe probe = identified().expect(READ_FLASH, flash).expect(STATUS, OK).expect(EXIT, EMPTY);
        check(Arrays.equals(probe.reader.read(), flash), "Flash differs");
        check(probe.reader.idCode() == 0x100F6413, "Incorrect ID endianness");
        check("V2J17S4".equals(probe.reader.firmware()), "Incorrect firmware version");
        probe.finished();
    }

    /*! \brief Режимы адаптера при открытии и укороченный статус на J13. */
    private static void modes(byte[] flash) throws IOException
    {
        for (String[] mode : new String[][] {{"02 00", EXIT}, {"00 00", "F3 07"}, {"03 00", "F4 01"}})
        {
            Probe probe = new Probe().expect("F1", hex("23 44 83 04 48 37")).expect("F5", hex(mode[0]))
                .expect(mode[1], EMPTY).expect("F5", hex("01 00")).expect(ENTER, hex("80 00")).expect("F5", hex("02 00"))
                .expect(READ_ID, ID).expect("F2 3B", hex("80 00")).expect(READ_FLASH, flash).expect("F2 3B", hex("80 00")).expect(EXIT, EMPTY);
            check(Arrays.equals(probe.reader.read(), flash), "Old status");
            check("V2J13S4".equals(probe.reader.firmware()), "Old version");
            probe.finished();
        }
        new Probe().expect("F1", hex("23 04 83 04 48 37")).fails("V2J12S4", null);
        new Probe().expect("F1", hex("30 00 83 04 48 37")).fails("V3J0S0", null);
        new Probe().expect("F1", hex("24 44 83 04 48 37")).expect("F5", hex("04 00")).fails("режим", null);
        ready().expect(ENTER, hex("80 00")).expect("F5", hex("01 00")).expect(EXIT, EMPTY).fails("SWD", null);
    }

    /*! \brief WAIT требует повторить чтение, старые данные нельзя возвращать пользователю. */
    private static void waits(byte[] flash) throws IOException
    {
        Probe probe = ready().expect(ENTER, hex("14 00")).expect(ENTER, hex("80 00")).expect("F5", hex("02 00"))
            .expect(READ_ID, new byte[4]).expect(STATUS, status(0x10)).expect(READ_ID, ID).expect(STATUS, OK)
            .expect(READ_FLASH, new byte[256]).expect(STATUS, status(0x14)).expect(READ_FLASH, flash).expect(STATUS, OK).expect(EXIT, EMPTY);
        check(Arrays.equals(probe.reader.read(), flash), "Stale WAIT data");
        probe.finished();

        Probe stalled = connected();
        for (int i = 0; i < 4; ++i)
        {
            stalled.expect(READ_ID, ID).expect(STATUS, status(0x10));
        }
        stalled.expect(EXIT, EMPTY).fails("0x10", null);
    }

    /*! \brief Неверное семейство, ошибки транспорта и ошибки SWD после получения данных. */
    private static void failures(byte[] flash)
    {
        ready().expect(ENTER, hex("81 00")).fails("0x81", null);
        connected().expect(READ_ID, hex("10 04 00 20")).expect(STATUS, OK).expect(EXIT, EMPTY).fails("0x410", 0x20000410);
        connected().expect(READ_ID, ID).expect(STATUS, status(0x11)).expect(EXIT, EMPTY).fails("0x11", null);
        connected().broken(READ_ID, 4, new byte[2]).expect(EXIT, EMPTY).fails("2 из 4", null);
        identified().broken(READ_FLASH, 256, new byte[255]).expect(EXIT, EMPTY).fails("255 из 256", 0x100F6413);
        identified().expect(READ_FLASH, flash).expect(STATUS, status(0x15)).expect(EXIT, EMPTY).fails("0x15", 0x100F6413);
        identified().expect(READ_FLASH, flash).broken(STATUS, 12, new byte[2]).expect(EXIT, EMPTY).fails("2 из 12", 0x100F6413);
        identified().broken(READ_FLASH, 256, null).broken(EXIT, 0, null).fails("USB disconnected", 0x100F6413);
    }

    /*! \brief Проверить адрес, байты и ширину каждой строки в трёх вариантах экрана. */
    private static void formatting(byte[] flash)
    {
        for (int columns : new int[] {4, 8, 16})
        {
            int length = FlashDump.lineLength(columns);
            check(FlashDump.columns(length * 8, 8) == columns, "Column choice");
            String[] lines = FlashDump.format(flash, columns).split("\n");
            check(lines.length == 256 / columns, "Row count");
            for (int row = 0; row < lines.length; ++row)
            {
                String[] parts = lines[row].split(" +");
                check(lines[row].length() == length && parts.length == columns + 1, "Row width");
                check(Integer.parseInt(parts[0], 16) == 0x08000000 + row * columns, "Row address");
                for (int index = 0; index < columns; ++index)
                {
                    check(parts[index + 1].equals(String.format(Locale.ROOT, "%02X", row * columns + index)), "Incorrect byte");
                }
            }
        }
    }

    /*! \brief Запустить все сценарии без внешних тестовых библиотек. */
    public static void main(String[] args) throws IOException
    {
        byte[] flash = new byte[256];
        for (int i = 0; i < flash.length; ++i)
        {
            flash[i] = (byte)i;
        }
        readAllBytes(flash);
        modes(flash);
        waits(flash);
        failures(flash);
        formatting(flash);
        System.out.println("OK: ST-Link/V2 packets, modes, retries, errors and Flash dump");
    }
}
