/*!
 * \file jobs.cpp
 * \brief Проверка операций, очереди сеансов и серийная прошивка.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "window.h"
#include "memorypane.h"
#include "core.h"

#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMessageBox>
#include <QtConcurrentRun>

using namespace UiKit;

/*!
 * \brief Возвращает название операции для журнала.
 * \param action Имя действия в ядре.
 * \return Краткое наименование.
 */
static QString
operation (const QString& action)
{
    const QMap<QString, QString> actions {{"check", txt ("Проверка связи", "Connection check")},
                                          {"scan", txt ("Сканирование", "Scan")},
                                          {"read", txt ("Чтение", "Read")},
                                          {"erase", txt ("Стирание", "Erase")},
                                          {"flash", txt ("Прошивка", "Flash")},
                                          {"compare", txt ("Сравнение", "Compare")},
                                          {"write", txt ("Запись", "Write")}};
    return actions.value (action);
}

/*!
 * \brief Запрашивает подтверждение с явным выбором по умолчанию.
 * \param parent Окно операции.
 * \param title Название действия.
 * \param details Содержимое предупреждения.
 * \return Явное согласие оператора.
 */
static bool
confirm (QWidget* parent, const QString& title, const QString& details)
{
    QMessageBox dialog (QMessageBox::Warning, title, {}, QMessageBox::NoButton, parent);
    dialog.setTextFormat (Qt::PlainText);
    dialog.setText (details);
    auto* accept = dialog.addButton (txt ("Продолжить", "Continue"), QMessageBox::AcceptRole);
    auto* cancel = dialog.addButton (txt ("Отмена", "Cancel"), QMessageBox::RejectRole);
    dialog.setDefaultButton (cancel);
    dialog.setEscapeButton (cancel);
    dialog.exec ();
    return dialog.clickedButton () == accept;
}

