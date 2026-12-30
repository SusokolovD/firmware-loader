/*!
 * \file core.cpp
 * \brief Каталог профилей и подбор параметров сеанса OpenOCD.
 * \version 0.10.0
 * \date 2026-12-30
 */

#include "core.h"
#include "mapimport.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QMap>
#include <QRegularExpression>
#include <utility>

/*!
 * \brief Возвращает профиль по имени.
 * \param list Коллекция профилей.
 * \param id Идентификатор профиля.
 * \return Найденная запись или пустой объект.
 */
static QJsonObject
lookup (const QJsonArray& list, const QString& id)
{
    for (const auto& entry : list)
    {
        if (entry.toObject ().value ("id").toString () == id)
        {
            return entry.toObject ();
        }
    }
    return {};
}

/*!
 * \brief Проверяет адрес, размер и пересечения до включения области в карту.
 * \param block Область памяти из профиля.
 * \param ranges Ранее проверенные полуоткрытые интервалы.
 * \return Истина для непустой области, целиком находящейся в пределах 32-битного адресного пространства.
 */
static bool
addRegion (const QJsonObject& block, QMap<quint64, quint64>& ranges)
{
    static const QRegularExpression hex (R"(\A0[xX][0-9a-fA-F]{1,8}\z)");
    const auto address = block["base"].toString ();
    const int size = block["size"].toInt ();
    if (!hex.match (address).hasMatch () || size <= 0)
    {
        return false;
    }

    const quint64 first = address.toUInt (nullptr, 16);
    const quint64 end = first + size;
    const auto next = ranges.lowerBound (first);
    if (end > 0x100000000ULL || (next != ranges.end () && next.key () < end) || (next != ranges.begin () && std::prev (next).value () > first))
    {
        return false;
    }
    ranges.insert (first, end);
    return true;
}

QString
validateMemoryMap (const QJsonObject& target, bool ru)
{
    QMap<quint64, quint64> ranges;
    if (!addRegion (target, ranges))
    {
        return ru ? "Проверьте начальный адрес 0x… и размер ПЗУ." : "Check the 0x… flash address and size.";
    }
    const int size = target["size"].toInt ();
    const int page = target["pageSize"].toInt ();
    if (target.contains ("envmSize") && (page != 128 || size > target["envmSize"].toInt () || target["base"].toString ().toUInt (nullptr, 16) != 0x60000000 ||
                                         target["eraseSupported"].toBool (true) || !target.contains ("writableSize")))
    {
        return ru ? "У A2F eNVM начинается с 0x60000000, размер страницы 128 байт. Проверьте объём МК."
                  : "A2F eNVM starts at 0x60000000 with 128-byte pages. Check device capacity.";
    }
    if (target.contains ("pageSize") && (page <= 0 || size % page != 0 || size / page > 65536))
    {
        return ru ? "ПЗУ должно содержать от 1 до 65536 целых страниц." : "Flash must contain 1 to 65536 whole pages.";
    }
    const auto sectors = target["sectors"].toArray ();
    if (target.contains ("sectors") && (!target["sectors"].isArray () || sectors.size () > 65536))
    {
        return ru ? "Ожидается список не более чем из 65536 секторов." : "Expected a list of up to 65536 sectors.";
    }
    qint64 total = 0;
    for (const auto& entry : sectors)
    {
        const int length = entry.toInt ();
        if (length <= 0 || (page && length != page))
        {
            return ru ? "Проверьте размеры секторов и шаг страниц." : "Check sector sizes and page size.";
        }
        total += length;
    }
    if (!sectors.isEmpty () && total != size)
    {
        return ru ? "Сумма размеров секторов не равна объёму ПЗУ." : "Sector sizes must add up to the flash size.";
    }
    if (target.contains ("writableSize"))
    {
        const int limit = target["writableSize"].toInt (-1);
        if (page <= 0 || limit < 0 || limit > size || limit % page != 0)
        {
            return ru ? "Неверная граница записи eNVM." : "Invalid writable eNVM boundary.";
        }
    }
    if (target.contains ("ram") && !target["ram"].isArray ())
    {
        return ru ? "Ожидается список областей ОЗУ." : "Expected a list of RAM regions.";
    }
    for (const auto& value : target["ram"].toArray ())
    {
        const auto ram = value.toObject ();
        if (!addRegion (ram, ranges))
        {
            return ru ? "Диапазон ОЗУ недопустим или пересекается с другой областью." : "Invalid or overlapping RAM region.";
        }
        if (ram["name"].toString ().trimmed ().isEmpty () || (ram.contains ("pageSize") && ram["pageSize"].toInt () <= 0))
        {
            return ru ? "Укажите имя области ОЗУ и положительный шаг страниц." : "Provide a RAM region name and a positive page size.";
        }
    }
    return {};
}

