/*!
 * \file core_test.cpp
 * \brief Автономные проверки карт памяти и привязки сеанса к программатору.
 * \version 0.9.0
 * \date 2026-12-29
 */
#include "core.h"

#include <QCoreApplication>

static QJsonArray connected; /*!< Снимок имитируемых устройств. */
static QJsonArray replacement; /*!< Устройства, подключаемые после первого поиска. */
static QString refusal; /*!< Этап сбоя при имитации несовместимого драйвера ST-Link. */

/*!
 * \brief Подменяет USB-поиск, в том числе при переподключении между двумя проверками.
 * \param profiles Профили, запрошенные ядром.
 * \return Устройства на момент очередного поиска.
 */
QJsonArray
discoverProbes (const QJsonArray& profiles)
{
    const auto devices = connected;
    if (!replacement.isEmpty ())
    {
        connected = replacement;
        replacement = {};
    }
    return profiles.isEmpty () ? QJsonArray () : devices;
}

/*!
 * \brief Перехватывает готовое задание вместо запуска OpenOCD.
 * \param job Параметры, переданные ядром.
 * \param log Приёмник журнала.
 * \param canceled Признак отмены.
 * \return Проверяемое задание с результатом вызова.
 */
QJsonObject
executeOpenOcd (const QJsonObject& job, const LogSink& log, const std::atomic_bool& canceled)
{
    Q_UNUSED (log)
    if (!refusal.isEmpty () && !job["hla"].toBool ())
    {
        return {{"ok", false}, {"code", refusal}, {"requiresHla", true}};
    }
    auto plan = job;
    plan["ok"] = !canceled.load ();
    return plan;
}

/*!
 * \brief Проверяет обнаружение пересечений, выхода за пределы шины и некорректных секторов.
 * \return Ноль при успехе или номер строки сбоя.
 */
static int
checkMemory ()
{
    const auto profiles = catalog ()["targets"].toArray ();
    int checked = 0;
    for (const auto& entry : profiles)
    {
        const auto target = entry.toObject ();
        const auto id = target["id"].toString ();
        if (!validateMemoryMap (target, true).isEmpty ())
        {
            return __LINE__;
        }
        if (id == "STM32F405RG" || id == "STM32F407VG")
        {
            const auto sizes = target["sectors"].toArray ();
            if (sizes.size () != 12 || sizes.at (3) != 16384 || sizes.at (4) != 65536 || sizes.at (5) != 131072)
            {
                return __LINE__;
            }
            ++checked;
        }
        if (id == "STM32F103C8")
        {
            if (target["sectors"].toArray ().size () != 64)
            {
                return __LINE__;
            }
            ++checked;
        }
    }
    QJsonObject target {{"base", "0x08000000"}, {"size", 4096}, {"sectors", QJsonArray {2048, 1024, 1024}}};
    QJsonObject ram {{"name", "SRAM"}, {"base", "0x08001000"}, {"size", 1024}};
    target["ram"] = QJsonArray {ram};
    if (checked != 3 || !validateMemoryMap (target, true).isEmpty ())
    {
        return __LINE__;
    }
    target["ram"] = QJsonArray {ram, ram};
    if (validateMemoryMap (target, true).isEmpty ())
    {
        return __LINE__;
    }
    for (const auto& start : {"0x08000FFF", "0xFFFFFFFF", "0x100000000", "invalid"})
    {
        ram["base"] = start;
        target["ram"] = QJsonArray {ram};
        if (validateMemoryMap (target, true).isEmpty ())
        {
            return __LINE__;
        }
    }
    target.remove ("ram");
    target["sectors"] = QJsonArray {4095};
    return validateMemoryMap (target, true).isEmpty () ? __LINE__ : 0;
}

/*!
 * \brief Проверяет карты, предотвращение подмены устройства и ограничения серийной прошивки.
 * \param argc Число аргументов.
 * \param argv Аргументы программы.
 * \return Ноль при успехе или номер строки сбоя.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    if (const int error = checkMemory ())
    {
        return error;
    }
    const std::atomic_bool canceled {false};
    QJsonObject oldStLink {{"action", "check"}, {"probe", "stlink"}, {"target", "STM32F405RG"}, {"engine", "xpack"}, {"dryRun", true}};
    connected = {QJsonObject {{"usb", "0483:3748"}, {"path", "test-stlink"}, {"serial", ""}}};
    if (runJob (oldStLink, {}, canceled)["ok"].toBool ())
    {
        oldStLink["dryRun"] = false;
        refusal = "connect";
        const auto retried = runJob (oldStLink, {}, canceled);
        if (!retried["ok"].toBool () || !retried["hla"].toBool () || retried["interfaceCfg"] != "interface/stlink-hla.cfg")
        {
            return __LINE__;
        }
        refusal = "write";
        if (runJob (oldStLink, {}, canceled)["ok"].toBool ())
        {
            return __LINE__;
        }
        refusal.clear ();
    }
    QJsonObject request {{"action", "flash"}, {"probe", "jlink"}, {"target", "STM32F405RG"}, {"serial", "1001"}, {"production", true}};
    if (runJob (request, {}, canceled)["ok"].toBool ())
    {
        return __LINE__;
    }
    request["expectedUid"] = "0123456789abcdef01234567";
    const QJsonObject first {{"usb", "1366:0101"}, {"path", "test1"}, {"serial", "1001"}};
    const QJsonObject second {{"usb", "1366:0101"}, {"path", "test2"}, {"serial", "1002"}};
    connected = {first, second};
    request["engine"] = "no-such-engine";
    if (!runJob (request, {}, canceled)["message"].toString ().contains ("no-such-engine"))
    {
        return __LINE__;
    }
    request["engine"] = "microsemi";
    request["dryRun"] = true;
    const auto planned = runJob (request, {}, canceled);
    if (!planned["ok"].toBool ())
    {
        /* Внешняя сборка Microsemi поставляется отдельно и требуется для дальнейших проверок. */
        for (const auto& value : catalog ()["engines"].toArray ())
        {
            const auto row = value.toObject ();
            if (row["id"] == "microsemi" && row["available"].toBool ())
            {
                return __LINE__;
            }
        }
        return 0;
    }
    if (planned["uidAddress"] != "0x1FFF7A10" || planned["selector"] != "jlink serial" || planned["expectedUid"] != request.value ("expectedUid"))
    {
        return __LINE__;
    }
    request["dryRun"] = false;
    if (runJob (request, {}, canceled)["serial"] != "1001")
    {
        return __LINE__;
    }
    replacement = {second};
    if (runJob (request, {}, canceled)["ok"].toBool ())
    {
        return __LINE__;
    }
    connected = {first, second};
    request.remove ("serial");
    if (runJob (request, {}, canceled)["ok"].toBool ())
    {
        return __LINE__;
    }
    request = {{"action", "flash"}, {"probe", "tiny-h"}, {"target", "A2F200"}, {"dryRun", true}};
    for (const int size : {0, 127, 262272})
    {
        request["writableSize"] = size;
        if (runJob (request, {}, canceled)["ok"].toBool ())
        {
            return __LINE__;
        }
    }
    request["writableSize"] = 131072;
    if (runJob (request, {}, canceled)["size"] != 131072)
    {
        return __LINE__;
    }
    request["action"] = "read";
    request["region"] = "ram";
    request["address"] = "0x20000000";
    request["length"] = 256;
    const auto read = runJob (request, {}, canceled);
    return read["size"] == 262144 && read["region"] == "ram" && read["length"] == 256 ? 0 : __LINE__;
}
