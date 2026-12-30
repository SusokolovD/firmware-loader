/*!
 * \file runner.cpp
 * \brief Запуск OpenOCD и контроль этапов обращения к целевой плате.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "core.h"
#include "image.h"
#include "memory.h"

#include <QDir>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUuid>

/*!
 * \brief Проверяет аргументы, передаваемые в интерпретатор Tcl.
 * \param job Параметры адаптера, транспорта и целевой платы.
 * \return Истина для допустимых параметров сеанса.
 */
static bool
validSession (const QJsonObject& job)
{
    const QStringList selectors {"adapter serial", "jlink serial", "hla_serial", "ftdi_serial", "microsemi_flashpro port"};
    const QString serial = job["serial"].toString ();
    const QString bus = job["transport"].toString ();
    const QString server = job["fpServer"].toString ();
    const QString id = job["chipId"].toString ();
    const QString uid = job["uidAddress"].toString ();
    const QString expected = job["expectedUid"].toString ();
    if ((!uid.isEmpty () && (!QRegularExpression (R"(\A0[xX][0-9a-fA-F]{1,8}\z)").match (uid).hasMatch () || uid.toUInt (nullptr, 16) > 0xfffffff4 ||
                             uid.toUInt (nullptr, 16) % 4 != 0)) ||
        (!expected.isEmpty () && (uid.isEmpty () || !QRegularExpression (R"(\A[0-9a-fA-F]{24}\z)").match (expected).hasMatch ())))
    {
        return false;
    }
    const bool bare = job["targetCfg"].toString ().isEmpty ();
    if ((!serial.isEmpty () && !selectors.contains (job["selector"].toString ())) || (bus != "swd" && bus != "jtag") ||
        (bare && (bus != "jtag" || job["action"] != "scan" || job["hla"].toBool ())) || job["speed"].toInt () <= 0 ||
        (!server.isEmpty () && !QFileInfo (server).isFile ()))
    {
        return false;
    }
    const QRegularExpression unsafe (R"([{}\\\x00-\x1f])");
    for (const QString& key : {"serial", "target", "interfaceCfg", "targetCfg", "fpServer"})
    {
        if (unsafe.match (QDir::fromNativeSeparators (job[key].toString ())).hasMatch ())
        {
            return false;
        }
    }
    return !serial.contains ('\\') && !job["target"].toString ().contains ('\\') &&
           (id.isEmpty () || QRegularExpression ("^0[xX][0-9a-fA-F]{1,3}$").match (id).hasMatch ());
}

/*!
 * \brief Составляет команды проверки идентификатора до разрешения записи.
 * \param job Параметры сеанса.
 * \return Сценарий чтения идентификатора и проверки семейства.
 */
