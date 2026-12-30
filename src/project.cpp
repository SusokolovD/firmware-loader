/*!
 * \file project.cpp
 * \brief Дерево модулей, редактирование и сохранение проектов Firmware Loader.
 * \version 0.9.0
 * \date 2026-12-29
 */
#include "window.h"
#include "memorypane.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QInputDialog>
#include <QJsonDocument>
#include <QMessageBox>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QUuid>

using namespace UiKit;

/*!
 * \brief Формирует ключ для сравнения имён и идентификаторов.
 * \param text Имя узла или идентификатор устройства.
 * \return Единое представление без учёта регистра.
 */
static QString
lookupName (const QString& text)
{
    return text.trimmed ().normalized (QString::NormalizationForm_C).toCaseFolded ();
}

/*!
 * \brief Подбирает свободное имя, не меняя существующие записи.
 * \param base Предложенное имя или основа имени.
 * \param used Занятые имена и идентификаторы.
 * \param numbered Требуется ли номер с первой записи.
 * \return Незанятое имя.
 */
static QString
freeName (const QString& base, const QSet<QString>& used, bool numbered = true)
{
    if (!numbered && !used.contains (lookupName (base)))
    {
        return base;
    }
    for (int i = numbered ? 1 : 2;; ++i)
    {
        const QString candidate = base + " " + QString::number (i);
        if (!used.contains (lookupName (candidate)))
        {
            return candidate;
        }
    }
}

/*!
 * \brief Проверяет структуру проекта до замены текущего документа.
 * \param project Исходный документ с массивами модулей и устройств.
 * \return Локализованное описание ошибки или пустая строка.
 */
static QString
validateProject (const QJsonObject& project)
{
    if (!project["devices"].isArray () || (project.contains ("groups") && !project["groups"].isArray ()))
    {
        return txt ("Ожидается массив devices и необязательный массив groups.", "Expected a devices array and an optional groups array.");
    }
    QHash<QString, QString> groups;
    for (const auto& value : project["groups"].toArray ())
    {
        const QString group = value.toString ();
        const QString key = lookupName (group);
        if (key.isEmpty () || groups.contains (key))
        {
            return txt ("Пустое или повторяющееся имя модуля.", "Empty or duplicate module name.");
        }
        groups.insert (key, group);
    }
    QSet<QString> keys;
    int number = 0;
    for (const auto& value : project["devices"].toArray ())
    {
        ++number;
        const QJsonObject item = value.toObject ();
        const QString prefix = txt ("Устройство ", "Device ") + QString::number (number) + " — ";
        if (item.isEmpty () || item["target"].toString ().trimmed ().isEmpty () || item["probe"].toString ().trimmed ().isEmpty ())
        {
            return prefix + txt ("укажите target и probe.", "set target and probe.");
        }
        for (const auto& field : {"id", "name", "group", "serial", "path", "file", "transport", "engine", "address", "flashProPort"})
        {
            if (item.contains (field) && !item[field].isString ())
            {
                return prefix + txt ("ожидается строка в поле ", "expected a string in ") + field;
            }
        }
        const int speed = item["speed"].toInt (-1);
        if ((item.contains ("speed") && (speed < 1 || speed > 50000)) || (item.contains ("writableSize") && item["writableSize"].toInt (-1) < 0))
        {
            return prefix + txt ("некорректная частота или размер eNVM.", "invalid clock or eNVM size.");
        }
        const auto group = item["group"].toString ();
        const auto key = lookupName (group);
        if (!group.isEmpty () && (key.isEmpty () || groups.value (key, group) != group))
        {
            return prefix + txt ("неоднозначное имя модуля.", "ambiguous module name.");
        }
        groups.insert (key, group);
        /* Консольная утилита ищет по обоим полям. Имя одной платы не должно совпадать с ID другой. */
        const auto id = lookupName (item["id"].toString ());
        const auto name = lookupName (item["name"].toString ());
        if ((!id.isEmpty () && keys.contains (id)) || (!name.isEmpty () && keys.contains (name)))
        {
            return prefix + txt ("имя или ID уже используется.", "name or ID already in use.");
        }
        keys.insert (id);
        keys.insert (name);
    }
    return {};
}

/*!
 * \brief Создаёт узел модуля с возможностью добавлять устройства.
 * \param tree Дерево текущего проекта.
 * \param name Имя модуля.
 * \return Созданный узел верхнего уровня.
 */
