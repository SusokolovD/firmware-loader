/*!
 * \file boardmap_test.cpp
 * \brief Испытания получения карты Flash без сохранённого профиля контроллера.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "core.h"
#include "mapimport.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTextStream>

/*!
 * \brief Передаёт родительскому процессу синтетический ответ банка с лишним выводом вне меток.
 * \param args Аргументы OpenOCD, включая режим проверки и сценарий.
 * \return Код завершения имитатора.
 */
static int
simulate (const QStringList& args)
{
    const auto mode = args.value (2);
    const auto script = args.last ();
    const auto mark = QRegularExpression ("FL_[0-9a-f]{32}_").match (script).captured ();
    const auto query = mode == "legacy" ? "set desc [capture {flash info 0}]" : "set desc [capture {flash info 0 sectors}]";
    if (args.contains ("[target current] configure -event examine-end {}") != (mode != "legacy"))
    {
        return 3;
    }
    if (mark.isEmpty () || !script.contains (query) || !script.contains ("echo $desc") || !script.contains ("DBGMCU ID mismatch") || script.contains ("halt") ||
        script.contains ("reset") || script.contains ("write") || script.contains ("erase"))
    {
        return 2;
    }
    QTextStream output (stderr);
    output << mark << "connect\n" << mark << (mode == "wrong-id" ? "ID 0x419\n" : "ID 0x413\n");
    output << "#0 : unrelated bank at 0x00000000, size 0x00000800, buswidth 0, chipwidth 0\n";
    if (mode != "no-start")
    {
        output << mark << "map_begin\n";
    }
    output << "#0 : stm32f2x at 0x08000000, size 0x00000800, buswidth 0, chipwidth 0\n"
           << "\t# 0: 0x00000000 (0x400 1kB) not protected\n"
           << "\t# 1: 0x00000400 (0x400 1kB) not protected\n";
    if (mode != "no-end")
    {
        output << mark << "map_end\n";
    }
    if (mode == "duplicate")
    {
        output << mark << "map_begin\n" << "unexpected\n" << mark << "map_end\n";
    }
    output << "#1 : unrelated bank at 0x1fff7800, size 0x00000000, buswidth 0, chipwidth 0\n" << mark << "ok\n";
    return 0;
}

/*!
 * \brief Создаёт черновик с новым идентификатором без размеров, адресов банка и страниц.
 * \return Минимальные сведения о семействе STM32F405.
 */
static QJsonObject
draft ()
{
    return {{"id", "BoardMapDraftF405"}, {"targetCfg", "target/stm32f4x.cfg"}, {"probes", QJsonArray {"stlink"}}, {"chipId", "0x413"}};
}

/*!
 * \brief Проверяет сектора реального контроллера только при явном выборе стенда.
 * \param request Параметры подключения через ST-Link.
 * \return Ноль для подтверждённой карты STM32F405RG.
 */
static int
checkBoard (const QJsonObject& request)
{
    const auto log = [] (const QString& line) { QTextStream (stderr) << line << Qt::endl; };
    const auto result = readBoardMap (request, draft (), log, std::atomic_bool {false});
    QTextStream (stdout) << QJsonDocument (result).toJson (QJsonDocument::Compact) << Qt::endl;
    const QJsonArray sectors {16384, 16384, 16384, 16384, 65536, 131072, 131072, 131072, 131072, 131072, 131072, 131072};
    return result.contains ("error") || result["base"].toString ().toUInt (nullptr, 0) != 0x08000000 || result["size"].toInt () != 1048576 ||
                   result["sectors"].toArray () != sectors
               ? 1
               : 0;
}

/*!
 * \brief Проверяет сценарий, границы отчёта, идентификацию и запрет запуска через обычный интерфейс.
 * \param argc Число аргументов.
 * \param argv Аргументы процесса, отдельный параметр --stlink выбирает реальную плату.
 * \return Ноль при успехе.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    const auto args = app.arguments ();
    if (args.value (1) == "-s")
    {
        return simulate (args);
    }
    QJsonObject request {{"probe", "stlink"}, {"transport", "swd"}, {"speed", 1000}, {"engine", "xpack"}};
    if (args.size () == 2 && args.at (1) == "--stlink")
    {
        return checkBoard (request);
    }
    const std::atomic_bool canceled {false};
    if (args.size () != 1 || readBoardMap (request, {}, {}, canceled)["error"].toString ().isEmpty () ||
        readBoardMap (request, draft (), {}, std::atomic_bool {true})["error"].toString ().isEmpty ())
    {
        return 3;
    }
    request["action"] = "board-map";
    request["dryRun"] = true;
    request["target"] = "STM32F405RG";
    if (runJob (request, {}, canceled)["ok"].toBool () || !readBoardMap (request, draft (), {}, canceled).contains ("error"))
    {
        return 4;
    }
    auto job = draft ();
    job["engine"] = "xpack";
    job["action"] = "board-map";
    job["target"] = job["id"];
    job["interfaceCfg"] = "interface/stlink.cfg";
    job["transport"] = "swd";
    job["speed"] = 1000;
    job["exe"] = app.applicationFilePath ();
    auto debug = job;
    debug["action"] = "debug";
    if (!debugArguments (debug, 3456, "test").contains ("[target current] configure -event examine-end {}"))
    {
        return 7;
    }
    debug["targetCfg"] = "target/custom.cfg";
    if (debugArguments (debug, 3456, "test").join (' ').contains ("examine-end"))
    {
        return 8;
    }
    for (const QString mode : {"standard", "legacy", "no-start", "no-end", "wrong-id", "duplicate"})
    {
        job["scripts"] = mode;
        job["legacy"] = mode == "legacy";
        const auto result = executeOpenOcd (job, {}, canceled);
        const bool expected = mode == "standard" || mode == "legacy";
        if (result["ok"].toBool () != expected)
        {
            QTextStream (stderr) << mode << " " << result["message"].toString () << Qt::endl;
            return 5;
        }
        if (expected)
        {
            const auto report = result["flashInfo"].toString ();
            const auto map = mapFromFlashInfo (report, false);
            if (report.contains ("unrelated") || map["size"].toInt () != 2048 || map["sectors"].toArray () != QJsonArray {1024, 1024})
            {
                QTextStream (stderr) << map["error"].toString () << Qt::endl;
                return 6;
            }
        }
    }
    return 0;
}