static QStringList
identify (const QJsonObject& job)
{
    QStringList steps;
    if (job["transport"] == "jtag" && !job["hla"].toBool ())
    {
        steps << "set chain [capture {scan_chain}]";
        if (job["action"] == "scan")
        {
            steps << "echo $chain";
        }
        if (job["microsemi"].toBool () && job["flashPro"].toBool () && !job["targetCfg"].toString ().isEmpty ())
        {
            steps << R"(set matched 0
foreach row [split $chain "\n"] {
    if {[lindex $row 1] eq "$DEVICE.tap"} {
        set actual [lindex $row 3]
        foreach expected $device_idcodes($DEVICE) {
            if {($actual & 0x0fffffff) == ($expected & 0x0fffffff)} {set matched 1}
        }
    }
}
if {!$matched} {error {FPGA IDCODE mismatch}})";
        }
    }
    if (!job["targetCfg"].toString ().isEmpty ())
    {
        const QString expected = job["chipId"].toString ();
        const QString reg = expected.isEmpty () ? "0xe000ed00" : "0xe0042000";
        if (job["legacy"].toBool ())
        {
            steps << "mem2array fl_data 32 " + reg + " 1" << "set fl_id $fl_data(0)";
        }
        else
        {
            steps << "set fl_id [lindex [read_memory " + reg + " 32 1] 0]";
        }
        if (!expected.isEmpty ())
        {
            steps << "set fl_id [expr {$fl_id & 0xfff}]" << "if {$fl_id == 0 || $fl_id == 0xfff} {error {Invalid DBGMCU ID}}"
                  << "echo [format {%MARK%ID 0x%03x} $fl_id]";
            if (job["action"] != "scan")
            {
                steps << "if {$fl_id != " + expected + "} {error {DBGMCU ID mismatch}}";
            }
        }
        else
        {
            steps << "echo [format {%MARK%ID 0x%08x} $fl_id]" << "if {$fl_id == 0 || $fl_id == 0xffffffff} {error {Invalid CPUID}}";
            if (job["microsemi"].toBool ())
            {
                steps << "if {(($fl_id >> 4) & 0xfff) != 0xc23} {error {Expected Cortex-M3}}";
            }
        }
    }
    const QString uid = job["uidAddress"].toString ();
    if (!uid.isEmpty ())
    {
        steps << "echo {%MARK%uid}";
        if (job["legacy"].toBool ())
        {
            steps << "mem2array fl_words 32 " + uid + " 3" << "set fl_uid [format %08x%08x%08x $fl_words(0) $fl_words(1) $fl_words(2)]";
        }
        else
        {
            steps << "set fl_words [read_memory " + uid + " 32 3]"
                  << "set fl_uid [format %08x%08x%08x [lindex $fl_words 0] [lindex $fl_words 1] [lindex $fl_words 2]]";
        }
        steps << "if {$fl_uid eq {000000000000000000000000} || $fl_uid eq {ffffffffffffffffffffffff}} {error {Invalid UID}}" << "echo %MARK%UID=$fl_uid";
        const QString expected = job["expectedUid"].toString ().toLower ();
        if (!expected.isEmpty ())
        {
            steps << "if {$fl_uid ne {" + expected + "}} {error {UID mismatch}}";
        }
    }
    return steps;
}

/*!
 * \brief Готовит настройки портов, программатора и МК.
 * \param job Настройки сеанса и конфигурации.
 * \param port Ноль для отключения Tcl или порт длительного сеанса.
 * \return Общие аргументы OpenOCD.
 */
static QStringList
connectionArguments (const QJsonObject& job, quint16 port)
{
    const bool legacy = job["legacy"].toBool ();
    const bool fp = job["flashPro"].toBool ();
    const QString speed = QString::number (job["speed"].toInt ());
    const QString bus = job["transport"].toString ();
    const QString targetCfg = job["targetCfg"].toString ();
    const QString serial = job["serial"].toString ();
    const QString server = QDir::fromNativeSeparators (job["fpServer"].toString ());
    const bool modern = !legacy && (job["engine"] == "xpack" || job["engine"] == "espressif");
    QString ports = modern ? "gdb port disabled; telnet port disabled; tcl port " : "gdb_port disabled; telnet_port disabled; tcl_port ";
    ports += port ? QString::number (port) + "; bindto 127.0.0.1" : QString ("disabled");
    QStringList args {"-s", job["scripts"].toString (), "-c", ports};
    if (job["microsemi"].toBool () || fp)
    {
        args << "-c" << QString ("set DEVICE {%1}; set FLASHPRO %2; set FPGA_TAP %2; set JTAG_KHZ %3").arg (job["target"].toString (), fp ? "Y" : "N", speed);
    }
    /* В SoftConsole профиль платы сам включает интерфейс FlashPro. */
    const bool loadsProbe = fp && targetCfg == "board/microsemi-cortex-m3.cfg";
    args << "-f" << (loadsProbe ? targetCfg : job["interfaceCfg"].toString ());
    if (!serial.isEmpty ())
    {
        args << "-c" << job["selector"].toString () + " {" + serial + "}";
    }
    if (fp && !server.isEmpty ())
    {
        args << "-c" << "microsemi_flashpro fpserver_binary {" + server + "}; microsemi_flashpro fpserver_autostart on";
    }
    args << "-c" << "transport select " + (job["hla"].toBool () && !modern ? "hla_" + bus : bus);
    if (!targetCfg.isEmpty () && !loadsProbe)
    {
        args << "-f" << targetCfg;
    }
    /* В комплектных CFG STM32 обработчик examine-end изменяет DBGMCU и остановку watchdog. */
    if (modern && (targetCfg == "target/stm32f4x.cfg" || targetCfg == "target/stm32f1x.cfg") &&
        (job["action"] == "debug" || job["action"] == "board-map" || job["action"] == "check" || job["action"] == "scan"))
    {
        args << "-c" << "[target current] configure -event examine-end {}";
    }
    const QString setSpeed = (legacy ? "adapter_khz " : "adapter speed ") + speed;
    args << "-c" << setSpeed;
    if (bus == "jtag" && !job["hla"].toBool ())
    {
        /* Не использовать стандартную попытку сброса платы при ошибке обнаружения TAP. */
        args << "-c" << "proc jtag_init {} {jtag arp_init}";
    }
    return args;
}