static QTreeWidgetItem*
makeGroup (QTreeWidget* tree, const QString& name)
{
    auto* group = new QTreeWidgetItem (tree, {name});
    group->setIcon (0, glyph ("folder"));
    group->setExpanded (true);
    return group;
}

/*!
 * \brief Создаёт профиль и заполняет только отсутствующие параметры подключения.
 * \param group Родительский модуль.
 * \param data Параметры из документа или обнаруженного устройства.
 * \param catalog Каталог поддерживаемых микроконтроллеров.
 * \param used Зарезервированные имена и идентификаторы.
 * \return Добавленный узел устройства.
 */
static QTreeWidgetItem*
makeDevice (QTreeWidgetItem* group, QJsonObject data, const QJsonObject& catalog, QSet<QString>& used)
{
    if (lookupName (data["name"].toString ()).isEmpty ())
    {
        data["name"] = freeName (txt ("Устройство", "Device"), used);
    }
    used.insert (lookupName (data["name"].toString ()));
    if (lookupName (data["id"].toString ()).isEmpty ())
    {
        QString id;
        do
        {
            id = QUuid::createUuid ().toString (QUuid::WithoutBraces);
        } while (used.contains (lookupName (id)));
        data["id"] = id;
    }
    used.insert (lookupName (data["id"].toString ()));
    const QString targetId = data["target"].toString ("STM32F405RG");
    const auto target = byId (catalog["targets"].toArray (), targetId);
    const QString probeId = data["probe"].toString ("jlink");
    const bool jtag = target["microsemi"].toBool () || probeId == "tiny-h" || probeId.startsWith ("flashpro");
    data["group"] = group->text (0);
    data["target"] = targetId;
    data["probe"] = probeId;
    data["speed"] = data["speed"].toInt (1000);
    data["engine"] = data["engine"].toString ("auto");
    data["transport"] = data["transport"].toString (jtag ? "jtag" : "swd");
    data["address"] = data["address"].toString (target["base"].toString ("0x08000000"));
    auto* item = new QTreeWidgetItem (group, {data["name"].toString ()});
    item->setData (0, Qt::UserRole, data);
    item->setIcon (0, glyph ("chip"));
    return item;
}

void
LoaderWindow::restore (QJsonObject project, const QString& id)
{
    const QSignalBlocker block (tree);
    active = nullptr;
    tree->clear ();
    if (id.isEmpty ())
    {
        states.clear ();
    }
    dirty = false;
    const auto groups = project.take ("groups").toArray ();
    auto devices = project.take ("devices").toArray ();
    document = project;
    QHash<QString, QTreeWidgetItem*> modules;
    for (const auto& entry : groups)
    {
        const QString name = entry.toString ();
        modules.insert (name, makeGroup (tree, name));
    }
    QString fallback = groups.isEmpty () ? QString () : groups.first ().toString ();
    if (devices.isEmpty ())
    {
        devices.append (QJsonObject {});
    }
    QSet<QString> used;
    for (const auto& entry : std::as_const (devices))
    {
        const auto device = entry.toObject ();
        if (fallback.isEmpty ())
        {
            fallback = device["group"].toString ();
        }
        used.insert (lookupName (device["name"].toString ()));
        used.insert (lookupName (device["id"].toString ()));
    }
    if (fallback.isEmpty ())
    {
        fallback = txt ("Модуль 1", "Module 1");
    }
    QTreeWidgetItem* selection = nullptr;
    for (const auto& entry : std::as_const (devices))
    {
        auto data = entry.toObject ();
        const QString group = data["group"].toString ().isEmpty () ? fallback : data["group"].toString ();
        if (!modules.contains (group))
        {
            modules.insert (group, makeGroup (tree, group));
        }
        const QString path = data.value ("file").toString ();
        if (!path.isEmpty ())
        {
            data["file"] = QDir::cleanPath (QFileInfo (projectPath).absoluteDir ().absoluteFilePath (path));
        }
        auto debugSettings = data["debug"].toObject ();
        auto elf = debugSettings["elf"].toObject ();
        const auto symbols = elf["path"].toString ();
        if (!symbols.isEmpty ())
        {
            elf["path"] = QDir::cleanPath (QFileInfo (projectPath).absoluteDir ().absoluteFilePath (symbols));
            debugSettings["elf"] = elf;
            data["debug"] = debugSettings;
        }
        auto* child = makeDevice (modules.value (group), data, profiles, used);
        if (!selection || (!id.isEmpty () && data["id"] == id))
        {
            selection = child;
        }
    }
    tree->setCurrentItem (selection);
    selectDevice ();
    syncState ();
}

