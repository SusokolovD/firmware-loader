/*!
 * \file MapConfigTest.java
 * \brief Проверки импорта карты CFG и ручного ввода без Android и оборудования.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;

/*! \brief Самостоятельные проверки с исключением неоднозначных данных и ошибочной геометрии. */
public final class MapConfigTest
{
    private static final String MICROSEMI =
        "array set device_family { A2F200 SmartFusion M2S090 SmartFusion2 }\n" +
        "array set device_esram_size {\n A2F200 0x10000\n M2S090 0x10000\n}\n" +
        "array set device_envm_size { A2F200 0x40000 M2S090 0x80000 }\n" +
        "$_TARGETNAME configure -work-area-phys 0x20000000 -work-area-size $device_esram_size($DEVICE) -work-area-backup 0\n" +
        "flash bank $DEVICE.envm $envm_driver($device_family($DEVICE)) 0x60000000 $device_envm_size($DEVICE) 0 0 $_TARGETNAME\n";

    /*! \brief Класс запускается только через main. */
    private MapConfigTest()
    {
    }

    /*! \brief Операция с ожидаемым отказом. */
    private interface Fallible
    {
        /*! \brief Выполнить один тест. */
        void run() throws IOException;
    }

    /*! \brief Проверить условие без необходимости включать флаги JVM. */
    private static void require(boolean valid)
    {
        if (!valid)
        {
            throw new AssertionError();
        }
    }

    /*! \brief Убедиться, что отказ диагностирован как некорректный ввод. */
    private static void reject(Fallible operation)
    {
        try
        {
            operation.run();
            throw new AssertionError("Ожидалась ошибка импорта.");
        }
        catch (IOException expected)
        {
            require(expected.getMessage() != null);
        }
    }

    /*! \return Карта по тексту CFG. */
    private static MapConfig parse(String source) throws IOException
    {
        return MapConfig.parse(source.getBytes(StandardCharsets.UTF_8), "A2F200");
    }

    /*! \brief Константы, концевые комментарии, вложенные Tcl-блоки и фильтрация служебных банков. */
    private static void declarations() throws IOException
    {
        MapConfig map = parse("\uFEFF# flash bank ignored foo 0x01000000 8192 0 0 cpu\r\n" +
            "proc skip {} {\nflash bank x foo 0x02 24 0 0 cpu\n}\n" +
            "set ignored [list\nflash bank x foo 0x03 16 0 0 cpu]\n" +
            "puts \"ignored;\nflash bank x foo 0x04 8 0 0 cpu\"\n" +
            "set OTPNAME chip.otp\nflash bank $OTPNAME stm32f2x 0x1fff7800 512 0 0 cpu\n" +
            "flash bank external stmqspi 0x90000000 0x100000 0 0 cpu\n" +
            "set BASE 0x08000000; set SIZE 32768; # comment\nset FLASH_SIZE $SIZE\n" +
            "flash bank main stm32f1x $BASE \\\r\n$FLASH_SIZE 0 0 cpu\n" +
            "set SRAM_BASE 0x20000000\nset SRAM_SIZE 4096\n" +
            "set SRAM1_BASE 0x20001000; set SRAM1_SIZE 0x400; set SRAM1_PAGE_SIZE 128\n");
        require(map.base == 0x08000000 && map.size == 32768 && map.page == null && !map.microsemi);
        require(map.banks.size() == 2 && map.banks.get(0).size == 4096 && map.banks.get(1).pageSize == 128);
        require(map.preview().contains("0x08000000") && map.preview().contains("SRAM1"));
        MapConfig partial = parse("set WORKAREASIZE 0x1000\nset RAM_SIZE $WORKAREASIZE\nset RAM_BASE 0x20000000\n" +
            "cpu configure -work-area-phys 0x20000000 -work-area-size $WORKAREASIZE\n" +
            "flash bank main stm32f1x 0x08000000 0 0 0 cpu\n");
        require(partial.base == 0x08000000 && partial.size == null && partial.banks.isEmpty());
        MapConfig flat = parse("set FLASH_BASE 0; set FLASH_SIZE 8192; set FLASH_PAGE_SIZE 512\n" +
            "set RAM_BASE 0x20000000; set RAM_SIZE 4096; unset RAM_SIZE\n");
        require(flat.base == 0 && flat.size == 8192 && flat.page == 512 && flat.banks.isEmpty());
        MapConfig two = parse("flash bank first drv 0x08000000 8192 0 0 cpu\nflash bank second drv 0x08002000 4096 0 0 cpu\n");
        require(two.size == 8192 && two.preview().contains("первый"));
        MapConfig ram = parse("set RAM_BASE 0x20000000; set RAM_SIZE 1024; set SRAM_BASE 0x20000000; set SRAM_SIZE 1024");
        require(ram.base == null && ram.banks.size() == 1 && ram.banks.get(0).size == 1024);
    }