QStringList
debugArguments (const QJsonObject& job, quint16 port, const QString& marker)
{
    if (!port || !validSession (job) || job["action"] != "debug" || !QRegularExpression ("^[a-zA-Z0-9_]+$").match (marker).hasMatch ())
    {
        return {};
    }
    auto args = connectionArguments (job, port);
    QStringList steps {"init", "poll"};
    steps << identify (job);
    const auto script = "if {[catch {\n" + steps.join ('\n') + "\n} fl_error]} {echo %MARK%ERROR=$fl_error; shutdown error} else {echo {%MARK%READY}}";
    args << "-c" << QString (script).replace ("%MARK%", marker);
    return args;
}

/*!
 * \brief Готовит аргументы OpenOCD без запуска командной оболочки.
 * \param job Настройки сеанса и конфигурации.
 * \param image Проверенный образ для записи.
 * \param memory Проверенный запрос расширенного режима.
 * \param mark Метка текущего сеанса.
 * \return Аргументы процесса, включая отдельный сценарий с контролем ошибок.
 */
static QStringList
arguments (const QJsonObject& job, const FirmwareImage& image, const MemoryOperation& memory, const QString& mark)
{
    auto args = connectionArguments (job, 0);
    const QString setSpeed = (job["legacy"].toBool () ? "adapter_khz " : "adapter speed ") + QString::number (job["speed"].toInt ());
    QStringList steps {"echo {%MARK%connect}", "init"};
    steps << identify (job);
    if (job["action"] == "board-map")
    {
        /* Драйвер может дублировать диагностику до возврата capture. Разбираем только явный ответ банка. */
        steps << (job["legacy"].toBool () ? "set desc [capture {flash info 0}]" : "set desc [capture {flash info 0 sectors}]") << "echo {%MARK%map_begin}"
              << "echo $desc" << "echo {%MARK%map_end}";
    }
    else if (job["action"] == "flash")
    {
        const QString input = image.name + (image.offset.isEmpty () ? " 0 ihex" : " " + image.offset + " bin");
        const QString write = job["microsemi"].toBool () ? "flash write_image " : "flash write_image erase ";
        steps << "reset init" << setSpeed << "echo {%MARK%write}" << write + input << "echo {%MARK%verify}" << "verify_image " + input << "echo {%MARK%reset}"
              << "poll off" << "reset run";
    }
    else if (!memory.action.isEmpty ())
    {
        steps << memory.commands (setSpeed);
    }
    QString script = "if {[catch {\n" + steps.join ('\n') + "\n} fl_error]} {echo %MARK%ERROR=$fl_error; shutdown error}\necho {%MARK%ok}\nshutdown";
    args << "-c" << script.replace ("%MARK%", mark);
    return args;
}

/*!
 * \struct Session
 * \brief Данные одного запуска OpenOCD с построчным разбором обоих потоков.
 */
struct Session
{
    QString mark; /*!< Уникальный префикс строк сценария. */
    QString stage = "config"; /*!< Текущий этап. */
    QString detected; /*!< Прочитанный идентификатор устройства или ядра. */
    QString uid; /*!< Серийный номер подключённого контроллера. */
    QString reason; /*!< Подробности сообщения об ошибке. */
    QString flashInfo; /*!< Строки геометрии банка между метками текущей сессии. */
    bool mapComplete = false; /*!< Принята одна полная пара меток геометрии. */
    QMap<int, QString> chain; /*!< Имена TAP в порядке позиций из таблицы scan_chain. */
    QStringList discovered; /*!< Порядок первого обнаружения TAP при инициализации. */
    QHash<QString, QString> idcodes; /*!< Прочитанные IDCODE по именам TAP. */
    QStringList unnamed; /*!< Значения из старых журналов без имени TAP. */
    bool skipped = false; /*!< Признак пропущенных данных. */
    bool requiresHla = false; /*!< Драйвер ST-Link явно сообщил о поддержке только старого транспорта. */
    QByteArray partial; /*!< Незавершённая строка вывода процесса. */

