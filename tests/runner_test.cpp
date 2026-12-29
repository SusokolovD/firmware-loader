/*!
 * \file runner_test.cpp
 * \brief Автономные испытания валидатора и протокола процесса без аппаратуры.
 * \version 0.9.0
 * \date 2026-12-29
 */
#include "core.h"

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>

/*!
 * \brief Имитирует сообщения OpenOCD и преждевременное завершение процесса.
 * \param args Аргументы дочернего процесса с режимом вместо каталога сценариев.
 * \return Код завершения имитатора.
 */
static int
simulate (const QStringList& args)
{
    const QString mode = args.value (2);
    const QString mark = QRegularExpression ("FL_[0-9a-f]{32}_").match (args.last ()).captured ();
    QTextStream output (stderr);
    if (mode == "stlink-v2j17")
    {
        output << mark << "connect\nError: The firmware in the ST-Link adapter only supports deprecated HLA.\n";
        return 1;
    }
    if (mode.startsWith ("scan"))
    {
        output << mark << "connect\n";
        for (int repeat = 0; repeat < 2; ++repeat)
        {
            output << "Info : JTAG tap: auto0.tap tap/device found: 0x1BA00477 (mfg: ARM)\n"
                   << "Info : JTAG tap: auto1.tap tap/device found: 0x1ba00477 (mfg: ARM)\n"
                   << "Info : tap/device found: 0x1ba00477\n";
        }
        if (mode == "scan-table")
        {
            for (int repeat = 0; repeat < 2; ++repeat)
            {
                output << "  2 auto1.tap Y 0x1ba00477 0x00000000 4 0x01 0x0f\n"
                       << "  1 bridge.tap Y 0x06413041 0x06413041 5 0x01 0x03\n"
                       << "  0 auto0.tap Y 0x1BA00477 0x00000000 4 0x01 0x0f\n"
                       << "  3 disabled.tap n 0x00000000 0x12345678 4 0x01 0x0f\n"
                       << "  4 invalid.tap Y 0xffffffff 0x12345678 4 0x01 0x0f\n";
            }
        }
        if (mode == "scan-id")
        {
            output << mark << "ID 0x419\n";
        }
        output << mark << "ok\n";
        return 0;
    }
    QFile image ("image.hex");
    if (mark.isEmpty () || !image.open (QIODevice::ReadOnly) || image.readAll ().isEmpty ())
    {
        return 2;
    }
    output << mark << "connect\n" << mark << "ID 0x413\n" << mark << "write\n" << mark << "verify\n** Verified OK **\n";
    if (mode == "skip")
    {
        output << "Warn : no flash bank found for address 0x08000000\n";
    }
    if (mode != "early")
    {
        output << mark << "reset\n" << mark << "ok\n";
    }
    return mode == "fail" ? 1 : 0;
}

/*!
 * \brief Проверяет BIN, HEX, режим без запуска, запрет записи при поиске и обработку ошибок.
 * \param argc Число аргументов.
 * \param argv Аргументы процесса.
 * \return Ноль при успехе или номер строки с нарушением.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    if (app.arguments ().value (1) == "-s")
    {
        return simulate (app.arguments ());
    }
    const std::atomic_bool canceled {false};
    QTemporaryDir directory;
    QFile file (directory.filePath ("test.bin"));
    if (!directory.isValid () || !file.open (QIODevice::WriteOnly) || file.write ("ABCD") != 4)
    {
        return __LINE__;
    }
    file.close ();
    QJsonObject job {{"action", "flash"},    {"transport", "swd"}, {"dryRun", true},          {"targetCfg", "target/stm32f4x.cfg"}, {"speed", 1000},
                     {"base", "0x08000000"}, {"size", 4},          {"address", "0x08000000"}, {"file", file.fileName ()},           {"chipId", "0x413"}};
    if (executeOpenOcd (job, {}, canceled)["bytes"].toInt () != 4)
    {
        return __LINE__;
    }
    job["address"] = "0x08000001";
    if (executeOpenOcd (job, {}, canceled)["code"] != "file")
    {
        return __LINE__;
    }
    file.setFileName (directory.filePath ("test.hex"));
    job["file"] = file.fileName ();
    const QByteArray good = ":020000040800F2\n:0400000001020304F2\n:00000001FF\n";
    const QList<QByteArray> cases {":00000001FF\n", good.left (34), QByteArray (good).replace ("F2", "F0"),
                                   QByteArray (good).replace (":00000001FF", ":0400000001020304F2\n:00000001FF"), good};
    for (const auto& data : cases)
    {
        if (!file.open (QIODevice::WriteOnly) || file.write (data) != data.size ())
        {
            return __LINE__;
        }
        file.close ();
        if (executeOpenOcd (job, {}, canceled)["ok"].toBool () != (data == good))
        {
            return __LINE__;
        }
    }
    job["action"] = "scan";
    const QString script = executeOpenOcd (job, {}, canceled)["arguments"].toArray ().last ().toString ();
    if (!script.contains ("init") || script.contains ("reset") || script.contains ("write_image") || script.contains ("DBGMCU ID mismatch") ||
        !script.contains ("Invalid DBGMCU ID"))
    {
        return __LINE__;
    }
    QJsonObject scan = job;
    scan["dryRun"] = false;
    scan["exe"] = app.applicationFilePath ();
    scan["scripts"] = "stlink-v2j17";
    const auto legacy = executeOpenOcd (scan, {}, canceled);
    if (legacy["code"] != "connect" || !legacy["requiresHla"].toBool ())
    {
        return __LINE__;
    }
    scan["scripts"] = "scan-id";
    const auto different = executeOpenOcd (scan, {}, canceled);
    if (!different["ok"].toBool () || different["detected"] != "0x419" || different["chipIdMatches"].toBool (true))
    {
        return __LINE__;
    }
    scan["transport"] = "jtag";
    scan.remove ("targetCfg");
    scan.remove ("chipId");
    scan["scripts"] = "scan-table";
    const auto chain = executeOpenOcd (scan, {}, canceled);
    if (!chain["ok"].toBool () || chain["taps"].toArray () != QJsonArray {"0x1ba00477", "0x06413041", "0x1ba00477"})
    {
        return __LINE__;
    }
    scan["scripts"] = "scan-startup";
    if (executeOpenOcd (scan, {}, canceled)["taps"].toArray () != QJsonArray {"0x1ba00477", "0x1ba00477"})
    {
        return __LINE__;
    }
    for (const QString& action : {"check", "flash"})
    {
        job["action"] = action;
        if (!executeOpenOcd (job, {}, canceled)["arguments"].toArray ().last ().toString ().contains ("DBGMCU ID mismatch"))
        {
            return __LINE__;
        }
    }
    job["action"] = "flash";
    job["dryRun"] = false;
    job["exe"] = app.applicationFilePath ();
    for (const QString& mode : {"ok", "early", "skip", "fail"})
    {
        job["scripts"] = mode;
        if (executeOpenOcd (job, {}, canceled)["ok"].toBool () != (mode == "ok"))
        {
            return __LINE__;
        }
    }
    return 0;
}
