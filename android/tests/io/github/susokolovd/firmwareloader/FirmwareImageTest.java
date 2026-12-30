/*!
 * \file FirmwareImageTest.java
 * \brief Проверка входных файлов, страниц, беззнаковых адресов и блокировки оборванной команды USB.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Collections;
import java.util.Locale;

/*! \brief Испытания до открытия USB, в том числе полностью независимые от образов из примеров. */
public final class FirmwareImageTest
{
    private static final String END = ":00000001FF";
    private static int checks;

    /*! \brief Операция, которая обязана отвергнуть входные данные. */
    private interface Operation
    {
        void run() throws IOException;
    }

    /*! \brief Проверить результат даже при запуске JVM без ключа -ea. */
    private static void check(boolean value, String test)
    {
        if (!value)
        {
            throw new AssertionError(test);
        }
        ++checks;
    }

    /*! \brief Убедиться, что недопустимый ввод отклонён штатной диагностикой. */
    private static void reject(Operation job) throws IOException
    {
        try
        {
            job.run();
            throw new AssertionError("Invalid input accepted at check " + checks);
        }
        catch (IOException expected)
        {
            check(expected.getMessage() != null && !expected.getMessage().isEmpty(), "Missing diagnostic");
        }
    }

    /*! \return Запись с контрольной суммой для произвольных адресов и байтов. */
    private static String record(int type, int address, int... data)
    {
        StringBuilder text = new StringBuilder(String.format(Locale.ROOT, ":%02X%04X%02X", data.length, address, type));
        int sum = data.length + (address >>> 8) + (address & 255) + type;
        for (int value : data)
        {
            text.append(String.format(Locale.ROOT, "%02X", value & 255));
            sum += value;
        }
        return text.append(String.format(Locale.ROOT, "%02X", -sum & 255)).toString();
    }

    /*! \return Прочитать записи с адресами из файла, игнорируя адрес BIN. */
    private static FirmwareImage read(Region bank, String lines) throws IOException
    {
        return FirmwareImage.parse(bank, "тест.HeX", 0xDEADBEEF, lines.getBytes(StandardCharsets.US_ASCII));
    }

    /*! \brief Проверить крайние адреса от 0 до 0xFFFFFFFF, полное покрытие и разные длины секторов. */
    private static void memory() throws IOException
    {
        Region top = new Region("Top", -16, 16, 0, new int[] {1, 2, 4, 9});
        check(top.offset(-1, 1) == 15 && top.start(4) == 16 && top.page(15) == 3, "Highest byte");
        check(Region.address("0xFFFFFFFF") == -1 && Region.hex(-1).equals("0xFFFFFFFF"), "Address round trip");
        check(Region.number("0x41", 0, 100, "N") == 65 && Region.number("41", 0, 100, "N") == 41, "Radix");
        check(!top.overlaps(new Region("Before", -32, 16, 4, null)), "Adjacent ranges");
        check(top.overlaps(new Region("Cross", -17, 2, 1, null)), "Overlap");
        for (int i = 0; i < top.size; ++i)
        {
            int page = top.page(i);
            check(top.start(page) <= i && top.start(page + 1) > i, "Variable sector lookup");
        }
        reject(() -> top.offset(-1, 2));
        reject(() -> top.offset(-17, 1));
        reject(() -> top.offset(-16, 0));
        reject(() -> new Region("Top", -16, 17, 1, null));
        reject(() -> new Region("X", 0, 3, 2, null));
        reject(() -> new Region("X", 0, 8, 0, new int[] {2, 5}));
        reject(() -> new Region("X", 0, 8, 0, new int[] {1, 8}));
        reject(() -> new Region("X", 0, 8, 0, new int[] {8, 0}));
        reject(() -> Region.address("0x100000000"));
        reject(() -> Region.number("0xffffffff", 0, Integer.MAX_VALUE, "N"));
        String prefix = record(4, 0, 255, 255) + "\n";
        check(read(top, prefix + record(0, 65535, 127) + "\n" + END).bytes[15] == 127, "Last byte HEX");
        reject(() -> read(top, prefix + record(0, 65535, 127, 128) + "\n" + END));
    }