QJsonObject
LoaderWindow::snapshot () const
{
    auto project = document;
    QJsonArray groups;
    QJsonArray devices;
    for (int i = 0; i < tree->topLevelItemCount (); ++i)
    {
        auto* module = tree->topLevelItem (i);
        groups.append (module->text (0));
        for (int j = 0; j < module->childCount (); ++j)
        {
            auto* item = module->child (j);
            auto data = item->data (0, Qt::UserRole).toJsonObject ();
            data["name"] = item->text (0);
            data["group"] = module->text (0);
            devices.append (data);
        }
    }
    project["groups"] = groups;
    project["devices"] = devices;
    return project;
}

/*!
 * \brief Собирает занятые имена для ввода и переименования.
 * \param tree Дерево модулей.
 * \param modules Проверять имена модулей вместо устройств.
 * \param except Узел, у которого разрешается сохранить прежнее имя.
 * \return Множество имён и идентификаторов других узлов.
 */
static QSet<QString>
occupied (const QTreeWidget* tree, bool modules, const QTreeWidgetItem* except = nullptr)
{
    QSet<QString> used;
    for (int i = 0; i < tree->topLevelItemCount (); ++i)
    {
        auto* group = tree->topLevelItem (i);
        if (modules)
        {
            if (group != except)
            {
                used.insert (lookupName (group->text (0)));
            }
            continue;
        }
        for (int j = 0; j < group->childCount (); ++j)
        {
            auto* device = group->child (j);
            if (device != except)
            {
                used.insert (lookupName (device->text (0)));
                used.insert (lookupName (device->data (0, Qt::UserRole).toJsonObject ()["id"].toString ()));
            }
        }
    }
    return used;
}

/*!
 * \brief Запрашивает непустое уникальное имя.
 * \param parent Окно редактора проекта.
 * \param module Вводится имя модуля или устройства.
 * \param suggestion Предложенное имя.
 * \param used Занятые имена.
 * \return Принятое имя либо пустая строка после отмены.
 */
static QString
askName (QWidget* parent, bool module, QString suggestion, const QSet<QString>& used)
{
    const auto caption = module ? txt ("Название модуля", "Module name") : txt ("Название устройства", "Device name");
    while (true)
    {
        bool accepted = false;
        suggestion = QInputDialog::getText (parent, "Firmware Loader", caption, QLineEdit::Normal, suggestion, &accepted).trimmed ();
        if (!accepted)
        {
            return {};
        }
        if (!suggestion.isEmpty () && !used.contains (lookupName (suggestion)))
        {
            return suggestion;
        }
        QMessageBox::warning (parent, "Firmware Loader", txt ("Укажите свободное непустое имя.", "Enter a unique non-empty name."));
    }
}

void
LoaderWindow::addDevice (QJsonObject data)
{
    if (!tasks.isEmpty () || !batch.isEmpty () || debugging ())
    {
        return;
    }
    auto used = occupied (tree, false);
    const QString suggestion = freeName (txt ("Устройство", "Device"), used);
    if (data.isEmpty ())
    {
        const auto name = askName (this, false, suggestion, used);
        if (name.isEmpty ())
        {
            return;
        }
        data["name"] = name;
    }
    else
    {
        const auto name = data["name"].toString ().trimmed ();
        data["name"] = name.isEmpty () ? suggestion : freeName (name, used, false);
        if (used.contains (lookupName (data["id"].toString ())))
        {
            data.remove ("id");
        }
    }
    auto* group = tree->currentItem ();
    if (group && group->parent ())
    {
        group = group->parent ();
    }
    if (!group)
    {
        group = tree->topLevelItemCount () ? tree->topLevelItem (0) : makeGroup (tree, txt ("Модуль 1", "Module 1"));
    }
    auto* item = makeDevice (group, data, profiles, used);
    group->setExpanded (true);
    dirty = true;
    tree->setCurrentItem (item);
    syncState ();
}

