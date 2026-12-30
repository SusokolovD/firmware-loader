/*!
 * \file settings.cpp
 * \brief Просмотр встроенных профилей и редактирование пользовательского каталога.
 * \version 0.10.0
 * \date 2026-12-30
 */

#include "settings.h"
#include "core.h"
#include "desk.h"
#include "mapeditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

/*!
 * \brief Создаёт кнопку в строке действий.
 * \param row Контейнер кнопок.
 * \param text Видимое название.
 * \return Созданная кнопка.
 */
static QPushButton*
button (QHBoxLayout* row, const QString& text)
{
    auto* action = UiKit::button (text);
    row->addWidget (action);
    return action;
}

/*!
 * \brief Создаёт сохраняющую и отменяющую кнопки диалога.
 * \param dialog Окно редактора.
 * \param layout Корневой контейнер.
 * \param ru Выбор русского языка.
 * \return Кнопка подтверждения.
 */
static QPushButton*
footer (QDialog& dialog, QVBoxLayout* layout, bool ru)
{
    auto* row = new QHBoxLayout;
    layout->addLayout (row);
    row->addStretch ();
    QObject::connect (button (row, ru ? "Отмена" : "Cancel"), &QPushButton::clicked, &dialog, &QDialog::reject);
    auto* save = button (row, ru ? "Сохранить" : "Save");
    save->setObjectName ("primary");
    return save;
}

/*!
 * \brief Разрешает путь относительно каталога приложения или исходного дерева при разработке.
 * \param path Путь к исполняемому файлу или каталогу скриптов.
 * \return Абсолютный путь либо пустая строка при отсутствии настройки.
 */
static QString
enginePath (const QString& path)
{
    if (path.isEmpty ())
    {
        return {};
    }
    QDir root (QCoreApplication::applicationDirPath ());
    if (root.dirName () == "build-msvc" && QDir::isRelativePath (path) && !root.exists (path))
    {
        root.cdUp ();
    }
    return QDir::cleanPath (root.absoluteFilePath (path));
}

/*!
 * \brief Проверяет идентификаторы и ссылки на программаторы.
 * \param row Профиль микроконтроллера.
 * \param probes Идентификаторы программаторов с учётом изменений в окне.
 * \return Название ошибочного поля или пустая строка.
 */
static QString
targetError (const QJsonObject& row, const QSet<QString>& probes)
{
    if (row.contains ("chipId") && !QRegularExpression ("^0[xX][0-9a-fA-F]{1,3}$").match (row["chipId"].toString ()).hasMatch ())
    {
        return "chipId";
    }
    if (row["probes"].toArray ().isEmpty ())
    {
        return "probes";
    }
    for (const auto& id : row["probes"].toArray ())
    {
        if (!probes.contains (id.toString ()))
        {
            return "probes — " + id.toString ();
        }
    }
    if (row.contains ("uidAddress") && !QRegularExpression ("^0[xX][0-9a-fA-F]{1,8}$").match (row["uidAddress"].toString ()).hasMatch ())
    {
        return "uidAddress";
    }
    return {};
}

/*!
 * \brief Проверяет формат VID и PID, поддерживаемые интерфейсы и выбор экземпляра.
 * \param row Профиль программатора.
 * \return Название ошибочного поля или пустая строка.
 */
static QString
probeError (const QJsonObject& row)
{
    const QRegularExpression usb (R"(^[0-9A-Fa-f]{4}:(?:[0-9A-Fa-f]{4}|\*)$)");
    if (row["usb"].toArray ().isEmpty ())
    {
        return "usb";
    }
    for (const auto& pattern : row["usb"].toArray ())
    {
        if (!usb.match (pattern.toString ()).hasMatch ())
        {
            return "usb — VID:PID";
        }
    }
    if (row["transports"].toArray ().isEmpty ())
    {
        return "transports";
    }
    for (const auto& bus : row["transports"].toArray ())
    {
        if (bus != "jtag" && (bus != "swd" || row["flashPro"].toBool ()))
        {
            return "transports — swd / jtag";
        }
    }
    const QStringList selectors {"adapter serial", "jlink serial", "hla_serial", "ftdi_serial", "microsemi_flashpro port"};
    if (row.contains ("legacySelector") && !selectors.contains (row["legacySelector"].toString ()))
    {
        return "legacySelector";
    }
    return {};
}

/*!
 * \brief Проверяет пользовательский профиль перед записью общего файла.
 * \param key Раздел каталога.
 * \param row Поля профиля.
 * \param probes Идентификаторы программаторов.
 * \return Название ошибочного поля или пустая строка.
 */