/*!
 * \brief Подменяет только карту памяти и при необходимости разворачивает равномерные страницы.
 * \param row Профиль МК с исходными параметрами.
 * \param replacement Пользовательская карта, если она задана.
 */
static void
applyMemoryMap (QJsonObject& row, const QJsonValue& replacement)
{
    if (!replacement.isUndefined ())
    {
        const auto map = replacement.toObject ();
        for (const auto& field : {"base", "size", "pageSize", "sectors", "ram"})
        {
            row[field] = map.value (field);
        }
        if (map.contains ("writableSize"))
        {
            row["writableSize"] = map["writableSize"];
        }
        if (map.contains ("eraseSupported") && row["eraseSupported"].toBool (true))
        {
            row["eraseSupported"] = map["eraseSupported"];
        }
    }
    auto memory = row.value ("ram").toArray ();
    for (qsizetype i = 0; i < memory.size (); ++i)
    {
        auto ram = memory[i].toObject ();
        if (!ram.contains ("pageSize"))
        {
            ram["pageSize"] = 256;
            memory[i] = ram;
        }
    }
    if (!memory.isEmpty ())
    {
        row["ram"] = memory;
    }
    /* Размер страницы eNVM не означает поддержку отдельной команды стирания. */
    if (!row.contains ("sectors") && row.value ("eraseSupported").toBool (true))
    {
        const int bytes = row["size"].toInt ();
        const int page = row.value ("pageSize").toInt ();
        if (bytes > 0 && page > 0 && bytes % page == 0 && bytes / page <= 65536)
        {
            QJsonArray sectors;
            for (int i = 0; i < bytes / page; ++i)
            {
                sectors.append (page);
            }
            row["sectors"] = sectors;
        }
    }
}

QString
catalogPath ()
{
    const auto path = QDir (QCoreApplication::applicationDirPath ()).filePath ("config/catalog.json");
    return QFileInfo::exists (path) ? path : QStringLiteral (":/config/catalog.json");
}

QJsonObject
catalog ()
{
    const QDir folder (QCoreApplication::applicationDirPath ());
    QJsonObject result;
    QJsonObject maps;
    const auto local = folder.filePath ("config/local.json");
    for (const auto& file : {catalogPath (), local})
    {
        QFile input (file);
        if (file == local && !input.exists ())
        {
            continue;
        }
        if (!input.open (QIODevice::ReadOnly))
        {
            return {};
        }
        const auto doc = QJsonDocument::fromJson (input.readAll ());
        if (!doc.isObject ())
        {
            return {};
        }
        if (doc.object ().contains ("maps"))
        {
            if (!doc.object ()["maps"].isObject ())
            {
                return {};
            }
            maps = doc.object ()["maps"].toObject ();
        }
        for (const auto& key : {"engines", "probes", "targets"})
        {
            QJsonArray items = result.value (key).toArray ();
            for (const auto& item : doc.object ().value (key).toArray ())
            {
                auto row = item.toObject ();
                const auto id = row.value ("id").toString ();
                if (id.isEmpty () || !lookup (items, id).isEmpty ())
                {
                    return {};
                }
                if (QString::fromLatin1 (key) == "engines")
                {
                    for (const auto& path : {"exe", "scripts", "fpServer"})
                    {
                        const QString name = row.value (path).toString ();
                        if (name.isEmpty ())
                        {
                            continue;
                        }
                        QString absolute = folder.absoluteFilePath (name);
                        if (!QFileInfo::exists (absolute) && folder.dirName () == "build-msvc" && QDir::isRelativePath (name))
                        {
                            absolute = QDir::cleanPath (folder.filePath ("../" + name));
                        }
                        row[path] = absolute;
                    }
                    const QFileInfo program (row.value ("exe").toString ());
                    row["available"] = program.isFile () && program.isExecutable () && QFileInfo (row.value ("scripts").toString ()).isDir ();
                }
                items.append (row);
            }
            result[key] = items;
        }
    }
    QJsonArray targets;
    for (const auto& entry : result.value ("targets").toArray ())
    {
        auto row = entry.toObject ();
        applyMemoryMap (row, maps.value (row.value ("id").toString ()));
        targets.append (row);
    }
    result["targets"] = targets;
    return result;
}

