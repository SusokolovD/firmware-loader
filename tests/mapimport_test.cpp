/*!
 * \file mapimport_test.cpp
 * \brief Проверка импорта карт из текста OpenOCD без приложений и программаторов.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "mapimport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>

/*!
 * \brief Создаёт локальный тестовый CFG.
 * \param path Путь к файлу во временном каталоге.
 * \param source Текст сценария.
 * \return Признак успешной записи.
 */
static bool
fixture (const QString& path, const QByteArray& source)
{
    QFile file (path);
    return file.open (QIODevice::WriteOnly | QIODevice::Truncate) && file.write (source) == source.size ();
}

/*!
 * \brief Проверяет разбор объявлений и отказ при недостатке сведений.
 * \param root Временный каталог.
 * \return Все ожидаемые значения совпали.
 */
static bool
constants (const QDir& root)
{
    const auto path = root.filePath ("test.cfg");
    const auto cfg = R"(# flash bank ignored foo 0x01000000 8192 0 0 cpu
proc ignored {} {
    flash bank ignore foo 0x02000000 4096 0 0 cpu
}
set OTPNAME chip.otp
flash bank $OTPNAME stm32f2x 0x1fff7800 512 0 0 cpu
flash bank external stmqspi 0x90000000 0x100000 0 0 cpu
set BASE 0x08000000; set SIZE 32768
set FLASH_SIZE $SIZE
flash bank main stm32f1x $BASE $FLASH_SIZE 0 0 cpu
set SRAM_BASE 0x20000000
set SRAM_SIZE 4096
)";
    if (!fixture (path, cfg))
    {
        return false;
    }
    const auto map = mapFromCfg (path, "example", false);
    if (map["base"] != "0x08000000" || map["size"] != 32768 || map.contains ("pageSize") || map.contains ("sectors") ||
        map["ram"].toArray ().at (0).toObject ()["size"] != 4096)
    {
        return false;
    }
    const QByteArray scratch = "set WORKAREASIZE 0x1000\nset RAM_SIZE $WORKAREASIZE\nset RAM_BASE 0x20000000\n"
                               "cpu configure -work-area-phys 0x20000000 -work-area-size $WORKAREASIZE\n"
                               "flash bank main stm32f1x 0x08000000 0 0 0 cpu\n";
    if (!fixture (path, scratch))
    {
        return false;
    }
    const auto partial = mapFromCfg (path, "", true);
    if (partial["base"] != "0x08000000" || partial.contains ("size") || partial.contains ("ram") || partial.contains ("sectors"))
    {
        return false;
    }
    for (const auto& source :
         {"flash bank m stm32f2x 0 0 0 0 cpu\nflash bank t.otp stm32f2x 0x1fff7800 512 0 0 cpu", "flash bank ext stmqspi 0x90000000 0x100000 0 0 cpu",
          "if {$test} {\nflash bank x foo 0x1000 0x1000 0 0 cpu\n}", "flash bank alias virtual 0x08000000 0x4000 0 0 cpu",
          "flash bank test foo 0x1000 0x90000000 0 0 cpu", "source [find target/../fake.cfg]"})
    {
        if (!fixture (path, source) || !mapFromCfg (path, "", false).contains ("error"))
        {
            return false;
        }
    }
    return true;
}

/*!
 * \brief Проверяет прямую ссылку из board и выбор конкретной строки таблицы.
 * \param root Временный каталог.
 * \return Успешная проверка физического размера и запрета записи по умолчанию.
 */