static QString
entryError (const QString& key, const QJsonObject& row, const QSet<QString>& probes)
{
    if (!QRegularExpression ("^[a-zA-Z0-9][a-zA-Z0-9_.-]*$").match (row["id"].toString ()).hasMatch () || (key == "engines" && row["id"] == "auto"))
    {
        return "id — A-Z, a-z, 0-9, _, ., -";
    }
    if (row["name"].toString ().trimmed ().isEmpty ())
    {
        return "name";
    }
    for (const QString& flag : {"flashPro", "microsemi", "eraseSupported"})
    {
        if (row.contains (flag) && !row[flag].isBool ())
        {
            return flag;
        }
    }
    if (key == "engines")
    {
        const QFileInfo program (enginePath (row["exe"].toString ()));
        if (!program.isFile () || !program.isExecutable ())
        {
            return "OpenOCD";
        }
        if (!QFileInfo (enginePath (row["scripts"].toString ())).isDir ())
        {
            return "scripts";
        }
        if (!row["fpServer"].toString ().isEmpty () && !QFileInfo (enginePath (row["fpServer"].toString ())).isFile ())
        {
            return "fpServer";
        }
        return {};
    }
    const QString field = key == "probes" ? "interfaceCfg" : "targetCfg";
    const QString cfg = row[field].toString ();
    if (!cfg.endsWith (".cfg", Qt::CaseInsensitive) || QRegularExpression (R"([{}\\\x00-\x1f])").match (cfg).hasMatch () ||
        (QDir::isAbsolutePath (cfg) && !QFileInfo (cfg).isFile ()))
    {
        return field + " — *.cfg";
    }
    return key == "probes" ? probeError (row) : targetError (row, probes);
}

/*!
 * \brief Выбирает файл и сохраняет переносимый путь, когда он входит в каталог scripts.
 * \param parent Окно редактора.
 * \param title Заголовок диалога.
 * \param scripts Настроенные каталоги scripts.
 * \return Выбранный путь либо пустая строка при отмене.
 */
static QString
selectCfg (QWidget* parent, const QString& title, const QStringList& scripts)
{
    const auto path = QFileDialog::getOpenFileName (parent, title, scripts.value (0), "OpenOCD (*.cfg)");
    if (path.isEmpty ())
    {
        return {};
    }
    for (const auto& dir : scripts)
    {
        const auto relative = QDir (dir).relativeFilePath (path);
        if (!relative.startsWith ("../") && QDir::isRelativePath (relative))
        {
            return QDir::fromNativeSeparators (relative);
        }
    }
    return QDir::fromNativeSeparators (path);
}

QJsonObject
newTarget (QWidget* parent, const QSet<QString>& ids, const QJsonArray& probes, const QStringList& scripts, bool ru)
{
    QDialog dialog (parent);
    dialog.setWindowTitle (ru ? "Новый микроконтроллер" : "New microcontroller");
    dialog.resize (560, 452);
    auto* layout = new QVBoxLayout (&dialog);
    layout->setContentsMargins (22, 18, 22, 18);
    layout->setSpacing (10);
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy (QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout (form);
    auto* id = new QLineEdit;
    id->setObjectName ("newTargetId");
    id->setPlaceholderText (ru ? "Точная модель, например STM32F405VG" : "Exact part, e.g. STM32F405VG");
    form->addRow (ru ? "Модель / ID" : "Part / ID", id);
    auto* name = new QLineEdit;
    name->setPlaceholderText (ru ? "По умолчанию как у модели" : "Defaults to the part number");
    form->addRow (ru ? "Название" : "Name", name);
    auto* source = new QHBoxLayout;
    auto* cfg = new QComboBox;
    cfg->setObjectName ("newTargetCfg");
    cfg->setEditable (true);
    cfg->setInsertPolicy (QComboBox::NoInsert);
    cfg->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
    cfg->lineEdit ()->setPlaceholderText (ru ? "Поиск по имени файла…" : "Search by filename…");
    QStringList candidates;
    for (const auto& root : scripts)
    {
        const QDir folder (QDir (root).filePath ("target"));
        for (const auto& file : folder.entryList ({"*.cfg"}, QDir::Files))
        {
            candidates.append ("target/" + file);
        }
    }
    candidates.removeDuplicates ();
    candidates.sort (Qt::CaseInsensitive);
    cfg->addItems (candidates);
    cfg->setCurrentIndex (-1);
    cfg->completer ()->setCompletionMode (QCompleter::PopupCompletion);
    cfg->completer ()->setFilterMode (Qt::MatchContains);
    source->addWidget (cfg, 1);
    auto* browse = UiKit::button ({}, "open");
    browse->setToolTip (ru ? "Выбрать другой CFG…" : "Browse for another CFG…");
    source->addWidget (browse);
    form->addRow ("OpenOCD", source);
    QObject::connect (browse, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          const auto path = selectCfg (&dialog, "OpenOCD", scripts);
                          if (!path.isEmpty ())
                          {
                              cfg->setEditText (path);
                          }
                      });
    layout->addWidget (UiKit::label (ru ? "Подходящие программаторы" : "Compatible probes", "group"));
    auto* list = new QListWidget;
    layout->addWidget (list, 1);
    QSet<QString> available;
    for (const auto& item : probes)
    {
        const auto probe = item.toObject ();
        auto* entry = new QListWidgetItem (probe["name"].toString (), list);
        entry->setData (Qt::UserRole, probe["id"].toString ());
        entry->setCheckState (Qt::Unchecked);
        available.insert (probe["id"].toString ());
    }
    auto* hint =
        UiKit::label (ru ? "На следующем шаге можно получить карту из CFG или с платы." : "Next, import a memory map from the CFG or from the board.", "muted");
    hint->setWordWrap (true);
    layout->addWidget (hint);
    auto* next = footer (dialog, layout, ru);
    next->setText (ru ? "Карта памяти…" : "Memory map…");
    next->setDefault (true);
    QJsonObject result;
    QObject::connect (next, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          const auto model = id->text ().trimmed ();
                          const auto caption = name->text ().trimmed ();
                          QJsonArray selected;
                          for (int i = 0; i < list->count (); ++i)
                          {
                              if (list->item (i)->checkState () == Qt::Checked)
                              {
                                  selected.append (list->item (i)->data (Qt::UserRole).toString ());
                              }
                          }
                          const auto path = QDir::fromNativeSeparators (cfg->currentText ().trimmed ());
                          const QJsonObject draft {{"id", model}, {"name", caption.isEmpty () ? model : caption}, {"targetCfg", path}, {"probes", selected}};
                          const auto error = entryError ("targets", draft, available);
                          if (ids.contains (model))
                          {
                              hint->setText (ru ? "Этот ID уже занят." : "This ID is already in use.");
                              id->setFocus ();
                              return;
                          }
                          if (!error.isEmpty ())
                          {
                              hint->setText (error == "probes" ? (ru ? "Отметьте хотя бы один программатор." : "Select at least one probe.")
                                                               : (ru ? "Проверьте поле " : "Check field ") + error);
                              return;
                          }
                          const auto map = editMemoryMap (&dialog, draft, ru, scripts);
                          if (!map.isEmpty ())
                          {
                              result = withMemoryMap (draft, map);
                              dialog.accept ();
                          }
                      });
    return dialog.exec () == QDialog::Accepted ? result : QJsonObject ();
}