void
LoaderWindow::start (QJsonObject options)
{
    const auto item = current ();
    const QString id = item["id"].toString ();
    if (!active || tasks.contains (id) || !batch.isEmpty () || debugging ())
    {
        return;
    }
    const auto action = options["action"].toString ();
    QJsonObject job;
    for (const auto& key :
         {"name", "id", "target", "speed", "probe", "serial", "path", "engine", "writableSize", "transport", "address", "flashProPort", "file"})
    {
        job[key] = item.value (key);
    }
    for (auto it = options.begin (); it != options.end (); ++it)
    {
        job[it.key ()] = it.value ();
    }
    job["ru"] = ru;
    const bool simulate = options["dryRun"].toBool ();
    job["dryRun"] = true;
    const auto plan = runJob (job, {}, std::atomic_bool {false});
    if (simulate || !plan["ok"].toBool ())
    {
        if (simulate && plan["ok"].toBool ())
        {
            record (QFileInfo (plan["exe"].toString ()).absoluteFilePath () + "    ·    " + amount (plan["bytes"].toInteger ()));
            record (QString::fromUtf8 (QJsonDocument (plan["arguments"].toArray ()).toJson (QJsonDocument::Compact)), true);
        }
        finish (job, plan);
        return;
    }
    if (testMode)
    {
        return;
    }
    job["dryRun"] = false;
    const bool production = options["startSeries"].toBool ();
    if (action == "flash" || action == "write" || action == "erase" || job["region"] == "raw")
    {
        QJsonArray found;
        for (const auto& value : discoverProbes (profiles["probes"].toArray ()))
        {
            const auto part = value.toObject ();
            if (part["probe"] == job["probe"] && (job["serial"].toString ().isEmpty () || job["serial"] == part["serial"]) &&
                (job["path"].toString ().isEmpty () || job["path"] == part["path"]))
            {
                found.append (part);
            }
        }
        if (found.size () != 1 || found.first ().toObject ()["ambiguous"].toBool ())
        {
            const auto message = found.isEmpty () ? txt ("Программатор не найден", "Probe not found")
                                                  : txt ("Выберите экземпляр по серийному номеру", "Select one probe by serial number");
            finish (job, {{"message", message}, {"code", "probe"}});
            return;
        }
        const auto device = found.first ().toObject ();
        job["serial"] = device["serial"];
        job["path"] = device["path"];
        job["imageDigest"] = plan["imageDigest"];
        const QString number = job["serial"].toString ();
        QString info = job["name"].toString () + "   ·   " + job["target"].toString () + "\n" + device["name"].toString () + "   ·   " +
                       (number.isEmpty () ? device["path"].toString () : number) + "\n\n";
        if (action == "flash" || action == "write")
        {
            info += QFileInfo (job["file"].toString ()).fileName () + "\n";
        }
        if (action == "flash" && job["file"].toString ().endsWith (".hex", Qt::CaseInsensitive))
        {
            info += txt ("Адреса из Intel HEX", "Addresses from Intel HEX");
        }
        else
        {
            const auto start = job["address"].toString ().toUInt (nullptr, 0);
            info += hexAddress (start) + " – " + hexAddress (quint64 (start) + plan["bytes"].toInteger () - 1);
        }
        info += "   ·   " + amount (plan["bytes"].toInteger ());
        if (plan.contains ("firstSector"))
        {
            info += txt ("\nСтраницы / секторы ", "\nPages / sectors ") + QString::number (plan["firstSector"].toInt ()) + " – " +
                    QString::number (plan["lastSector"].toInt ());
        }
        if (production)
        {
            info += txt ("\n\nПосле запуска каждая плата с новым UID будет прошита автоматически. Для завершения нажмите «Остановить».",
                         "\n\nEvery board with a new UID will be flashed automatically. Press Stop to end the session.");
        }
        if (action == "flash")
        {
            info += txt ("\n\nПри стирании могут быть потеряны другие данные затронутых секторов. После проверки МК перезапустится.",
                         "\n\nErase may remove other data in affected sectors. The MCU will reset after verification.");
        }
        else if (job["region"] == "raw")
        {
            info += txt ("\n\nЧтение регистров периферии может изменить их состояние.", "\n\nReading peripheral registers can change their state.");
        }
        else if (job["region"] == "ram")
        {
            info += txt ("\n\nИзменение ОЗУ может повлиять на работающую программу.", "\n\nChanging RAM may affect the running program.");
        }
        else
        {
            info += txt ("\n\nПосле операции ядро останется остановленным.", "\n\nThe core will remain halted.");
        }
        if (!confirm (this, production ? txt ("Серийная прошивка", "Production flashing") : operation (action), info))
        {
            return;
        }
    }
    if (production)
    {
        flashed.clear ();
        job["production"] = true;
        batch = job;
        productionTimer.start (2000);
        pollBatch ();
        return;
    }
    dispatch (job);
}

void
LoaderWindow::dispatch (const QJsonObject& job)
{
    const auto id = job["id"].toString ();
    auto flag = std::make_shared<std::atomic_bool> (false);
    tasks.insert (id, flag);
    const auto prefix = job["name"].toString () + "   ·   ";
    const bool poll = job["production"].toBool () && job["action"] == "check";
    if (!poll)
    {
        record (prefix + operation (job["action"].toString ()) + "   ·   " + job["target"].toString ());
    }
    if (job["action"] == "read" || job["action"] == "write" || job["action"] == "erase" || job["production"].toBool ())
    {
        tree->setEnabled (false);
    }
    syncState ();
    auto* watcher = new QFutureWatcher<QJsonObject> (this);
    connect (watcher, &QFutureWatcher<QJsonObject>::finished, this,
             [this, watcher, id, job]
             {
                 const auto result = watcher->result ();
                 watcher->deleteLater ();
                 tasks.remove (id);
                 finish (job, result);
             });
    watcher->setFuture (QtConcurrent::run (
        [this, job, flag, prefix, poll]
        {
            const auto append = [this, prefix, poll] (const QString& line)
            {
                if (!poll)
                {
                    QMetaObject::invokeMethod (this, [this, line, prefix] { record (prefix + line, true); }, Qt::QueuedConnection);
                }
            };
            return runJob (job, append, *flag);
        }));
}