    /*! \brief Согласованные таблицы MSS, неизвестная модель и несоответствие физических размеров. */
    private static void mss() throws IOException
    {
        MapConfig first = parse(MICROSEMI);
        require(first.microsemi && first.base == 0x60000000 && first.size == 262144 && first.page == 128);
        require(first.banks.size() == 1 && first.banks.get(0).name.equals("eSRAM") && first.banks.get(0).size == 65536);
        byte[] source = MICROSEMI.getBytes(StandardCharsets.UTF_8);
        require(MapConfig.parse(source, "m2s090").size == 524288);
        reject(() -> MapConfig.parse(source, "A2F999"));
        reject(() -> parse(MICROSEMI.replace("0x60000000", "0x61000000")));
        reject(() -> parse(MICROSEMI.replace("0x40000", "0x40001")));
        reject(() -> parse(MICROSEMI.replace("0x40000", "0x40000 A2F200 0x40000")));
        reject(() -> parse(MICROSEMI.replace("A2F200 SmartFusion", "A2F200 SmartFusion2")));
        reject(() -> parse(MICROSEMI.replace("$_TARGETNAME configure", "puts $_TARGETNAME configure")));
    }

    /*! \brief Блокировать неполные команды, динамические выражения, отсутствующие размеры и перекрытия. */
    private static void invalid()
    {
        String[] cases =
        {
            "", "flash bank m stm32f2x 0 0 0 0 cpu\nflash bank t.otp stm32f2x 0x1fff7800 512 0 0 cpu",
            "flash bank ext stmqspi 0x90000000 0x100000 0 0 cpu", "if {$test} {\nflash bank x foo 0x1000 0x1000 0 0 cpu\n}",
            "flash bank alias virtual 0x08000000 0x4000 0 0 cpu", "flash bank test foo 0x1000 0x90000000 0 0 cpu",
            "source [find target/../fake.cfg]", "exec arbitrary", "set base [expr 123 + 100]\nflash bank x foo $base 0 0 0 cpu",
            "set RAM_BASE 0x20000000; set RAM_SIZE 4096; set RAM1_BASE 0x20000800; set RAM1_SIZE 4096",
            "set RAM_BASE 0x08000000; set RAM_SIZE 256; flash bank x foo 0x08000000 4096 0 0 cpu",
            "set RAM_BASE 0xFFFFFF00; set RAM_SIZE 4096", "set RAM_BASE 0x10000; set RAM_SIZE 1048577; set RAM_PAGE_SIZE 128",
            "set FLASH_BASE 0x08000000; set FLASH_SIZE 4096; set FLASH_PAGE_SIZE 1000",
            "set SRAM_BASE 0x20000000; set SRAM_SIZE 4096; set SRAM_SIZE [expr 1024 * 3]",
            "set FLASH_BASE 0x08000000\nproc ignore {} {", "set FLASH_BASE 0x08000000\nputs \"abc", "}\n", "]\n", "set FLASH_BASE 0x8000000\u0000"
        };
        for (String source : cases)
        {
            reject(() -> parse(source));
        }
        reject(() -> MapConfig.parse(new byte[MapConfig.LIMIT + 1], ""));
        reject(() -> MapConfig.parse(new byte[] {(byte)0xFF}, ""));
    }

    /*! \brief Ручной ввод в байтах, двоичных единицах, HEX и с повторением физического размера. */
    private static void sizes() throws IOException
    {
        require(MapConfig.bytes("1MiB", "size") == 1048576 && MapConfig.bytes(" 16 KiB", "size") == 16384);
        require(MapConfig.bytes("0x200", "size") == 512 && MapConfig.bytes("0x10K", "size") == 16384);
        int[] f4 = MapConfig.sectors("4x16K, 64K; 7*128KiB");
        require(f4.length == 12 && Arrays.equals(f4, MapConfig.sectors(MapConfig.describe(f4))));
        Region bank = new Region("Flash", 0x08000000, 1048576, 0, f4);
        require(bank.pages == 12 && bank.start(5) == 131072 && bank.start(12) == 1048576);
        require(MapConfig.sectors("65536×0x100").length == 65536 && MapConfig.sectors("0x100")[0] == 256);
        for (String text : new String[] {"", ", ;", "0", "16M 1", "65537x1", "65536x1 1", "0x0", "-1", "1.5M", "3*0", "1G", "[expr 4096]"})
        {
            reject(() -> MapConfig.sectors(text));
        }
        require(MapConfig.label(" target/stm32f4x.cfg ").equals("target/stm32f4x.cfg"));
        require(MapConfig.label("board/microsemi-cortex-m3.cfg").startsWith("board/"));
        for (String name : new String[] {"/bad.cfg", "../target/a.cfg", "target/../bad.cfg", "tcl/a.cfg", "board/a.cfg;reset", "target/$ENV.cfg"})
        {
            reject(() -> MapConfig.label(name));
        }
    }

    /*! \brief Запустить проверки. Допускаются пути к реальным target-файлам Microsemi и STM32F4. */
    public static void main(String[] args) throws IOException
    {
        declarations();
        mss();
        invalid();
        sizes();
        if (args.length == 2)
        {
            byte[] microsemi = Files.readAllBytes(Paths.get(args[0]));
            require(MapConfig.parse(microsemi, "A2F060").size == 131072);
            require(MapConfig.parse(microsemi, "A2F500").size == 524288);
            require(MapConfig.parse(microsemi, "M2S050").size == 262144);
            byte[] stm32 = Files.readAllBytes(Paths.get(args[1]));
            reject(() -> MapConfig.parse(stm32, "STM32F405RG"));
        }
        System.out.println("MapConfigTest OK");
    }
}