/*!
 * \brief Проверяет версию выбранного файла без загрузки конфигурации и обращения к плате.
 * \param parent Владелец окна результата.
 * \param path Полный путь к программе.
 * \param ru Выбор русского языка.
 */
static void
checkBuild (QWidget* parent, const QString& path, bool ru)
{
    if (!QFileInfo (path).isFile () || !QFileInfo (path).isExecutable ())
    {
        QMessageBox::warning (parent, "OpenOCD", ru ? "Укажите путь к OpenOCD." : "Select the OpenOCD executable.");
        return;
    }
    QMessageBox result (QMessageBox::Information, "OpenOCD", ru ? "Проверка версии…" : "Checking version…", QMessageBox::Close, parent);
    result.setTextFormat (Qt::PlainText);
    result.setInformativeText (QDir::toNativeSeparators (path));
    result.button (QMessageBox::Close)->setText (ru ? "Закрыть" : "Close");
    QProcess process;
    process.setProcessChannelMode (QProcess::MergedChannels);
    process.setWorkingDirectory (QFileInfo (path).absolutePath ());
    QObject::connect (&process, &QProcess::errorOccurred, &result, [&] { result.setText (process.errorString ()); });
    QObject::connect (&process, &QProcess::finished, &result,
                      [&] (int code, QProcess::ExitStatus status)
                      {
                          const QString output = QString::fromUtf8 (process.readAll ()).trimmed ();
                          const bool ok = status == QProcess::NormalExit && !code && !output.isEmpty ();
                          result.setText (ok ? output.section ('\n', 0, 0) : (ru ? "Версия не определена." : "Unable to determine version."));
                          result.setDetailedText (output);
                      });
    QTimer::singleShot (5000, &result,
                        [&]
                        {
                            if (process.state () != QProcess::NotRunning)
                            {
                                process.disconnect (&result);
                                process.kill ();
                                result.setText (ru ? "Превышено время ожидания." : "Operation timed out.");
                            }
                        });
    process.start (path, {"--version"});
    result.exec ();
    if (process.state () != QProcess::NotRunning)
    {
        process.kill ();
        process.waitForFinished (1000);
    }
}

/*!
 * \brief Открывает форму сборки или редактор профиля с выбором скрипта и программаторов.
 * \param parent Окно каталога.
 * \param key Имя раздела.
 * \param row Исходное описание.
 * \param ids Идентификаторы, уже занятые другими записями раздела.
 * \param probes Список доступных программаторов.
 * \param scripts Каталоги скриптов зарегистрированных сборок.
 * \param ru Выбор русского языка.
 * \return Новая запись или пустой объект при отказе.
 */
