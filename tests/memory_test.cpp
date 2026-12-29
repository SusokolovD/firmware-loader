/*!
 * \file memory_test.cpp
 * \brief Проверка операций памяти и согласования с имитатором процесса OpenOCD.
 * \version 0.9.0
 * \date 2026-12-29
 */
#include "core.h"

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

/*!
 * \brief Записывает тестовые данные одним блоком.
 * \param path Имя тестового файла.
 * \param data Ожидаемые байты.
 * \return Истина при успешной записи.
 */
static bool
save (const QString& path, const QByteArray& data)
{
    QFile file (path);
    return file.open (QIODevice::WriteOnly) && file.write (data) == data.size () && file.flush ();
}

/*!
 * \brief Проверяет обмен буферами с дочерним процессом без отладочного адаптера.
 * \param args Аргументы OpenOCD с именем режима вместо каталога сценариев.
 * \return Код завершения имитатора.
 */
static int
simulate (const QStringList& args)
{
    const QString mode = args.at (2);
    const QString script = args.last ();
    const QString mark = QRegularExpression ("FL_[0-9a-f]{32}_").match (script).captured ();
    QTextStream log (stderr);
    log << mark << "connect\n" << mark << "ID 0x413\n";
    QByteArray data ("ABCD");
    if (script.contains ("ready.bin"))
    {
        if (script.contains ("before.bin") && !save ("before.bin", mode == "short" ? "x" : "0123456789ab"))
        {
            return 1;
        }
        log << mark << "prepare" << Qt::endl;
        QFile input ("ready.bin");
        for (int i = 0; i < 250 && !input.exists (); ++i)
        {
            QThread::msleep (10);
        }
        if (!input.open (QIODevice::ReadOnly))
        {
            return 2;
        }
        data = input.readAll ();
        if ((mode == "patch" && data != "01ABCD6789ab") || (mode == "ram" && data != "ABCD") || (mode == "erase" && data != QByteArray (4, char (0xff))))
        {
            return 3;
        }
    }
    if (mode == "mismatch")
    {
        data[0] = 'Z';
    }
    if (!save ("result.bin", data))
    {
        return 4;
    }
    log << mark << "ok" << Qt::endl;
    return 0;
}

/*!
 * \brief Выполняет проверку запроса в пробном режиме или через имитатор.
 * \param job Профиль и пользовательский диапазон.
 * \param mode Режим имитатора, пустая строка для пробного запуска.
 * \return Результат обработки.
 */
static QJsonObject
run (QJsonObject job, const QString& mode = {})
{
    job["dryRun"] = mode.isEmpty ();
    job["exe"] = QCoreApplication::applicationFilePath ();
    job["scripts"] = mode;
    return executeOpenOcd (job, {}, std::atomic_bool {false});
}

/*!
 * \brief Извлекает сценарий из ответа пробного запуска.
 * \param job Параметры запроса.
 * \return Сценарий Tcl либо пустая строка при отказе.
 */
static QString
script (const QJsonObject& job)
{
    const auto args = run (job)["arguments"].toArray ();
    return args.isEmpty () ? QString () : args.last ().toString ();
}

/*!
 * \brief Проверяет границы, выбор секторов, сохранение смежных байтов, ОЗУ и UID.
 * \param argc Число аргументов.
 * \param argv Список аргументов.
 * \return Ноль при успехе либо номер строки, на которой нарушено условие.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    if (app.arguments ().value (1) == "-s")
    {
        return simulate (app.arguments ());
    }
    QTemporaryDir directory;
    const QString path = directory.filePath ("firmware.bin");
    if (!directory.isValid () || !save (path, "ABCD"))
    {
        return __LINE__;
    }
    QJsonObject job {{"action", "write"},
                     {"region", "flash"},
                     {"address", "0x08000002"},
                     {"length", 4},
                     {"base", "0x08000000"},
                     {"size", 16},
                     {"sectors", QJsonArray {4, 8, 4}},
                     {"file", path},
                     {"transport", "swd"},
                     {"targetCfg", "test.cfg"},
                     {"speed", 1000},
                     {"chipId", "0x413"}};
    const auto plan = run (job);
    if (!plan["ok"].toBool () || plan["firstSector"].toInt (-1) != 0 || plan["lastSector"].toInt () != 1 || plan["sectorBytes"].toInt () != 12 ||
        !script (job).contains ("flash erase_address 0x08000000 12") || !run (job, "patch")["ok"].toBool () || run (job, "short")["code"] != "prepare")
    {
        return __LINE__;
    }
    if (run (job, "mismatch")["mismatchAddress"] != "0x08000000")
    {
        return __LINE__;
    }
    job["action"] = "erase";
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    job["address"] = "0x0800000c";
    if (!run (job, "erase")["ok"].toBool ())
    {
        return __LINE__;
    }
    job["sectors"] = QJsonArray {};
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    job["region"] = "ram";
    job["ram"] = QJsonArray {QJsonObject {{"base", "0x20000000"}, {"size", 8}}};
    job["address"] = "0x20000004";
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    job["action"] = "write";
    const QString ram = script (job);
    if (ram.contains ("reset") || ram.contains ("erase") || !ram.contains ("load_image") || !run (job, "ram")["ok"].toBool ())
    {
        return __LINE__;
    }
    job["address"] = "0x20000005";
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    job["region"] = "raw";
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    job["action"] = "compare";
    if (!run (job, "compare")["ok"].toBool () || run (job, "mismatch")["code"] != "verify")
    {
        return __LINE__;
    }
    job["action"] = "read";
    job["address"] = "0xfffffffc";
    const auto readScript = script (job);
    if (!readScript.contains ("poll\nset fl_state") || !readScript.contains ("catch {dump_image") || !readScript.contains ("resume}") ||
        readScript.contains ("reset") || run (job, "read")["data"] != "QUJDRA==")
    {
        return __LINE__;
    }
    for (const QString& address : {"0xfffffffd", "0x0;shutdown", "0x100000000", "-1"})
    {
        job["address"] = address;
        if (run (job)["ok"].toBool ())
        {
            return __LINE__;
        }
    }
    job["action"] = "flash";
    job["address"] = "0x08000000";
    job["uidAddress"] = "0x1fff7a10";
    job["expectedUid"] = "1234567890ABCDEF12345678";
    const QString uid = script (job);
    if (!uid.contains ("UID mismatch") || uid.indexOf ("UID mismatch") >= uid.indexOf ("flash write_image"))
    {
        return __LINE__;
    }
    job.remove ("uidAddress");
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    job.remove ("expectedUid");
    job["microsemi"] = true;
    job["region"] = "flash";
    job["action"] = "write";
    job["size"] = 256;
    job["pageSize"] = 128;
    job["writableSize"] = 128;
    if (run (job)["sectorBytes"].toInt () != 128 || script (job).contains ("erase"))
    {
        return __LINE__;
    }
    job["address"] = "0x0800007f";
    if (run (job)["ok"].toBool ())
    {
        return __LINE__;
    }
    return 0;
}
