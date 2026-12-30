/*!
 * \file devices.cpp
 * \brief Обновление подключений и параметров выбранной платы.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "window.h"
#include "core.h"
#include "memorypane.h"
#include "debugpane.h"

#include <QFileInfo>
#include <QDir>
#include <QStandardItemModel>

using namespace UiKit;

/*!
 * \brief Показывает номер устройства либо его расположение на шине.
 * \param device Обнаруженный программатор или сохранённая привязка.
 * \return Краткая подпись для списка и окна выбора.
 */
static QString
probeLabel (const QJsonObject& device)
{
    const QString serial = device["serial"].toString ();
    if (!serial.isEmpty ())
    {
        return serial;
    }
    const QString path = device["path"].toString ();
    const auto port = path.indexOf ("USB(");
    const auto location = port >= 0 ? path.mid (port) : path.right (20);
    return location + txt (" · без номера", " · no serial");
}

QJsonObject
LoaderWindow::current () const
{
    return active ? active->data (0, Qt::UserRole).toJsonObject () : QJsonObject ();
}

void
LoaderWindow::configureDebug (const QJsonObject& profile)
{
    delete debug;
    debug = new DebugPane (profile, current ()["debug"].toObject ());
    debugLayout->addWidget (debug);
    debug->device = [this] { return current (); };
    debug->boards = [this] { return snapshot ()["devices"].toArray (); };
    debug->journal = [this] (const QString& line) { record (line, line.contains ('\n') || line.startsWith ("OpenOCD — ")); };
    debug->state = [this]
    {
        focusDebug->setChecked (debugging ());
        syncState ();
    };
    debug->modified = [this]
    {
        if (active && !loading)
        {
            auto item = current ();
            item["debug"] = debug->save ();
            active->setData (0, Qt::UserRole, item);
            dirty = true;
            syncState ();
        }
    };
}

bool
LoaderWindow::debugging () const
{
    return debug && debug->busy ();
}

void
LoaderWindow::selectDevice ()
{
    if (debugging ())
    {
        const QSignalBlocker guard (tree);
        tree->setCurrentItem (active);
        return;
    }
    auto* choice = tree->currentItem ();
    if (!choice || !choice->parent ())
    {
        syncState ();
        return;
    }
    if (active && choice != active && !memory->canDiscard ())
    {
        const QSignalBlocker guard (tree);
        tree->setCurrentItem (active);
        return;
    }
    active = choice;
    const auto item = current ();
    loading = true;
    const auto id = item["target"].toString ();
    const auto profile = byId (profiles["targets"].toArray (), id);
    target->setCurrentIndex (target->findData (id));
    target->setPlaceholderText (id);
    fpPort->setText (item["flashProPort"].toString ());
    fillProbes (item);
    fillTransports (item["transport"].toString ());
    speed->setValue (item["speed"].toInt (1000));
    const auto selected = item["engine"].toString ("auto");
    engine->setPlaceholderText (selected);
    engine->setCurrentIndex (engine->findData (selected));
    available->setVisible (profile.contains ("writableSize"));
    const int page = qMax (1, profile["pageSize"].toInt (128));
    available->setRange (0, profile["size"].toInt () / page);
    available->setValue (item["writableSize"].toInt (profile["writableSize"].toInt ()) / page);
    const auto start = profile["base"].toString ().toUInt (nullptr, 0);
    const int size = profile["size"].toInt ();
    sizeInfo->setText (size > 0 ? hexAddress (start) + " – " + hexAddress (quint64 (start) + size - 1) : "—");
    address->setText (item["address"].toString (profile["base"].toString ()));
    updateFile (item["file"].toString ());
    memory->configure (profile);
    configureDebug (profile);
    loading = false;
    syncState ();
}

void
LoaderWindow::updateDevice ()
{
    if (loading || !active)
    {
        return;
    }
    auto item = current ();
    const auto adapter = probe->currentData ().toJsonObject ();
    if (!adapter.isEmpty ())
    {
        if (item["probe"] != adapter["probe"])
        {
            const QSignalBlocker guard (fpPort);
            fpPort->clear ();
            item.remove ("flashProPort");
        }
        if (!fpPort->isHidden ())
        {
            item["flashProPort"] = fpPort->text ().trimmed ();
        }
        item["probe"] = adapter["probe"];
        item["serial"] = adapter["serial"];
        item["path"] = adapter["serial"].toString ().isEmpty () ? adapter["path"] : QJsonValue (QJsonValue::Undefined);
    }
    if (bus->currentIndex () >= 0)
    {
        item["transport"] = bus->currentData ().toString ();
    }
    if (engine->currentIndex () >= 0)
    {
        item["engine"] = engine->currentData ().toString ();
    }
    item["speed"] = speed->value ();
    item["address"] = address->text ().trimmed ();
    if (!available->isHidden ())
    {
        item["writableSize"] = available->value () * byId (profiles["targets"].toArray (), item["target"].toString ())["pageSize"].toInt (128);
    }
    states.remove (item["id"].toString ());
    active->setData (0, Qt::UserRole, item);
    dirty = true;
    syncState ();
}