void
LoaderWindow::finish (const QJsonObject& job, const QJsonObject& result)
{
    const auto id = job["id"].toString ();
    const bool ok = result["ok"].toBool ();
    const QString action = job["action"].toString ();
    const bool production = job["production"].toBool ();
    const auto uid = result["uid"].toString ();
    if (production && action == "check" && !batch.isEmpty ())
    {
        if (ok && !uid.isEmpty () && !flashed.contains (uid))
        {
            auto next = batch;
            next["expectedUid"] = uid;
            record ("UID   " + uid);
            dispatch (next);
            return;
        }
        const QString note = ok ? txt ("Ожидание следующей платы", "Waiting for the next board") : result["message"].toString ();
        if (states.value (id) != note)
        {
            record (note);
            states[id] = note;
        }
        syncState ();
        return;
    }
    if (production && action == "flash" && !batch.isEmpty ())
    {
        if (ok)
        {
            flashed.insert (job["expectedUid"].toString ());
        }
        else
        {
            batch = {};
            productionTimer.stop ();
            record (txt ("Серия остановлена после ошибки", "Production stopped after an error"));
        }
    }
    const auto code = result["code"].toString ();
    QString text = result["message"].toString ();
    if (code == "connect")
    {
        text = txt ("Нет связи с МК. ", "Target connection failed. ") + text;
    }
    if (ok && action == "write" && job["region"] == "flash")
    {
        text += txt (" Ядро остановлено.", " Core halted.");
    }
    if (!result["detected"].toString ().isEmpty ())
    {
        text += "   ·   ID " + result["detected"].toString ();
    }
    if (result["hla"].toBool ())
    {
        text += "   ·   ST-Link HLA";
    }
    record (job["name"].toString () + "   ·   " + text);
    const auto taps = result["taps"].toArray ();
    for (qsizetype i = 0; i < taps.size (); ++i)
    {
        record ("JTAG TAP " + QString::number (i) + "   ·   " + taps.at (i).toString ());
    }
    if (ok && action == "scan" && !result["detected"].toString ().isEmpty ())
    {
        QStringList names;
        for (const auto& entry : profiles["targets"].toArray ())
        {
            const auto part = entry.toObject ();
            if (part["chipId"].toString ().compare (result["detected"].toString (), Qt::CaseInsensitive) == 0)
            {
                names.append (part["name"].toString ());
            }
        }
        if (!names.isEmpty ())
        {
            record (txt ("Возможные МК семейства — ", "Possible family members — ") + names.join (", "));
        }
        if (!result["chipIdMatches"].toBool (true))
        {
            record (txt ("Выбранный профиль не соответствует МК. Проверьте маркировку.", "Target profile mismatch. Check the chip marking."));
        }
    }
    if (ok && action == "write" && job["buffer"].toBool () && !job["dryRun"].toBool () && current ()["id"] == id)
    {
        memory->markWritten ();
    }
    if (action == "read" && ok && current ()["id"] == id)
    {
        memory->display (result);
    }
    states[id] = ok ? (job["dryRun"].toBool () ? txt ("Проверено без платы", "Validated offline") : operation (action) + txt (" · готово", " · complete"))
                    : txt ("Ошибка · см. журнал", "Error · see log");
    if (ok && action == "flash" && !job["dryRun"].toBool ())
    {
        states[id] = txt ("Прошито и проверено", "Flashed and verified");
    }
    else if (!result["chipIdMatches"].toBool (true))
    {
        states[id] = txt ("Профиль МК не совпадает", "Target mismatch");
    }
    if (batch.isEmpty () && tasks.isEmpty ())
    {
        tree->setEnabled (true);
    }
    syncState ();
}

void
LoaderWindow::toggleBatch ()
{
    if (tasks.isEmpty () && batch.isEmpty ())
    {
        start ({{"action", "flash"}, {"startSeries", true}});
    }
}

void
LoaderWindow::pollBatch ()
{
    if (!batch.isEmpty () && tasks.isEmpty ())
    {
        auto check = batch;
        check["action"] = "check";
        dispatch (check);
    }
}