static bool
smartFusion (const QDir& root)
{
    const auto board = root.filePath ("board/board.cfg");
    const auto target = root.filePath ("target/chip.cfg");
    const auto cfg = R"(array set device_family { A2F200 SmartFusion M2S090 SmartFusion2 }
array set device_esram_size {
    A2F200 0x10000
    M2S090 0x10000
}
array set device_envm_size { A2F200 0x40000 M2S090 0x80000 }
$_TARGETNAME configure -work-area-phys 0x20000000 -work-area-size $device_esram_size($DEVICE) -work-area-backup 0
flash bank $DEVICE.envm $envm_driver($device_family($DEVICE)) 0x60000000 $device_envm_size($DEVICE) 0 0 $_TARGETNAME
)";
    if (!root.mkdir ("board") || !root.mkdir ("target") || !fixture (board, "source [find target/chip.cfg]\n") || !fixture (target, cfg))
    {
        return false;
    }
    const auto first = mapFromCfg (board, "a2f200", true);
    const auto second = mapFromCfg (target, "M2S090", false);
    return first["base"] == "0x60000000" && first["size"] == 262144 && first["pageSize"] == 128 &&
           first["ram"].toArray ().at (0).toObject ()["size"] == 65536 && first["writableSize"] == 0 && first["eraseSupported"] == false &&
           second["size"] == 524288 && mapFromCfg (board, "A2F999", true).contains ("error");
}

/*!
 * \brief Отклоняет пропуски индексов, пересечения, подмену банка и повреждение размеров.
 * \return Результат проверки коротких фрагментов flash info.
 */
static bool
bank ()
{
    const QString head = "#0 : stm32f2x at 0x08000000, size 0x00001000, buswidth 0, chipwidth 0\r\n";
    const QString zero = "\t#  0: 0x00000000 (0x400 1kB) not protected\r\n";
    const QString one = "\t#  1: 0x00000400 (0xc00 3kB) protected\r\n";
    const auto report = head + zero + one;
    const auto map = mapFromFlashInfo ("device id = 0x100f6413\n" + report + "STM32F4xx - Rev: unknown (0x100f)", true);
    if (map["base"] != "0x08000000" || map["size"] != 4096 || map["sectors"].toArray () != QJsonArray {1024, 3072} || map.contains ("ram") ||
        map.contains ("pageSize"))
    {
        return false;
    }
    const auto uniform = mapFromFlashInfo (head + "#0: 0x0 (0x800 2kB)\n#1: 0x800 (0x800 2kB)", false);
    if (uniform["pageSize"] != 2048 || uniform["sectors"].toArray () != QJsonArray {2048, 2048})
    {
        return false;
    }
    const auto envm = mapFromFlashInfo ("#0 : microsemi-smartfusion-envm at 0x60000000, size 0x80, buswidth 0, chipwidth 0\n"
                                        "\t#  0: 0x00000000 (0x80 0kB) protection unknown",
                                        false);
    if (envm["pageSize"] != 128)
    {
        return false;
    }
    for (const auto& bad :
         {head, head + zero, head + one, report + one, report + head, report + "Error: failed", head + zero + zero + one,
          QString (report).replace ("#  1", "#  2"), QString (report).replace ("0x00000400", "0x00000300"), QString (report).replace ("0xc00", "0x1000"),
          QString (report).replace ("0xc00", "0x0"), QString (report).replace ("#0 :", "#1 :"), QString (report).replace ("stm32f2x", "stmqspi"),
          QString (report).replace ("0x08000000", "0x1fff7800"), QString (report).replace ("3kB", "2kB")})
    {
        if (!mapFromFlashInfo (bad, true).contains ("error"))
        {
            return false;
        }
    }
    return true;
}

/*!
 * \brief Выполняет автономные проверки и при наличии аргументов проверяет поставляемые сценарии.
 * \param argc Число аргументов.
 * \param argv Дополнительно допустимы пути к board Microsemi и target STM32F4.
 * \return Ноль при успешной проверке.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    QTemporaryDir directory (QDir::current ().filePath ("mapimport-XXXXXX"));
    if (!directory.isValid () || !constants (QDir (directory.path ())))
    {
        return 1;
    }
    if (!smartFusion (QDir (directory.path ())))
    {
        return 2;
    }
    if (!bank ())
    {
        return 3;
    }
    if (argc == 3)
    {
        const auto args = app.arguments ();
        if (mapFromCfg (args[1], "A2F060", false)["size"] != 131072 || mapFromCfg (args[1], "A2F500", false)["size"] != 524288 ||
            mapFromCfg (args[1], "M2S050", false)["size"] != 262144)
        {
            return 4;
        }
        if (!mapFromCfg (args[2], "STM32F405RG", false).contains ("error"))
        {
            return 5;
        }
    }
    return 0;
}