/*!
 * \brief Проверяет наличие файлов и совместимость версии OpenOCD с устройством.
 * \param engine Проверяемая сборка с абсолютными путями.
 * \param probe Профиль программатора.
 * \param job Параметры подключения, в том числе требуемые скрипты и идентификатор USB.
 * \return Причина отказа или пустая строка, если параметры выбранной сборки добавлены в задание.
 */
static QString
configureEngine (const QJsonObject& engine, const QJsonObject& probe, QJsonObject& job)
{
    const bool ru = job["ru"].toBool ();
    const bool fp = job["flashPro"].toBool ();
    const bool legacy = engine["legacy"].toBool ();
    if ((fp || job["microsemi"].toBool ()) && !engine["microsemi"].toBool ())
    {
        return ru ? "нужна сборка Microsemi" : "Microsemi build required";
    }

    const QFileInfo program (engine["exe"].toString ());
    const QDir scripts (engine["scripts"].toString ());
    if (!program.isFile () || !program.isExecutable ())
    {
        return (ru ? "недоступен исполняемый файл " : "executable unavailable ") + program.filePath ();
    }
    if (engine["scripts"].toString ().isEmpty () || !scripts.exists ())
    {
        return (ru ? "нет каталога скриптов " : "missing script directory ") + scripts.path ();
    }
    QStringList required {probe["interfaceCfg"].toString ()};
    if (!job["target"].toString ().isEmpty ())
    {
        required.append (job["targetCfg"].toString ());
    }
    if (job["targetCfg"] == "board/microsemi-cortex-m3.cfg" && legacy)
    {
        required << "interface/microsemi-flashpro.cfg" << "target/microsemi-cortex-m3.cfg";
    }
    for (const auto& file : std::as_const (required))
    {
        const QFileInfo info (scripts, file);
        if (file.isEmpty () || !info.isFile () || !info.isReadable ())
        {
            return (ru ? "недоступен скрипт " : "missing script ") + info.filePath ();
        }
    }
    const auto server = engine["fpServer"].toString ();
    if (fp && !server.isEmpty () && !QFileInfo (server).isFile ())
    {
        return (ru ? "не найден fpServer " : "missing fpServer ") + server;
    }

    bool hla = false;
    if (probe["id"] == "stlink")
    {
        /* В старых сборках и в 0.12.0 штатный stlink.cfg использует HLA. Новые конфиги могут выбирать DAP. */
        QFile config (scripts.filePath (required.first ()));
        if (!config.open (QIODevice::ReadOnly))
        {
            return config.errorString ();
        }
        const QString source = QString::fromUtf8 (config.read (65536)).toLower ();
        static const QRegularExpression driver (R"((?:^|\n)\s*(?:interface|adapter\s+driver)\s+hla\b)");
        hla = engine["hla"].toBool () || driver.match (source).hasMatch ();
        const auto usb = job["usb"].toString ();
        if (usb.startsWith ("0483:") && source.contains ("0x0483") && !source.contains ("0x" + usb.right (4)))
        {
            return (ru ? "конфигурация ST-Link не поддерживает " : "ST-Link script does not support ") + usb;
        }
    }
    if (hla && job["target"].toString ().isEmpty ())
    {
        return ru ? "для ST-Link HLA выберите МК" : "choose a target for ST-Link HLA";
    }
    const QString selector = legacy || fp ? probe["legacySelector"].toString () : "adapter serial";
    if (!job["serial"].toString ().isEmpty () && selector.isEmpty ())
    {
        return ru ? "не задана команда выбора по серийному номеру" : "missing serial selection command";
    }
    job["engine"] = engine["id"];
    job["exe"] = program.filePath ();
    job["scripts"] = scripts.path ();
    job["legacy"] = legacy;
    job["fpServer"] = fp ? server : QString ();
    job["hla"] = hla;
    job["selector"] = selector;
    return {};
}