    /*!
     * \brief Обрабатывает очередную порцию вывода OpenOCD.
     * \param data Полученные байты.
     * \param log Приёмник строк журнала.
     */
    void read (const QByteArray& data, const LogSink& log);

    /*!
     * \brief Упорядочивает узлы по таблице scan_chain с дополнением из журнала инициализации.
     * \return Идентификаторы всех обнаруженных узлов, включая одинаковые микросхемы.
     */
    QJsonArray taps () const;
};

QJsonArray
Session::taps () const
{
    QJsonArray result;
    auto remaining = idcodes;
    for (const auto& name : chain)
    {
        if (remaining.contains (name))
        {
            result.append (remaining.take (name));
        }
    }
    for (const auto& name : discovered)
    {
        if (remaining.contains (name))
        {
            result.append (remaining.take (name));
        }
    }
    for (const auto& id : unnamed)
    {
        if (!result.contains (id))
        {
            result.append (id);
        }
    }
    return result;
}

void
Session::read (const QByteArray& data, const LogSink& log)
{
    static const QRegularExpression row (R"(^(\d+)\s+(\S+)\s+[YN]\s+(0x[0-9a-f]{8})\b)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression found (R"((?:(\S+)\s+)?tap/device found:\s*(0x[0-9a-f]{8})\b)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression failure (R"(no flash bank found|(?:wrote|verified) 0 bytes|^Error\s*:|UNEXPECTED:\s*0x)",
                                             QRegularExpression::CaseInsensitiveOption);
    partial += data;
    qsizetype start = 0;
    while (true)
    {
        const qsizetype end = partial.indexOf ('\n', start);
        if (end < 0)
        {
            break;
        }
        const QString line = QString::fromUtf8 (partial.constData () + start, end - start).trimmed ();
        start = end + 1;
        if (line.startsWith (mark))
        {
            const QString value = line.mid (mark.size ());
            if (value.startsWith ("ID "))
            {
                detected = value.mid (3);
            }
            else if (value.startsWith ("UID="))
            {
                uid = value.mid (4);
            }
            else if (value.startsWith ("ERROR="))
            {
                if (value.size () > 6)
                {
                    reason = value.mid (6);
                }
                skipped = true;
            }
            else
            {
                if (value == "map_begin")
                {
                    skipped |= stage != "connect" || detected.isEmpty () || mapComplete;
                }
                else if (value == "map_end")
                {
                    mapComplete = stage == "map_begin" && !flashInfo.isEmpty ();
                    skipped |= !mapComplete;
                }
                stage = value;
            }
        }
        else if (!line.isEmpty ())
        {
            if (stage == "map_begin" && !skipped)
            {
                if (flashInfo.size () + line.size () > 4 * 1024 * 1024)
                {
                    skipped = true;
                    reason = "Flash bank report exceeds 4 MiB";
                }
                else
                {
                    flashInfo += line + '\n';
                }
            }
            if (stage == "connect" && line.contains ("only supports deprecated HLA", Qt::CaseInsensitive))
            {
                requiresHla = true;
            }
            const auto entry = row.match (line);
            const auto startup = entry.hasMatch () ? QRegularExpressionMatch () : found.match (line);
            const QString id = (entry.hasMatch () ? entry.captured (3) : startup.captured (2)).toLower ();
            if (entry.hasMatch ())
            {
                chain.insert (entry.captured (1).toInt (), entry.captured (2));
            }
            if (!id.isEmpty () && id != "0x00000000" && id != "0xffffffff")
            {
                const QString name = entry.hasMatch () ? entry.captured (2) : startup.captured (1);
                if (name.isEmpty () || name == ":")
                {
                    unnamed.append (id);
                }
                else
                {
                    if (!entry.hasMatch () && !idcodes.contains (name))
                    {
                        discovered.append (name);
                    }
                    idcodes.insert (name, id);
                }
            }
            if (failure.match (line).hasMatch ())
            {
                skipped = true;
                reason = line;
            }
            if (log)
            {
                log (line);
            }
        }
    }
    partial.remove (0, start);
}

QJsonObject
executeOpenOcd (const QJsonObject& job, const LogSink& log, const std::atomic_bool& canceled)
{
    const bool ru = job["ru"].toBool ();
    const QString action = job["action"].toString ();
    Session state;
    MemoryOperation memory;
    const bool advanced = QStringList {"read", "write", "erase", "compare"}.contains (action);
    state.mark = "FL_" + QUuid::createUuid ().toString (QUuid::Id128) + "_";
    const auto result = [&] (const QString& code, const QString& text)
    {
        auto out = memory.details;
        out["ok"] = code == "ok";
        out["code"] = code;
        out["message"] = text;
        out["taps"] = state.taps ();
        out["detected"] = state.detected;
        if (state.requiresHla && state.stage == "connect" && state.detected.isEmpty ())
        {
            out["requiresHla"] = true;
        }
        if (action == "scan" && !job["chipId"].toString ().isEmpty () && !state.detected.isEmpty ())
        {
            out["chipIdMatches"] = job["chipId"].toString ().toUInt (nullptr, 16) == state.detected.toUInt (nullptr, 16);
        }
        out["uid"] = state.uid;
        return out;
    };
    if (!validSession (job) || (!advanced && action != "scan" && action != "check" && action != "flash" && action != "board-map"))
    {
        return result ("config", ru ? "Проверьте параметры адаптера, транспорта и МК." : "Check adapter, transport and target settings.");
    }
    FirmwareImage image;
    if (action == "flash")
    {
        auto profile = job;
        if (job["microsemi"].toBool ())
        {
            if (!writableEnvm (job))
            {
                return result ("config", ru ? "Уточните размер доступной eNVM." : "Specify writable eNVM size.");
            }
            profile["size"] = writableEnvm (job);
        }
        const QString error = loadImage (profile, image);
        if (!error.isEmpty ())
        {
            return result ("file", error);
        }
    }
    if (advanced)
    {
        const QString error = memory.prepare (job);
        if (!error.isEmpty ())
        {
            return result ("config", error);
        }
    }
    const auto& input = action == "flash" ? image.data : memory.expected;
    const QString digest = input.isEmpty () ? QString () : QString::fromLatin1 (QCryptographicHash::hash (input, QCryptographicHash::Sha256).toHex ());
    if ((action == "flash" || action == "write") && !job["imageDigest"].toString ().isEmpty () && job["imageDigest"] != digest)
    {
        return result ("file", ru ? "Файл изменился после подтверждения." : "File changed after confirmation.");
    }
    const QStringList args = arguments (job, image, memory, state.mark);
    if (job["dryRun"].toBool ())
    {
        auto plan = result ("ok", ru ? "Параметры проверены. OpenOCD не запускался." : "Parameters checked. OpenOCD was not started.");
        plan["dryRun"] = true;
        plan["imageDigest"] = digest;
        plan["exe"] = job["exe"];
        plan["arguments"] = QJsonArray::fromStringList (args);
        plan["bytes"] = advanced ? memory.length : qint64 (image.bytes);
        plan["file"] = job["file"];
        return plan;
    }
    QTemporaryDir directory;
    if (!directory.isValid ())
    {
        return result ("file", directory.errorString ());
    }
    if (action == "flash")
    {
        /* Передаём процессу проверенные байты под простым именем, доступным старым сборкам. */
        QFile snapshot (directory.filePath (image.name));
        if (!snapshot.open (QIODevice::NewOnly | QIODevice::WriteOnly) || snapshot.write (image.data) != image.data.size () || !snapshot.flush ())
        {
            return result ("file", snapshot.errorString ());
        }
    }
    const QString cancelMessage = ru ? "Операция отменена." : "Operation canceled.";
    if (canceled.load ())
    {
        return result ("cancel", cancelMessage);
    }
    QProcess process;
    process.setWorkingDirectory (directory.path ());
    process.setProcessChannelMode (QProcess::MergedChannels);
    process.start (job["exe"].toString (), args);
    if (!process.waitForStarted (5000))
    {
        return result ("config", process.errorString ());
    }
    QElapsedTimer timer;
    timer.start ();
    while (process.state () != QProcess::NotRunning)
    {
        process.waitForFinished (50);
        state.read (process.readAll (), log);
        if ((canceled.load () && !memory.prepared) || timer.elapsed () > (action == "flash" || advanced ? 300000 : 30000))
        {
            process.kill ();
            process.waitForFinished (5000);
            return canceled.load () ? result ("cancel", cancelMessage) : result ("timeout", ru ? "Истекло время ожидания OpenOCD." : "OpenOCD timed out.");
        }
        if (advanced && state.stage == "prepare" && !memory.prepared && !state.skipped && !state.detected.isEmpty ())
        {
            const QString error = memory.publish (QDir (directory.path ()));
            if (!error.isEmpty ())
            {
                process.kill ();
                process.waitForFinished (5000);
                return result ("prepare", error);
            }
        }
    }
    state.read (process.readAll () + '\n', log);
    if (process.exitStatus () != QProcess::NormalExit || process.exitCode () != 0 || state.stage != "ok" || state.skipped ||
        (job["targetCfg"].toString ().isEmpty () ? state.taps ().isEmpty () : state.detected.isEmpty ()))
    {
        const QString reason = state.reason.isEmpty () ? (ru ? "Нет подтверждения операции." : "Missing confirmation.") : state.reason;
        return result (state.stage == "ok" ? "failed" : state.stage, "OpenOCD [" + state.stage + "] " + reason);
    }
    if (action == "board-map")
    {
        bool valid = false;
        const auto id = state.detected.toUInt (&valid, 16);
        const auto expected = job["chipId"].toString ();
        if (!valid || !id || id == 0xffffffffu || (!expected.isEmpty () && id != expected.toUInt (nullptr, 16)))
        {
            return result ("connect", ru ? "Не подтверждён идентификатор МК." : "Target ID was not confirmed.");
        }
        if (!state.mapComplete)
        {
            return result ("board-map", ru ? "Неполный ответ с геометрией Flash." : "Incomplete Flash bank report.");
        }
        auto out = result ("ok", ru ? "Получен отчёт Flash банка 0." : "Received the bank 0 Flash report.");
        out["flashInfo"] = state.flashInfo;
        return out;
    }
    if (!job["uidAddress"].toString ().isEmpty () &&
        (state.uid.size () != 24 || (!job["expectedUid"].toString ().isEmpty () && state.uid != job["expectedUid"].toString ().toLower ())))
    {
        return result ("uid", ru ? "Не подтверждён UID устройства." : "UID was not confirmed.");
    }
    if (advanced)
    {
        const QString error = memory.finish (QDir (directory.path ()));
        if (!error.isEmpty ())
        {
            return result (action == "read" ? "read" : "verify", error);
        }
        if (action == "read")
        {
            return result ("ok", ru ? "Память прочитана." : "Memory read complete.");
        }
        if (action == "compare")
        {
            return result ("ok", ru ? "Содержимое совпадает с BIN." : "Memory matches the BIN file.");
        }
        if (action == "erase")
        {
            return result ("ok", ru ? "Секторы стёрты и проверены. Ядро остановлено." : "Erase verified. Core halted.");
        }
        return result ("ok", ru ? "Запись проверена обратным чтением." : "Write verified by readback.");
    }
    if (action == "flash")
    {
        return result ("ok", ru ? "Прошивка записана и проверена." : "Firmware written and verified.");
    }
    if (action == "scan" && !job["chipId"].toString ().isEmpty () && job["chipId"].toString ().toUInt (nullptr, 16) != state.detected.toUInt (nullptr, 16))
    {
        return result ("ok", ru ? "Обнаружен МК с другим идентификатором семейства." : "Detected a different MCU family ID.");
    }
    return result ("ok", ru ? "Соединение установлено." : "Connection established.");
}