static QJsonObject
editEntry (QWidget* parent, const QString& key, QJsonObject row, const QSet<QString>& ids, const QSet<QString>& probes, const QStringList& scripts, bool ru)
{
    QDialog dialog (parent);
    auto* layout = new QVBoxLayout (&dialog);
    layout->setContentsMargins (20, 20, 20, 20);
    layout->setSpacing (14);
    const bool engine = key == "engines";
    dialog.setWindowTitle (engine ? "OpenOCD" : (ru ? "Профиль JSON" : "JSON profile"));
    dialog.resize (680, engine ? 380 : 550);
    QMap<QString, QLineEdit*> edits;
    QMap<QString, QCheckBox*> flags;
    auto* json = new QPlainTextEdit (&dialog);
    json->setVisible (!engine);
    if (engine)
    {
        auto* form = new QFormLayout;
        form->setSpacing (10);
        layout->addLayout (form);
        const QStringList fields {"id", "name", "exe", "scripts", "fpServer"};
        const QStringList titles {"ID", ru ? "Название" : "Name", "OpenOCD", ru ? "Скрипты" : "Scripts", "fpServer"};
        for (const auto& field : fields)
        {
            auto* line = new QLineEdit (row[field].toString ());
            edits.insert (field, line);
            auto* group = new QHBoxLayout;
            group->addWidget (line);
            form->addRow (titles.at (fields.indexOf (field)), group);
            if (field == "id" || field == "name")
            {
                continue;
            }
            if (field == "fpServer")
            {
                line->setPlaceholderText (ru ? "При необходимости" : "Optional");
            }
            QObject::connect (button (group, ru ? "Обзор…" : "Browse…"), &QPushButton::clicked, &dialog,
                              [&, field, line]
                              {
                                  const auto start = enginePath (line->text ());
                                  const auto path = field == "scripts" ? QFileDialog::getExistingDirectory (&dialog, field, start)
                                                                       : QFileDialog::getOpenFileName (&dialog, field, start);
                                  if (path.isEmpty ())
                                  {
                                      return;
                                  }
                                  line->setText (QDir::fromNativeSeparators (path));
                                  if (field == "exe" && edits["scripts"]->text ().isEmpty ())
                                  {
                                      const QDir bin = QFileInfo (path).absoluteDir ();
                                      for (const auto& relative : {"../share/openocd/scripts", "../openocd/scripts", "../scripts"})
                                      {
                                          if (QFileInfo (bin.filePath (relative)).isDir ())
                                          {
                                              edits["scripts"]->setText (QDir::cleanPath (bin.filePath (relative)));
                                              break;
                                          }
                                      }
                                  }
                              });
        }
        auto* options = new QHBoxLayout;
        layout->addLayout (options);
        for (const QString& flag : {"legacy", "microsemi", "hla"})
        {
            const auto title = flag == "legacy" ? "OpenOCD 0.10" : (flag == "microsemi" ? "Microsemi" : "ST-Link HLA");
            auto* check = new QCheckBox (title);
            check->setChecked (row[flag].toBool ());
            options->addWidget (check);
            flags.insert (flag, check);
        }
        auto* actions = new QHBoxLayout;
        layout->addLayout (actions);
        QObject::connect (button (actions, ru ? "Проверить версию" : "Check version"), &QPushButton::clicked, &dialog,
                          [&] { checkBuild (&dialog, enginePath (edits["exe"]->text ()), ru); });
        actions->addStretch ();
    }
    else
    {
        auto* actions = new QHBoxLayout;
        layout->addLayout (actions);
        const QString cfg = key == "targets" ? "targetCfg" : "interfaceCfg";
        json->setStyleSheet ("QPlainTextEdit {font-family: Consolas, 'DejaVu Sans Mono'; padding: 6px;}");
        json->setAccessibleName (ru ? "Профиль JSON" : "JSON profile");
        json->setPlainText (QString::fromUtf8 (QJsonDocument (row).toJson ()));
        layout->addWidget (json);
        QObject::connect (button (actions, ru ? "Выбрать .cfg…" : "Choose .cfg…"), &QPushButton::clicked, &dialog,
                          [&, cfg]
                          {
                              auto obj = QJsonDocument::fromJson (json->toPlainText ().toUtf8 ()).object ();
                              if (obj.isEmpty ())
                              {
                                  QMessageBox::warning (&dialog, "JSON", ru ? "Исправьте профиль JSON." : "Check the JSON profile.");
                                  return;
                              }
                              const auto path = selectCfg (&dialog, cfg, scripts);
                              if (path.isEmpty ())
                              {
                                  return;
                              }
                              obj[cfg] = path;
                              json->setPlainText (QString::fromUtf8 (QJsonDocument (obj).toJson ()));
                          });
        if (key == "targets")
        {
            auto* editMap = button (actions, ru ? "Карта памяти…" : "Memory map…");
            QObject::connect (button (actions, "SVD…"), &QPushButton::clicked, &dialog,
                              [&]
                              {
                                  auto obj = QJsonDocument::fromJson (json->toPlainText ().toUtf8 ()).object ();
                                  if (obj.isEmpty ())
                                  {
                                      QMessageBox::warning (&dialog, "JSON", ru ? "Исправьте профиль JSON." : "Check the JSON profile.");
                                      return;
                                  }
                                  const auto path = QFileDialog::getOpenFileName (&dialog, "CMSIS-SVD", obj["svd"].toString (), "CMSIS-SVD (*.svd *.xml)");
                                  if (!path.isEmpty ())
                                  {
                                      obj["svd"] = QDir::fromNativeSeparators (path);
                                      json->setPlainText (QString::fromUtf8 (QJsonDocument (obj).toJson ()));
                                  }
                              });
            editMap->setIcon (UiKit::glyph ("ram"));
            QObject::connect (editMap, &QPushButton::clicked, &dialog,
                              [&]
                              {
                                  const auto obj = QJsonDocument::fromJson (json->toPlainText ().toUtf8 ()).object ();
                                  if (obj.isEmpty ())
                                  {
                                      QMessageBox::warning (&dialog, "JSON", ru ? "Исправьте профиль JSON." : "Check the JSON profile.");
                                      return;
                                  }
                                  const auto map = editMemoryMap (&dialog, obj, ru, scripts);
                                  if (!map.isEmpty ())
                                  {
                                      json->setPlainText (QString::fromUtf8 (QJsonDocument (withMemoryMap (obj, map)).toJson ()));
                                  }
                              });
            auto* choose = button (actions, ru ? "Программаторы" : "Probes");
            auto* menu = new QMenu (choose);
            choose->setMenu (menu);
            QObject::connect (menu, &QMenu::aboutToShow, &dialog,
                              [&, menu]
                              {
                                  menu->clear ();
                                  const auto obj = QJsonDocument::fromJson (json->toPlainText ().toUtf8 ()).object ();
                                  auto available = probes.values ();
                                  available.sort ();
                                  for (const auto& id : available)
                                  {
                                      auto* action = menu->addAction (id);
                                      action->setCheckable (true);
                                      action->setChecked (obj["probes"].toArray ().contains (id));
                                      action->setEnabled (!obj.isEmpty ());
                                      QObject::connect (action, &QAction::triggered, &dialog,
                                                        [&, id, obj] (bool enabled)
                                                        {
                                                            auto copy = obj;
                                                            QJsonArray selected;
                                                            for (const auto& p : obj["probes"].toArray ())
                                                            {
                                                                if (p != id)
                                                                {
                                                                    selected.append (p);
                                                                }
                                                            }
                                                            if (enabled)
                                                            {
                                                                selected.append (id);
                                                            }
                                                            copy["probes"] = selected;
                                                            json->setPlainText (QString::fromUtf8 (QJsonDocument (copy).toJson ()));
                                                        });
                                  }
                              });
        }
        actions->addStretch ();
    }
    auto* save = footer (dialog, layout, ru);
    save->setText (ru ? "Применить" : "Apply");
    QObject::connect (
        save, &QPushButton::clicked, &dialog,
        [&]
        {
            if (engine)
            {
                for (const auto& field : edits.keys ())
                {
                    const auto value = edits[field]->text ().trimmed ();
                    row[field] = field == "id" || field == "name" ? value : QDir::fromNativeSeparators (value);
                }
                for (const auto& flag : flags.keys ())
                {
                    row[flag] = flags[flag]->isChecked ();
                }
            }
            else
            {
                QJsonParseError error;
                row = QJsonDocument::fromJson (json->toPlainText ().toUtf8 (), &error).object ();
                if (row.isEmpty ())
                {
                    QMessageBox::warning (&dialog, "JSON", error.error ? error.errorString () : (ru ? "Ожидается объект JSON." : "Expected a JSON object."));
                    return;
                }
            }
            const QString field = entryError (key, row, probes);
            if (!field.isEmpty () || ids.contains (row["id"].toString ()))
            {
                const QString text = field.isEmpty () ? (ru ? "Этот ID уже занят." : "ID already in use.") : (ru ? "Проверьте поле " : "Check field ") + field;
                QMessageBox::warning (&dialog, dialog.windowTitle (), text);
                return;
            }
            if (key == "targets")
            {
                const auto error = validateMemoryMap (row, ru);
                if (!error.isEmpty ())
                {
                    QMessageBox::warning (&dialog, dialog.windowTitle (), error);
                    return;
                }
            }
            dialog.accept ();
        });
    return dialog.exec () == QDialog::Accepted ? row : QJsonObject ();
}