/*!
 * \brief Выбирает единственный доступный экземпляр по привязке проекта.
 * \param request Профиль пользователя с серийным номером или путём устройства.
 * \param probe Профиль программатора.
 * \param ambiguous Признак неоднозначного результата.
 * \return Найденный экземпляр либо пустой объект при отсутствии однозначного соответствия.
 */
static QJsonObject
selectDevice (const QJsonObject& request, const QJsonObject& probe, bool& ambiguous)
{
    const QString serial = request["serial"].toString ();
    const QString path = request["path"].toString ();
    const auto devices = discoverProbes ({probe});
    QJsonObject selected;
    ambiguous = false;
    for (const auto& item : devices)
    {
        const auto candidate = item.toObject ();
        if ((!serial.isEmpty () && candidate["serial"] != serial) || (!path.isEmpty () && candidate["path"] != path))
        {
            continue;
        }
        if (candidate["ambiguous"].toBool () || !selected.isEmpty () || (devices.size () > 1 && candidate["serial"].toString ().isEmpty ()))
        {
            ambiguous = true;
            return {};
        }
        selected = candidate;
    }
    return selected;
}

/*!
 * \brief Даёт одинаковый путь блокировки разным профилям одного физического программатора.
 * \param key Стабильный идентификатор без зависимости от версии OpenOCD.
 * \return Имя файла без специальных символов пути ОС.
 */
static QString
lockPath (const QString& key)
{
    const auto digest = QCryptographicHash::hash (key.toCaseFolded ().toUtf8 (), QCryptographicHash::Sha256);
    return QDir::temp ().filePath ("fwloader-" + QString::fromLatin1 (digest.toHex ()) + ".lock");
}

QJsonObject
runJob (const QJsonObject& request, const LogSink& log, const std::atomic_bool& canceled)
{
    return withProbe (request, log, canceled, executeOpenOcd);
}

/*!
 * \brief Проверяет привязку и удерживает обе блокировки при работе с выбранным программатором.
 * \param request Параметры запроса.
 * \param log Приёмник журнала.
 * \param canceled Запрос отмены.
 * \param operation Действие для проверенного адаптера.
 * \param draft Черновик профиля, допустимый только для чтения геометрии.
 * \return Ответ исполнителя либо причина отказа.
 */