void
LoaderWindow::updateFile (const QString& path)
{
    const QFileInfo file (path);
    const QString suffix = file.suffix ().toLower ();
    const bool present = !path.isEmpty () && file.isFile ();
    fileLabel->setText (path.isEmpty () ? txt ("Перетащите сюда файл прошивки", "Drop a firmware file here") : file.fileName ());
    fileInfo->setText (path.isEmpty () ? "BIN   /   Intel HEX"
                       : !present
                           ? txt ("Файл не найден", "File not found")
                           : suffix.toUpper () + "     ·     " + amount (file.size ()) + "     ·     " + QDir::toNativeSeparators (file.absolutePath ()));
    fileLabel->setToolTip (path);
    fileInfo->setToolTip (path);
    address->setEnabled (suffix != "hex");
    address->setToolTip (suffix == "hex" ? txt ("Адреса берутся из HEX", "Addresses come from HEX") : txt ("Начало записи", "Write start"));
    if (!loading && active)
    {
        auto item = current ();
        item["file"] = path;
        active->setData (0, Qt::UserRole, item);
        updateDevice ();
    }
}

void
LoaderWindow::fillProbes (const QJsonObject& item)
{
    QSignalBlocker guard (probe);
    probe->clear ();
    const QString id = item["probe"].toString ();
    const QString serial = item["serial"].toString ();
    const QString path = item["path"].toString ();
    const auto allowed = byId (profiles["targets"].toArray (), item["target"].toString ())["probes"].toArray ();
    int index = -1;
    for (const auto& entry : profiles["probes"].toArray ())
    {
        const auto row = entry.toObject ();
        const auto key = row["id"].toString ();
        if (!allowed.contains (key))
        {
            continue;
        }
        const QString name = row["name"].toString ();
        probe->addItem (name + txt ("   ·   Авто", "   ·   Auto"), QJsonObject {{"probe", key}});
        if (key == id && path.isEmpty () && serial.isEmpty ())
        {
            index = probe->count () - 1;
        }
        for (const auto& instance : probes)
        {
            const auto part = instance.toObject ();
            if (part["probe"] != key)
            {
                continue;
            }
            const auto number = part["serial"].toString ();
            const auto port = part["path"].toString ();
            probe->addItem (name + "   ·   " + probeLabel (part), part);
            probe->setItemData (probe->count () - 1, port, Qt::ToolTipRole);
            if (key == id && ((!serial.isEmpty () && number == serial) || (!path.isEmpty () && path == port && number == serial)))
            {
                index = probe->count () - 1;
            }
        }
    }
    if (index < 0 && !id.isEmpty ())
    {
        probe->addItem (id + "   " + (serial.isEmpty () ? path.right (20) : serial) + txt ("   ·   Недоступен", "   ·   Unavailable"),
                        QJsonObject {{"probe", id}, {"path", path}, {"serial", serial}});
        index = probe->count () - 1;
    }
    probe->setCurrentIndex (index);
}

void
LoaderWindow::fillTransports (const QString& previous)
{
    QSignalBlocker guard (bus);
    bus->clear ();
    const auto profile = byId (profiles["targets"].toArray (), target->currentData ().toString ());
    const auto adapter = byId (profiles["probes"].toArray (), probe->currentData ().toJsonObject ()["probe"].toString ());
    fpPort->setVisible (adapter["flashPro"].toBool ());
    for (const auto& value : adapter["transports"].toArray ())
    {
        if (value == "jtag" || !profile["microsemi"].toBool ())
        {
            bus->addItem (value.toString ().toUpper (), value.toString ());
        }
    }
    bus->setCurrentIndex (qMax (0, bus->findData (previous)));
    const QJsonObject request {{"target", profile["id"]}, {"probe", adapter["id"]}, {"transport", bus->currentData ().toString ()},
                               {"action", "check"},       {"dryRun", true},         {"ru", ru}};
    const auto plan = runJob (request, {}, std::atomic_bool {false});
    QString automatic = txt ("Авто · нет сборки", "Auto · unavailable");
    for (const auto& entry : profiles["engines"].toArray ())
    {
        const auto row = entry.toObject ();
        if (plan["ok"].toBool () && row["exe"] == plan["exe"])
        {
            automatic = txt ("Авто · ", "Auto · ") + row["name"].toString ();
            break;
        }
    }
    engine->setItemText (0, automatic);
    engine->setItemData (0, plan["ok"].toBool () ? plan["exe"].toString () : plan["message"].toString (), Qt::ToolTipRole);
}