bool
editSettings (QWidget* parent, bool ru)
{
    QDialog dialog (parent);
    dialog.setWindowTitle (ru ? "Сборки и профили" : "Builds and profiles");
    dialog.resize (880, 560);
    const QDir folder (QCoreApplication::applicationDirPath () + "/config");
    const QStringList keys {"engines", "probes", "targets"};
    const QString path = folder.filePath ("local.json");
    QJsonObject builtin;
    QJsonObject local;
    QByteArray original;
    for (const auto& file : {catalogPath (), path})
    {
        QFile in (file);
        if (file == path && !in.exists ())
        {
            continue;
        }
        const auto bytes = in.open (QIODevice::ReadOnly) ? in.readAll () : QByteArray ();
        const auto document = QJsonDocument::fromJson (bytes);
        const auto root = document.object ();
        bool valid = document.isObject () && (!root.contains ("maps") || root["maps"].isObject ());
        for (const auto& key : keys)
        {
            valid &= !root.contains (key) || root[key].isArray ();
        }
        if (!valid)
        {
            QMessageBox::warning (parent, dialog.windowTitle (), (ru ? "Ошибка чтения каталога " : "Cannot read catalog ") + file);
            return false;
        }
        if (file == path)
        {
            local = root;
            original = bytes;
        }
        else
        {
            builtin = root;
        }
    }

    auto* layout = new QVBoxLayout (&dialog);
    layout->setContentsMargins (20, 20, 20, 20);
    layout->setSpacing (12);
    auto* tabs = new QTabBar;
    tabs->setExpanding (false);
    tabs->addTab (UiKit::glyph ("settings"), "OpenOCD");
    tabs->addTab (UiKit::glyph ("usb"), ru ? "Программаторы" : "Probes");
    tabs->addTab (UiKit::glyph ("chip"), ru ? "Микроконтроллеры" : "Targets");
    auto* heading = new QHBoxLayout;
    heading->addWidget (tabs);
    heading->addStretch ();
    auto* about = button (heading, ru ? "О программе" : "About");
    about->setIcon (UiKit::glyph ("help"));
    QObject::connect (about, &QPushButton::clicked, &dialog,
                      [&dialog, ru]
                      {
                          const QString description = ru ? "Прошивка, работа с памятью и отладка микроконтроллеров Cortex-M через OpenOCD."
                                                         : "Flash, inspect memory and debug Cortex-M devices with OpenOCD.";
                          const QString author = ru ? "Автор" : "Author";
                          QMessageBox::about (&dialog, ru ? "О программе" : "About Firmware Loader",
                                              QStringLiteral ("<h3>Firmware Loader %1</h3><p>%2</p><p>%3 · <b>%4</b></p>")
                                                  .arg (FW_VERSION, description, author, FW_AUTHOR));
                      });
    layout->addLayout (heading);
    auto* panels = new QHBoxLayout;
    layout->addLayout (panels, 1);
    auto* list = new QListWidget;
    list->setAccessibleName (ru ? "Каталог профилей" : "Profile catalog");
    list->setStyleSheet ("QListWidget::item {padding: 8px;}"
                         "QListWidget::item:selected {background: #08786d; color: white;}");
    panels->addWidget (list, 1);
    auto* detail = new QVBoxLayout;
    panels->addLayout (detail, 2);
    auto* tools = new QHBoxLayout;
    detail->addLayout (tools);
    auto* summary = UiKit::label ({}, "group");
    summary->setWordWrap (true);
    tools->addWidget (summary, 1);
    auto* mapButton = button (tools, ru ? "Карта памяти…" : "Memory map…");
    mapButton->setIcon (UiKit::glyph ("ram"));
    auto* reset = button (tools, ru ? "Сбросить карту" : "Reset map");
    reset->setToolTip (ru ? "Вернуть заводскую карту памяти для выбранного МК." : "Restore the built-in memory map for this target.");
    auto* version = button (tools, ru ? "Проверить версию" : "Check version");
    auto* preview = new QPlainTextEdit;
    preview->setReadOnly (true);
    preview->setAccessibleName (ru ? "Содержимое профиля" : "Profile contents");
    preview->setStyleSheet ("QPlainTextEdit {font-family: Consolas, 'DejaVu Sans Mono'; padding: 6px;}");
    detail->addWidget (preview);
    auto* actions = new QHBoxLayout;
    layout->addLayout (actions);
    auto* emptyTarget = button (actions, ru ? "Новый МК" : "New MCU");
    emptyTarget->setIcon (UiKit::glyph ("chip"));
    emptyTarget->setToolTip (ru ? "Новый профиль без заранее заданной карты памяти." : "Create a profile without a predefined memory map.");
    auto* add = button (actions, ru ? "Добавить" : "Add");
    add->setIcon (UiKit::glyph ("add"));
    auto* importButton = button (actions, ru ? "Импорт JSON…" : "Import JSON…");
    importButton->setIcon (UiKit::glyph ("open"));
    auto* edit = button (actions, ru ? "Изменить" : "Edit");
    edit->setIcon (UiKit::glyph ("edit"));
    auto* remove = button (actions, ru ? "Удалить" : "Remove");
    remove->setObjectName ("danger");
    actions->addStretch ();
    auto* note = new QLabel;
    note->setObjectName ("muted");
    note->setWordWrap (true);
    layout->addWidget (note);
    auto* save = footer (dialog, layout, ru);
    save->setEnabled (false);
    const auto rows = [&] (const QString& name)
    {
        auto items = builtin.value (name).toArray ();
        for (const auto& entry : local.value (name).toArray ())
        {
            items.append (entry);
        }
        return items;
    };
    const auto ids = [&] (const QString& name)
    {
        QSet<QString> result;
        for (const auto& item : rows (name))
        {
            result.insert (item.toObject ()["id"].toString ());
        }
        return result;
    };
    const auto scriptDirs = [&]
    {
        QStringList paths;
        for (const auto& entry : rows ("engines"))
        {
            const auto dir = enginePath (entry.toObject ()["scripts"].toString ());
            if (QFileInfo (dir).isDir ())
            {
                paths.append (dir);
            }
        }
        return paths;
    };
    QString key;
    const auto selected = [&]
    {
        const auto obj = rows (key).at (list->currentRow ()).toObject ();
        const auto map = local.value ("maps").toObject ().value (obj["id"].toString ());
        return key == "targets" && map.isObject () ? withMemoryMap (obj, map.toObject ()) : obj;
    };
    const auto refresh = [&] (int index)
    {
        key = keys.at (tabs->currentIndex ());
        list->clear ();
        const auto items = rows (key);
        const int boundary = builtin.value (key).toArray ().size ();
        for (int i = 0; i < items.size (); ++i)
        {
            const auto obj = items.at (i).toObject ();
            const auto icon = i >= boundary ? "edit" : (key == "targets" ? "chip" : (key == "probes" ? "usb" : "settings"));
            auto* item = new QListWidgetItem (UiKit::glyph (icon), obj["name"].toString (obj["id"].toString ()), list);
            item->setToolTip (obj["id"].toString ());
            if (key == "targets" && local.value ("maps").toObject ().contains (obj["id"].toString ()))
            {
                item->setText (item->text () + (ru ? "  ·  карта" : "  ·  map"));
            }
        }
        version->setVisible (key == "engines");
        mapButton->setVisible (key == "targets");
        emptyTarget->setVisible (key == "targets");
        importButton->setVisible (key != "engines");
        add->setText (key == "engines" ? (ru ? "Добавить" : "Add") : (ru ? "Создать по образцу" : "Add from template"));
        note->setText (key == "targets" ? (ru ? "Изменения карты памяти хранятся в config/local.json. Исходные профили остаются без изменений."
                                              : "Memory map changes are stored in config/local.json. Built-in profiles stay intact.")
                                        : (ru ? "Добавляйте только доверенные программы и скрипты. Все изменения сохраняются в config/local.json."
                                              : "Use only trusted executables and scripts. All changes are saved in config/local.json."));
        list->setCurrentRow (qMin (index, list->count () - 1));
        layout->activate ();
    };
    QObject::connect (list, &QListWidget::currentRowChanged, &dialog,
                      [&] (int index)
                      {
                          const auto obj = selected ();
                          const bool writable = index >= builtin.value (key).toArray ().size ();
                          edit->setEnabled (writable);
                          remove->setEnabled (writable);
                          version->setEnabled (index >= 0);
                          mapButton->setEnabled (index >= 0);
                          reset->setVisible (key == "targets" && local.value ("maps").toObject ().contains (obj["id"].toString ()));
                          QString text = writable ? (ru ? "Пользовательский" : "Custom") : (ru ? "Встроенный" : "Built-in");
                          if (key == "engines")
                          {
                              const bool ready = QFileInfo (enginePath (obj["exe"].toString ())).isExecutable () &&
                                                 QFileInfo (enginePath (obj["scripts"].toString ())).isDir ();
                              text += ready ? (ru ? "  ·  доступен" : "  ·  available") : (ru ? "  ·  не найден" : "  ·  missing");
                          }
                          summary->setText (text);
                          preview->setPlainText (QString::fromUtf8 (QJsonDocument (obj).toJson ()));
                      });
    QObject::connect (tabs, &QTabBar::currentChanged, &dialog, [&] { refresh (0); });
    QObject::connect (version, &QPushButton::clicked, &dialog, [&] { checkBuild (&dialog, enginePath (selected ()["exe"].toString ()), ru); });
    const auto updateMap = [&] (bool restore)
    {
        const int index = list->currentRow ();
        const auto obj = selected ();
        const auto id = obj["id"].toString ();
        const auto offset = index - builtin.value ("targets").toArray ().size ();
        auto maps = local.value ("maps").toObject ();
        if (restore)
        {
            maps.remove (id);
        }
        else
        {
            const auto map = editMemoryMap (&dialog, obj, ru, scriptDirs ());
            if (map.isEmpty ())
            {
                return;
            }
            if (offset < 0)
            {
                maps[id] = map;
            }
            else
            {
                auto targets = local.value ("targets").toArray ();
                targets.replace (offset, withMemoryMap (obj, map));
                local["targets"] = targets;
                maps.remove (id);
            }
        }
        local["maps"] = maps;
        refresh (index);
        save->setEnabled (true);
    };
    QObject::connect (mapButton, &QPushButton::clicked, &dialog, [&] { updateMap (false); });
    QObject::connect (reset, &QPushButton::clicked, &dialog, [&] { updateMap (true); });
    const auto change = [&] (bool create, bool fromFile, bool blank = false)
    {
        auto entries = local.value (key).toArray ();
        const int boundary = builtin.value (key).toArray ().size ();
        const int index = create ? entries.size () : list->currentRow () - boundary;
        auto obj = selected ();
        const QString originalId = obj.value ("id").toString ();
        auto taken = ids (key);
        if (fromFile)
        {
            const auto file = QFileDialog::getOpenFileName (&dialog, importButton->text (), {}, "JSON (*.json)");
            if (file.isEmpty ())
            {
                return;
            }
            QFile source (file);
            if (!source.open (QIODevice::ReadOnly))
            {
                QMessageBox::warning (&dialog, "JSON", source.errorString ());
                return;
            }
            obj = QJsonDocument::fromJson (source.readAll ()).object ();
            if (obj.isEmpty () || obj.contains ("devices") || obj.contains ("targets"))
            {
                QMessageBox::warning (&dialog, "JSON", ru ? "Выберите JSON одного профиля." : "Select JSON containing a single profile.");
                return;
            }
        }
        else if (create && !blank)
        {
            if (key == "engines")
            {
                obj = {};
            }
            else
            {
                obj["id"] = obj["id"].toString () + "-copy";
                obj["name"] = obj["name"].toString () + (ru ? " (копия)" : " (copy)");
            }
        }
        else if (!blank)
        {
            taken.remove (obj["id"].toString ());
        }
        const auto result = blank ? newTarget (&dialog, taken, rows ("probes"), scriptDirs (), ru)
                                  : editEntry (&dialog, key, obj, taken, ids ("probes"), scriptDirs (), ru);
        if (!result.isEmpty ())
        {
            if (create)
            {
                entries.append (result);
            }
            else
            {
                entries.replace (index, result);
                if (key == "targets" && local.contains ("maps"))
                {
                    auto maps = local.value ("maps").toObject ();
                    maps.remove (originalId);
                    local["maps"] = maps;
                }
            }
            local[key] = entries;
            refresh (boundary + index);
            save->setEnabled (true);
        }
    };
    QObject::connect (add, &QPushButton::clicked, &dialog, [&] { change (true, false); });
    QObject::connect (emptyTarget, &QPushButton::clicked, &dialog, [&] { change (true, false, true); });
    QObject::connect (importButton, &QPushButton::clicked, &dialog, [&] { change (true, true); });
    QObject::connect (edit, &QPushButton::clicked, &dialog, [&] { change (false, false); });
    QObject::connect (list, &QListWidget::itemDoubleClicked, &dialog, [&] { (key == "targets" && !edit->isEnabled () ? mapButton : edit)->click (); });
    QObject::connect (remove, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          const int index = list->currentRow ();
                          auto entries = local.value (key).toArray ();
                          if (key == "targets" && local.contains ("maps"))
                          {
                              auto maps = local.value ("maps").toObject ();
                              maps.remove (selected ().value ("id").toString ());
                              local["maps"] = maps;
                          }
                          entries.removeAt (index - builtin.value (key).toArray ().size ());
                          local[key] = entries;
                          refresh (index);
                          save->setEnabled (true);
                      });
    QObject::connect (save, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          for (const auto& name : keys)
                          {
                              const auto names = ids (name);
                              if (names.contains (QString ()) || names.size () != rows (name).size ())
                              {
                                  QMessageBox::warning (&dialog, name, ru ? "У каждого профиля должен быть свой ID." : "Each profile needs a unique ID.");
                                  return;
                              }
                          }
                          const auto probes = ids ("probes");
                          for (const auto& target : local.value ("targets").toArray ())
                          {
                              const auto object = target.toObject ();
                              const auto error = targetError (object, probes);
                              if (!error.isEmpty ())
                              {
                                  QMessageBox::warning (&dialog, dialog.windowTitle (), object["name"].toString () + " — " + error);
                                  return;
                              }
                          }
                          QFile current (path);
                          if (current.exists () != !original.isEmpty () ||
                              (current.exists () && (!current.open (QIODevice::ReadOnly) || current.readAll () != original)))
                          {
                              QMessageBox::warning (&dialog, "local.json", ru ? "Файл изменён. Откройте настройки заново." : "File changed. Reopen settings.");
                              return;
                          }
                          current.close ();
                          if (!folder.mkpath ("."))
                          {
                              QMessageBox::warning (&dialog, "local.json",
                                                    (ru ? "Не удалось создать каталог настроек " : "Cannot create settings directory ") + folder.path ());
                              return;
                          }
                          QSaveFile out (path);
                          const auto bytes = QJsonDocument (local).toJson ();
                          if (!out.open (QIODevice::WriteOnly) || out.write (bytes) != bytes.size () || !out.commit ())
                          {
                              QMessageBox::warning (&dialog, "local.json", out.errorString ());
                              return;
                          }
                          dialog.accept ();
                      });
    refresh (0);
    return dialog.exec () == QDialog::Accepted;
}