static QJsonObject
withProbe (const QJsonObject& request, const LogSink& log, const std::atomic_bool& canceled, const ProbeOperation& operation, const QJsonObject* draft)
{
    const bool ru = request.value ("ru").toBool ();
    const auto fail = [ru] (const QString& russian, const QString& english)
    { return QJsonObject {{"ok", false}, {"code", "config"}, {"message", ru ? russian : english}}; };
    const auto data = catalog ();
    if (data.isEmpty ())
    {
        return fail ("Проверьте config/catalog.json и config/local.json, включая уникальность id.",
                     "Check config/catalog.json and config/local.json for errors or duplicate ids.");
    }
    const auto probeId = request["probe"].toString ();
    const auto probe = lookup (data["probes"].toArray (), probeId);
    const auto targetId = request["target"].toString ().trimmed ();
    const auto action = request["action"].toString ();
    if ((draft != nullptr) != (action == "board-map"))
    {
        return fail ("Черновик доступен только для чтения карты.", "A draft is only valid for a memory map query.");
    }
    const auto target = draft ? *draft : lookup (data["targets"].toArray (), targetId);
    const bool bare = action == "scan" && targetId.isEmpty ();
    if (probe.isEmpty () || (target.isEmpty () && !bare))
    {
        return fail ("Проверьте профиль программатора и МК", "Check the probe and target profiles");
    }
    if (!bare && !draft)
    {
        const auto error = validateMemoryMap (target, ru);
        if (!error.isEmpty ())
        {
            return fail (error, error);
        }
    }
    const bool fp = probe["flashPro"].toBool ();
    const bool microsemi = target["microsemi"].toBool () || fp;
    const auto transports = probe["transports"].toArray ();
    const auto transport = request["transport"].toString (microsemi || bare ? "jtag" : transports.at (0).toString ()).toLower ();
    if (!transports.contains (transport) || (microsemi && transport != "jtag") || (!bare && !target["probes"].toArray ().contains (probeId)) ||
        (bare && (fp || transport != "jtag")))
    {
        return fail ("Несовместимые МК, программатор или интерфейс. Для SWD и FlashPro выберите МК.",
                     "Incompatible target, probe or transport. Select a target for SWD and FlashPro.");
    }

    QJsonObject job = target;
    for (const auto& key : {"action", "ru", "dryRun", "probe", "file", "region", "length", "production", "expectedUid", "imageDigest"})
    {
        job[key] = request[key];
    }
    job["target"] = targetId;
    job["interfaceCfg"] = probe["interfaceCfg"];
    job["flashPro"] = fp;
    job["transport"] = transport;
    job["speed"] = request["speed"].toInt (1000);
    job["address"] = request["address"].toString (target["base"].toString ());
    if (!job["production"].toBool ())
    {
        job.remove ("uidAddress");
    }
    else if (target["uidAddress"].toString ().isEmpty () || (action == "flash" && job["expectedUid"].toString ().isEmpty ()))
    {
        return fail ("Для серийного режима нужен UID контроллера. Сначала проверьте плату.", "Production mode requires a target UID. Check the board first.");
    }

    /* У SmartFusion последние страницы заняты настройками MSS. Их количество зависит от проекта Libero. */
    if (target.contains ("writableSize") && (action == "flash" || (action == "write" && job["region"] == "flash")))
    {
        const int page = target["pageSize"].toInt ();
        const int limit = request.contains ("writableSize") ? request["writableSize"].toInt () : target["writableSize"].toInt ();
        if (page <= 0 || limit <= 0 || limit > target["size"].toInt () || limit % page != 0)
        {
            return fail ("Укажите размер доступной eNVM по числу свободных страниц в Libero.",
                         "Set writable eNVM size using the number of available pages in Libero.");
        }
        job["writableSize"] = limit;
        job["size"] = limit;
    }
    if (action == "erase" && !target["eraseSupported"].toBool (true))
    {
        return fail ("Для этого МК отдельное стирание не поддерживается.", "Separate erase is unsupported for this target.");
    }

    const bool dryRun = request["dryRun"].toBool ();
    bool ambiguous = false;
    QJsonObject selected;
    if (!dryRun)
    {
        selected = selectDevice (request, probe, ambiguous);
        if (ambiguous)
        {
            return fail ("Неоднозначный выбор программатора. Укажите уникальный серийный номер.", "Ambiguous probe selection. Specify a unique serial number.");
        }
        if (selected.isEmpty ())
        {
            return fail ("Выбранный программатор не найден. Проверьте номер и USB-порт.", "Selected probe not found. Check serial number and USB port.");
        }
        job["usb"] = selected["usb"];
    }
    /* FlashPro принимает имя порта из программного обеспечения Microsemi, не серийный номер USB. */
    job["serial"] = fp ? request["flashProPort"] : (dryRun ? request["serial"] : selected.value ("serial"));

    const QString preferred = request["engine"].toString ();
    QStringList problems;
    int score = -1;
    for (const auto& item : data["engines"].toArray ())
    {
        const auto row = item.toObject ();
        if (!preferred.isEmpty () && preferred != "auto" && row["id"] != preferred)
        {
            continue;
        }
        const int priority = (row["microsemi"].toBool () == microsemi ? 2 : 0) + (row["legacy"].toBool () ? 0 : 1);
        if (priority <= score)
        {
            continue;
        }
        const auto reason = configureEngine (row, probe, job);
        if (!reason.isEmpty ())
        {
            problems.append (row["id"].toString () + " — " + reason);
            continue;
        }
        score = priority;
    }
    if (score < 0)
    {
        const auto detail = problems.isEmpty () ? preferred : problems.join ('\n');
        return fail ("Нет подходящей сборки OpenOCD.\n" + detail, "No compatible OpenOCD installation.\n" + detail);
    }
    if (dryRun)
    {
        return executeOpenOcd (job, log, canceled);
    }

    /* Разные профили не должны занимать один USB-порт. Привязка по номеру остаётся в силе при переносе адаптера в другой порт. */
    const QString number = selected["serial"].toString ();
    const QString key = fp ? "flashpro" : selected["usb"].toString () + "/" + number;
    QLockFile serialLock (lockPath ("serial/" + key));
    QLockFile portLock (lockPath ("port/" + selected["path"].toString ()));
    serialLock.setStaleLockTime (0);
    portLock.setStaleLockTime (0);
    if (!serialLock.tryLock () || !portLock.tryLock ())
    {
        return fail ("Программатор занят или недоступна блокировка.", "Probe busy or unable to acquire the lock.");
    }
    if (selected != selectDevice (request, probe, ambiguous))
    {
        return fail ("При подготовке изменилось подключение программатора. Повторите поиск.", "Probe changed during preparation. Scan again.");
    }
    if (log)
    {
        log ("OpenOCD — " + job["exe"].toString ());
    }
    const auto attempt = operation (job, log, canceled);
    /* Старые ST-Link/V2 до V2J24 не реализуют DAP. Повтор допустим только при явном отказе драйвера до чтения ID. */
    if (probeId != "stlink" || job["hla"].toBool () || job["legacy"].toBool () || attempt["code"] != "connect" || !attempt["requiresHla"].toBool () ||
        !attempt["detected"].toString ().isEmpty () || canceled.load ())
    {
        return attempt;
    }
    if (bare)
    {
        return fail ("Для этого ST-Link требуется режим HLA. Выберите профиль МК.", "This ST-Link requires HLA. Choose a target profile.");
    }
    const QString script = "interface/stlink-hla.cfg";
    if (!QFileInfo (QDir (job["scripts"].toString ()), script).isFile ())
    {
        return fail ("Для этого ST-Link нужна сборка с interface/stlink-hla.cfg.", "This ST-Link requires a build with interface/stlink-hla.cfg.");
    }
    if (selected != selectDevice (request, probe, ambiguous))
    {
        return fail ("Изменилось подключение ST-Link. Повторите поиск.", "ST-Link connection changed. Scan again.");
    }
    if (log)
    {
        log (ru ? "ST-Link требует режим совместимости HLA. Подключение через stlink-hla.cfg."
                : "This ST-Link requires HLA compatibility mode. Connecting with stlink-hla.cfg.");
    }
    job["interfaceCfg"] = script;
    job["hla"] = true;
    auto result = operation (job, log, canceled);
    result["hla"] = true;
    return result;
}