    /*! \brief Проверить пробелы в HEX, адреса типов 02/04, записи старта, переводы строк и пересечение страниц. */
    private static void images() throws IOException
    {
        Region region = new Region("Flash", 0x08000000, 0x20000, 0, new int[] {16, 65520, 65536});
        String upper = ":020000040800F2";
        String sparse = upper + "\r\n" + record(0, 15, 0, 255, 66) + "\n\n" + record(5, 0, 8, 0, 0, 1)
            + "\r" + record(4, 0, 8, 1) + "\n" + record(0, 0x0080, 0xA5) + "\n" + END + "\r\n";
        FirmwareImage image = read(region, sparse.toLowerCase(Locale.ROOT));
        check(image.occupied.cardinality() == 4 && image.pages.cardinality() == 3, "Sparse flash pages");
        check(image.bytes[0x10080] == (byte)0xA5 && !image.occupied.get(18), "Extended linear address");
        byte[] preserved = {11, 12, 13, 14, 15, 16};
        image.overlay(14, preserved);
        check(Arrays.equals(preserved, new byte[] {11, 0, -1, 66, 15, 16}), "Preserved neighbours");
        check(image.summary().contains("0x0800000F") && image.summary().contains("0x08010080"), "Range");
        byte[] bytes = {97, 98, 99};
        FirmwareImage bin = FirmwareImage.parse(region, "abc.BIN", region.base + 14, bytes);
        check(bin.hash.equals("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256 of abc");
        check(bin.pages.cardinality() == 2 && bin.occupied.nextSetBit(0) == 14, "BIN origin");
        reject(() -> FirmwareImage.parse(region, "x.bin", region.base - 1, bytes));
        reject(() -> FirmwareImage.parse(region, "x.bin", region.base + region.size - 1, bytes));
        reject(() -> FirmwareImage.parse(region, "empty.bin", region.base, new byte[0]));
        reject(() -> FirmwareImage.parse(region, "file.bin.txt", region.base, bytes));
        Region dos = new Region("Memory", 0x10000, 65536, 256, null);
        String segment = record(2, 0, 0x10, 0) + "\n" + record(0, 7, 18, 19) + "\n" + record(3, 0, 0, 0, 0, 0) + "\n" + END;
        check(read(dos, segment).bytes[8] == 19, "Segment address");
        String prefix = upper + "\n";
        String valid = record(0, 0, 1, 2, 3) + "\n";
        String[] invalid =
        {
            "", "\r\n", END, upper, valid + END, prefix + valid, prefix + valid + END + "\n" + END, prefix + valid + END + "\n!",
            prefix + valid + valid + END, prefix + valid + record(0, 1, 2) + "\n" + END, prefix + ":03000000010203F0\n" + END,
            prefix + ":02000000010203F7\n" + END, prefix + ":03000000G10203F7\n" + END, prefix + ":0100\n" + END,
            prefix + valid + record(6, 0, 0) + "\n" + END, prefix + valid + record(1, 1), prefix + valid + record(1, 0, 0),
            prefix + valid + record(4, 3, 8, 0) + "\n" + END, prefix + valid + record(5, 0, 1) + "\n" + END,
            prefix + valid + record(0, 8) + "\n" + END, prefix + valid + new String(new char[522]).replace('\0', '0') + "\n" + END
        };
        for (String lines : invalid)
        {
            reject(() -> read(region, lines));
        }
    }

    /*! \brief Короткий OUT сохраняет блокировку в новой сессии, в том числе после отключения другого USB-устройства. */
    private static void guard() throws IOException
    {
        UsbWriteGuard first = new UsbWriteGuard("adapter1");
        first.fail(null);
        reject(first::check);
        reject(() -> new UsbWriteGuard("adapter1"));
        new UsbWriteGuard("adapter2").check();
        UsbWriteGuard.refresh(Collections.singleton("adapter1"));
        reject(() -> new UsbWriteGuard("adapter1"));
        UsbWriteGuard.refresh(Collections.emptySet());
        new UsbWriteGuard("adapter1").check();
        reject(first::check);
    }

    /*! \brief Запустить все сценарии без Android SDK. */
    public static void main(String[] args) throws IOException
    {
        memory();
        images();
        guard();
        System.out.println("OK: BIN/HEX, sparse pages, highest address, invalid records, interrupted USB (" + checks + " checks)");
    }
}