void
LoaderWindow::manage (const QString& action)
{
    if (!tasks.isEmpty () || !batch.isEmpty () || debugging ())
    {
        return;
    }
    auto* item = tree->currentItem ();
    if (action == "add")
    {
        addDevice ();
        return;
    }
    if (action == "folder")
    {
        const auto used = occupied (tree, true);
        const auto name = askName (this, true, freeName (txt ("Модуль", "Module"), used), used);
        if (!name.isEmpty ())
        {
            dirty = true;
            tree->setCurrentItem (makeGroup (tree, name));
            syncState ();
        }
        return;
    }
    if (!item)
    {
        return;
    }
    auto* group = item->parent ();
    if (action == "copy" && group)
    {
        auto data = item->data (0, Qt::UserRole).toJsonObject ();
        data.remove ("id");
        data["name"] = item->text (0) + txt (" — копия", " — copy");
        addDevice (data);
        return;
    }
    if (action == "rename")
    {
        const auto name = askName (this, !group, item->text (0), occupied (tree, !group, item));
        if (name.isEmpty () || name == item->text (0))
        {
            return;
        }
        item->setText (0, name);
        if (group)
        {
            auto data = item->data (0, Qt::UserRole).toJsonObject ();
            data["name"] = name;
            item->setData (0, Qt::UserRole, data);
            if (item == active)
            {
                title->setText (name);
            }
        }
        else
        {
            for (int i = 0; i < item->childCount (); ++i)
            {
                auto* child = item->child (i);
                auto data = child->data (0, Qt::UserRole).toJsonObject ();
                data["group"] = name;
                child->setData (0, Qt::UserRole, data);
            }
        }
    }
    else if (action.startsWith ("move") && group)
    {
        bool ok = false;
        const int index = action.mid (4).toInt (&ok);
        auto* destination = ok && index >= 0 && index < tree->topLevelItemCount () ? tree->topLevelItem (index) : nullptr;
        if (!destination || destination == group)
        {
            return;
        }
        const QSignalBlocker block (tree);
        destination->addChild (group->takeChild (group->indexOfChild (item)));
        auto data = item->data (0, Qt::UserRole).toJsonObject ();
        data["group"] = destination->text (0);
        item->setData (0, Qt::UserRole, data);
        destination->setExpanded (true);
        tree->setCurrentItem (item);
    }
    else if (action == "remove")
    {
        if ((item == active || (active && item == active->parent ())) && !memory->canDiscard ())
        {
            return;
        }
        const int removed = group ? 1 : item->childCount ();
        const bool last = snapshot ()["devices"].toArray ().size () == removed;
        QString question =
            group ? txt ("Удалить устройство «%1» из проекта?", "Remove device “%1” from this project?").arg (item->text (0))
                  : txt ("Удалить модуль «%1» вместе с устройствами (%2)?", "Remove module “%1” and its devices (%2)?").arg (item->text (0)).arg (removed);
        if (last)
        {
            question += txt ("\nБудет создано новое устройство с исходными настройками.", "\nA new device with default settings will be created.");
        }
        if (QMessageBox::question (this, "Firmware Loader", question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        {
            return;
        }
        const QSignalBlocker block (tree);
        if (item == active || (active && item == active->parent ()))
        {
            active = nullptr;
        }
        for (int i = 0; i < removed; ++i)
        {
            auto* child = group ? item : item->child (i);
            states.remove (child->data (0, Qt::UserRole).toJsonObject ()["id"].toString ());
        }
        delete item;
        if (last)
        {
            restore (snapshot ());
        }
        else if (!active)
        {
            for (int i = 0; i < tree->topLevelItemCount (); ++i)
            {
                if (auto* next = tree->topLevelItem (i)->child (0))
                {
                    tree->setCurrentItem (next);
                    selectDevice ();
                    break;
                }
            }
        }
        else
        {
            tree->setCurrentItem (active);
        }
    }
    else
    {
        return;
    }
    dirty = true;
    syncState ();
}

bool
LoaderWindow::saveProject (bool choose)
{
    if (!tasks.isEmpty () || !batch.isEmpty ())
    {
        return false;
    }
    auto project = snapshot ();
    const auto error = validateProject (project);
    if (!error.isEmpty ())
    {
        QMessageBox::warning (this, "Firmware Loader", error);
        return false;
    }
    QString path = projectPath;
    if (choose || path.isEmpty ())
    {
        QFileDialog dialog (this, txt ("Сохранить проект", "Save project"), QFileInfo (path).absolutePath (), "Firmware Loader (*.json)");
        dialog.setAcceptMode (QFileDialog::AcceptSave);
        dialog.setDefaultSuffix ("json");
        dialog.selectFile (path.isEmpty () ? "project.json" : QFileInfo (path).fileName ());
        if (!dialog.exec () || dialog.selectedFiles ().isEmpty ())
        {
            return false;
        }
        path = dialog.selectedFiles ().first ();
    }
    else if (QFileInfo::exists (path))
    {
        /* Не затираем изменения внешнего редактора без явного согласия. */
        QFile existing (path);
        if (!existing.open (QIODevice::ReadOnly))
        {
            QMessageBox::warning (this, "Firmware Loader", existing.errorString ());
            return false;
        }
        const auto revision = QCryptographicHash::hash (existing.readAll (), QCryptographicHash::Sha256);
        if (revision != property ("projectRevision").toByteArray () &&
            QMessageBox::question (
                this, "Firmware Loader",
                txt ("Файл проекта изменён другой программой. Перезаписать его?", "Another application changed the project file. Overwrite it?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        {
            return false;
        }
    }
    const QFileInfo output (path);
    const auto folder = output.absoluteDir ();
    auto devices = project.value ("devices").toArray ();
    for (int i = 0; i < devices.size (); ++i)
    {
        auto item = devices.at (i).toObject ();
        const auto image = item.value ("file").toString ();
        if (!image.isEmpty ())
        {
            if (QFileInfo (image) == output)
            {
                QMessageBox::warning (this, "Firmware Loader",
                                      txt ("Выбран файл прошивки. Выберите другой путь.", "Choose a path different from the firmware."));
                return false;
            }
            item["file"] = folder.relativeFilePath (image);
        }
        auto debugSettings = item["debug"].toObject ();
        auto elf = debugSettings["elf"].toObject ();
        const auto symbols = elf["path"].toString ();
        if (!symbols.isEmpty ())
        {
            if (QFileInfo (symbols) == output)
            {
                QMessageBox::warning (this, "ELF", txt ("Выберите другой путь для проекта.", "Choose a different project path."));
                return false;
            }
            elf["path"] = folder.relativeFilePath (symbols);
            debugSettings["elf"] = elf;
            item["debug"] = debugSettings;
        }
        devices.replace (i, item);
    }
    project["devices"] = devices;
    const auto bytes = QJsonDocument (project).toJson (QJsonDocument::Indented);
    QSaveFile file (path);
    if (!file.open (QIODevice::WriteOnly) || file.write (bytes) != bytes.size () || !file.commit ())
    {
        QMessageBox::warning (this, "Firmware Loader", path + "\n" + file.errorString ());
        return false;
    }
    setProperty ("projectRevision", QCryptographicHash::hash (bytes, QCryptographicHash::Sha256));
    projectPath = output.absoluteFilePath ();
    dirty = false;
    syncState ();
    record (txt ("Проект сохранён — ", "Project saved — ") + projectPath);
    return true;
}

void
LoaderWindow::openProject (QString path)
{
    if (!tasks.isEmpty () || !batch.isEmpty () || debugging ())
    {
        return;
    }
    if (path.isEmpty ())
    {
        path = QFileDialog::getOpenFileName (this, txt ("Открыть проект", "Open project"), projectPath, "Firmware Loader (*.json)");
    }
    if (path.isEmpty () || !leave ())
    {
        return;
    }
    QFile file (path);
    const bool opened = file.open (QIODevice::ReadOnly);
    const auto bytes = opened ? file.readAll () : QByteArray ();
    QJsonParseError parse;
    const auto json = QJsonDocument::fromJson (bytes, &parse);
    QString error;
    if (!opened || file.error () != QFileDevice::NoError)
    {
        error = file.errorString ();
    }
    else if (parse.error != QJsonParseError::NoError)
    {
        error = txt ("Ошибка JSON, байт ", "JSON error at byte ") + QString::number (parse.offset) + " — " + parse.errorString ();
    }
    else
    {
        error = validateProject (json.object ());
    }
    if (!error.isEmpty ())
    {
        record (error);
        if (!testMode)
        {
            QMessageBox::warning (this, "Firmware Loader", path + "\n" + error);
        }
        return;
    }
    setProperty ("projectRevision", QCryptographicHash::hash (bytes, QCryptographicHash::Sha256));
    projectPath = QFileInfo (file).absoluteFilePath ();
    restore (json.object ());
    record (txt ("Проект открыт — ", "Project opened — ") + projectPath);
}

bool
LoaderWindow::leave ()
{
    if (debugging () || !memory->canDiscard ())
    {
        return false;
    }
    if (!tasks.isEmpty () || !batch.isEmpty ())
    {
        return false;
    }
    if (!dirty)
    {
        return true;
    }
    const auto choice = QMessageBox::question (this, "Firmware Loader", txt ("Сохранить изменения проекта?", "Save project changes?"),
                                               QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return choice == QMessageBox::Discard || (choice == QMessageBox::Save && saveProject ());
}