QJsonObject
withProbe (const QJsonObject& request, const LogSink& log, const std::atomic_bool& canceled, const ProbeOperation& operation)
{
    return withProbe (request, log, canceled, operation, nullptr);
}

QJsonObject
readBoardMap (const QJsonObject& request, const QJsonObject& target, const LogSink& log, const std::atomic_bool& canceled)
{
    const bool ru = request["ru"].toBool ();
    const auto fail = [] (const QString& reason) { return QJsonObject {{"error", reason}}; };
    if (canceled.load () || request["dryRun"].toBool ())
    {
        return fail (ru ? "Чтение карты не запускалось." : "Memory map query was not started.");
    }
    const auto id = target["id"].toString ().trimmed ();
    const auto cfg = target["targetCfg"].toString ();
    if (id.isEmpty () || !cfg.endsWith (".cfg", Qt::CaseInsensitive) || !target["probes"].toArray ().contains (request["probe"].toString ()) ||
        (target.contains ("chipId") && !QRegularExpression (R"(\A0[xX][0-9a-fA-F]{1,3}\z)").match (target["chipId"].toString ()).hasMatch ()))
    {
        return fail (ru ? "Проверьте id, targetCfg, probes и chipId контроллера." : "Check the target id, targetCfg, probes and chipId.");
    }
    /* В черновик не переносятся операции над памятью, имена файлов и параметры других сеансов. */
    QJsonObject draft {{"id", id}, {"targetCfg", cfg}, {"probes", target["probes"]}, {"microsemi", target["microsemi"]}, {"chipId", target["chipId"]}};
    QJsonObject query {{"action", "board-map"}, {"target", id}};
    for (const auto& key : {"ru", "probe", "serial", "path", "flashProPort", "engine", "speed", "transport"})
    {
        query[key] = request[key];
    }
    const auto result = withProbe (query, log, canceled, executeOpenOcd, &draft);
    if (canceled.load ())
    {
        return fail (ru ? "Чтение карты отменено." : "Memory map query canceled.");
    }
    if (!result["ok"].toBool () || result["flashInfo"].toString ().isEmpty ())
    {
        return fail (result["message"].toString (ru ? "Не получена геометрия Flash." : "Missing Flash bank geometry."));
    }
    return mapFromFlashInfo (result["flashInfo"].toString (), ru);
}