void
LoaderWindow::updateProbes ()
{
    const auto result = testMode ? QJsonArray () : discoverProbes (profiles["probes"].toArray ());
    if (probe->view ()->isVisible () || (ports->count () > 0 && result == probes))
    {
        return;
    }
    probes = result;
    ports->clear ();
    usbCount->setText (txt ("ПРОГРАММАТОРЫ", "PROBES") + "   " + QString::number (result.size ()));
    if (probes.isEmpty ())
    {
        auto* empty = new QListWidgetItem (glyph ("usb"), txt ("Нет подключений", "No probes connected"), ports);
        empty->setFlags (Qt::NoItemFlags);
    }
    for (const auto& row : probes)
    {
        const auto device = row.toObject ();
        auto* item = new QListWidgetItem (glyph ("usb", night ? "#55d7c6" : "#007567"), device["name"].toString () + "\n" + probeLabel (device), ports);
        item->setData (Qt::UserRole, device);
        item->setToolTip (device["path"].toString ());
    }
    if (active)
    {
        fillProbes (current ());
    }
    syncState ();
}

void
LoaderWindow::debugView ()
{
    const bool page = tabs->currentIndex () == 2;
    const bool focus = page && focusDebug->isChecked ();
    focusDebug->setVisible (page);
    focusDebug->setText (focus ? txt ("Свернуть", "Collapse") : txt ("Развернуть", "Expand"));
    focusDebug->setIcon (glyph (focus ? "collapse" : "expand"));
    controls->setVisible (!focus);
    navigation->setVisible (!focus);
    scan->setVisible (!focus && !debugging ());
    const auto item = current ();
    const auto adapter = byId (profiles["probes"].toArray (), item["probe"].toString ());
    status->setText (focus ? item["target"].toString () + "   ·   " + adapter["name"].toString () + "   ·   " + item["transport"].toString ().toUpper () +
                                 "   " + QString::number (item["speed"].toInt ()) + txt (" кГц", " kHz")
                           : status->toolTip ());
}

void
LoaderWindow::syncState ()
{
    const auto item = current ();
    const QString id = item["id"].toString ();
    const bool pending = !tasks.isEmpty () || !batch.isEmpty ();
    const bool busy = tasks.contains (id) || !batch.isEmpty ();
    const bool enabled = active && !busy;
    const QString project = projectPath.isEmpty () ? txt ("Новый проект", "New project") : QFileInfo (projectPath).completeBaseName ();
    projectName->setText (project + (dirty ? "  *" : ""));
    projectName->setToolTip (projectPath);
    setWindowTitle (projectName->text () + " — Firmware Loader");
    title->setText (active ? item["name"].toString () : txt ("Добавьте устройство", "Add a device"));
    title->setToolTip (title->text ());
    const bool attached = debugging ();
    controls->setEnabled (enabled && !attached);
    navigation->setEnabled (!attached);
    tabs->setEnabled (enabled);
    tabs->setTabEnabled (0, !attached);
    tabs->setTabEnabled (1, !attached);
    tabs->setTabEnabled (2, !pending && active);
    scan->setEnabled (enabled && !attached);
    actions->setEnabled (!pending);
    for (auto* control : actions->findChildren<QPushButton*> ())
    {
        control->setEnabled (!attached || control->property ("duringDebug").toBool ());
    }
    cancel->setVisible (pending);
    progress->setRange (0, tasks.isEmpty () ? 1 : 0);
    if (tasks.isEmpty ())
    {
        progress->setValue (0);
    }
    const auto targetRow = byId (profiles["targets"].toArray (), item["target"].toString ());
    const bool ready = QFileInfo (item["file"].toString ()).isFile ();
    flash->setEnabled (ready);
    series->setEnabled (ready && !pending && targetRow.contains ("uidAddress"));
    series->setToolTip (txt ("Серия требует образ и поддержку UID", "Production requires an image and UID support"));
    const QString fallback = probes.isEmpty () ? txt ("Нет подключённых программаторов", "No probes connected")
                                               : txt ("Связь не проверена", "Connection not checked");
    const auto state =
        busy ? (!batch.isEmpty () ? txt ("Серия · прошито ", "Production · flashed ") + QString::number (flashed.size ()) : txt ("Выполняется…", "Running…"))
             : states.value (id, fallback);
    status->setText (attached ? txt ("Сеанс отладки", "Debug session") : state);
    status->setToolTip (status->text ());
    debugView ();
    if (active)
    {
        active->setIcon (0, glyph (busy ? "cycle" : "chip", night ? "#52d8bf" : "#007567"));
        active->setToolTip (0, item["target"].toString () + "  ·  " + item["probe"].toString () + "\n" + state);
    }
}
