/*!
 * \file mapeditor_test.cpp
 * \brief Проверка переноса данных CFG в диалог памяти без подключения к оборудованию.
 * \version 0.10.0
 * \date 2026-12-30
 */

#include "mapeditor.h"
#include "settings.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtPlugin>

Q_IMPORT_PLUGIN (QOffscreenIntegrationPlugin)

/*!
 * \brief Создаёт локальный сценарий без запуска интерпретатора.
 * \param path Путь к файлу.
 * \param body Константы для разбора редактором.
 * \return Признак успешной записи.
 */
static bool
fixture (const QString& path, const QByteArray& body)
{
    QFile output (path);
    return output.open (QIODevice::NewOnly | QIODevice::WriteOnly) && output.write (body) == body.size ();
}

/*!
 * \brief Находит верхнее модальное окно.
 * \return Диалог или пустой указатель.
 */
static QDialog*
modal ()
{
    return qobject_cast<QDialog*> (QApplication::activeModalWidget ());
}

/*!
 * \brief Проверяет выбор полей перед переносом в редактор.
 * \param button Кнопка импорта в открытом редакторе.
 * \param accept Переносить ли данные.
 * \param empty У профиля нет пользовательских банков.
 * \return Ожидаемые состояния полей и отсутствие автоматического выбора неизвестной геометрии.
 */
static bool
preview (QPushButton* button, bool accept, bool empty)
{
    bool verified = false;
    QTimer timer;
    timer.setSingleShot (true);
    QObject::connect (&timer, &QTimer::timeout, &timer,
                      [&]
                      {
                          auto* dialog = modal ();
                          if (!dialog)
                          {
                              return;
                          }
                          auto* table = dialog->findChild<QTableWidget*> ("mapPreview");
                          auto* copy = dialog->findChild<QPushButton*> ("primary");
                          if (!table || !copy || !copy->isEnabled () || table->rowCount () != 4)
                          {
                              qWarning () << "Missing fields in CFG preview" << dialog->windowTitle ();
                              dialog->reject ();
                              return;
                          }
                          verified = table->item (0, 0)->checkState () == Qt::Checked && table->item (0, 2)->text () == "0x08000000" &&
                                     table->item (1, 0)->checkState () == Qt::Checked && table->item (1, 2)->text ().contains ("32768") &&
                                     !(table->item (2, 0)->flags () & Qt::ItemIsEnabled) &&
                                     table->item (3, 0)->checkState () == (empty ? Qt::Checked : Qt::Unchecked);
                          if (!verified || !accept)
                          {
                              if (!verified)
                              {
                                  for (int row = 0; row < table->rowCount (); ++row)
                                  {
                                      qWarning () << table->item (row, 0)->checkState () << table->item (row, 2)->text ();
                                  }
                              }
                              dialog->reject ();
                              return;
                          }
                          if (!empty)
                          {
                              table->item (0, 0)->setCheckState (Qt::Unchecked);
                          }
                          copy->click ();
                      });
    timer.start (0);
    button->click ();
    return verified;
}

/*!
 * \brief Проверяет отмену предпросмотра, замену известных полей и ручную правку перед сохранением.
 * \param dir Каталог scripts с синтетическим CFG.
 * \param empty Исходный профиль ещё не имеет карты.
 * \return Правильное содержимое возвращённой карты.
 */
static bool
regular (const QTemporaryDir& dir, bool empty)
{
    QJsonObject target {{"id", "NEW_CHIP"}, {"targetCfg", "synthetic.cfg"}};
    if (!empty)
    {
        const QJsonObject ram {{"name", "User RAM"}, {"base", "0x20001000"}, {"size", 8192}, {"pageSize", 128}};
        target.insert ("base", "0x08100000");
        target.insert ("size", 16384);
        target.insert ("pageSize", 1024);
        target.insert ("ram", QJsonArray {ram});
    }
    bool verified = false;
    QTimer timer;
    timer.setSingleShot (true);
    QObject::connect (&timer, &QTimer::timeout, &timer,
                      [&]
                      {
                          auto* dialog = modal ();
                          if (!dialog)
                          {
                              return;
                          }
                          auto* source = dialog->findChild<QComboBox*> ("mapSources");
                          auto* fill = dialog->findChild<QPushButton*> ("mapFromCfg");
                          auto* flash = dialog->findChild<QTableWidget*> ("flashGroups");
                          auto* ram = dialog->findChild<QTableWidget*> ("ramBanks");
                          auto* apply = dialog->findChild<QPushButton*> ("primary");
                          if (!source || !fill || !flash || !ram || !apply || !fill->isEnabled () ||
                              source->currentData ().toString () != QFileInfo (dir.filePath ("synthetic.cfg")).canonicalFilePath () ||
                              !preview (fill, false, empty) || flash->rowCount () != (empty ? 0 : 1) || ram->rowCount () != (empty ? 0 : 1) ||
                              (!empty && flash->item (0, 0)->text () != "0x08100000") || !preview (fill, true, empty) || ram->rowCount () != 1)
                          {
                              qWarning () << "CFG source or preview" << (source ? source->currentData () : QVariant ()) << empty;
                              dialog->reject ();
                              return;
                          }
                          if (!empty)
                          {
                              if (flash->rowCount () != 1 || flash->item (0, 1)->text () != "16" || ram->item (0, 0)->text () != "User RAM")
                              {
                                  dialog->reject ();
                                  return;
                              }
                              flash->item (0, 1)->setText ("32");
                          }
                          ram->item (0, 0)->setText ("Reviewed RAM");
                          verified = true;
                          apply->click ();
                      });
    timer.start (0);
    const auto map = editMemoryMap (nullptr, target, !empty, {dir.path ()});
    const auto bank = map["ram"].toArray ().at (0).toObject ();
    if (map.isEmpty ())
    {
        qWarning () << "Map editor returned no data" << verified;
    }
    return verified && map["base"] == (empty ? "0x08000000" : "0x08100000") && map["size"] == 32768 && bank["name"] == "Reviewed RAM" &&
           bank["size"] == (empty ? 4096 : 8192) && bank["pageSize"] == (empty ? 256 : 128) && !map.contains ("sectors") &&
           (empty ? !map.contains ("pageSize") : map["pageSize"] == 1024);
}

/*!
 * \brief Проверяет, что импорт eNVM нового профиля не разрешает стирание или запись сверх лимита.
 * \param dir Каталог с описанием SmartFusion.
 * \return Корректная геометрия и сохранённые ограничения.
 */
static bool
smartFusion (const QTemporaryDir& dir)
{
    const QJsonArray probes {QJsonObject {{"id", "jlink"}, {"name", "J-Link"}}};
    int stage = -1;
    QTimer timer;
    QObject::connect (&timer, &QTimer::timeout, &timer,
                      [&]
                      {
                          auto* dialog = modal ();
                          if (!dialog)
                          {
                              return;
                          }
                          auto* action = dialog->findChild<QPushButton*> (stage ? "primary" : "mapFromCfg");
                          auto* view = dialog->findChild<QTableWidget*> ("mapPreview");
                          if (!action || !action->isEnabled () || (stage == 1 && (!view || view->item (0, 0)->text () != "eNVM")) || stage > 2)
                          {
                              dialog->reject ();
                              return;
                          }
                          if (stage == -1)
                          {
                              auto* id = dialog->findChild<QLineEdit*> ("newTargetId");
                              auto* cfg = dialog->findChild<QComboBox*> ("newTargetCfg");
                              auto* list = dialog->findChild<QListWidget*> ();
                              if (!id || !cfg || !list || list->count () != 1 || cfg->count () != 1 || cfg->itemText (0) != "target/smart.cfg")
                              {
                                  dialog->reject ();
                                  return;
                              }
                              id->setText ("A2F200");
                              cfg->setCurrentIndex (0);
                              list->item (0)->setCheckState (Qt::Checked);
                          }
                          ++stage;
                          if (stage == 3)
                          {
                              timer.stop ();
                          }
                          QTimer::singleShot (0, action, &QPushButton::click);
                      });
    timer.start (10);
    const auto result = newTarget (nullptr, {}, probes, {dir.path ()}, true);
    return stage == 3 && result["id"] == "A2F200" && result["name"] == "A2F200" && result["probes"].toArray () == QJsonArray {"jlink"} &&
           result["targetCfg"] == "target/smart.cfg" && result["base"] == "0x60000000" && result["size"] == 262144 && result["pageSize"] == 128 &&
           result["writableSize"] == 0 && result["eraseSupported"] == false && result["microsemi"] == true && result["envmSize"] == 262144;
}

/*!
 * \brief Проверяет редактор на изолированных профилях с ограничением времени диалогов.
 * \param argc Число аргументов программы.
 * \param argv Аргументы платформы Qt.
 * \return Нулевой код при успехе.
 */
int
main (int argc, char** argv)
{
    QApplication app (argc, argv);
    app.setQuitOnLastWindowClosed (false);
    QTemporaryDir dir;
    const auto cortex = "flash bank main stm32f1x 0x08000000 32768 0 0 cpu\nset SRAM_BASE 0x20000000\nset SRAM_SIZE 4096\n";
    const auto smart = R"(array set device_family { A2F200 SmartFusion }
array set device_esram_size { A2F200 0x10000 }
array set device_envm_size { A2F200 0x40000 }
$_TARGETNAME configure -work-area-phys 0x20000000 -work-area-size $device_esram_size($DEVICE) -work-area-backup 0
flash bank $DEVICE.envm $envm_driver($device_family($DEVICE)) 0x60000000 $device_envm_size($DEVICE) 0 0 $_TARGETNAME
)";
    if (!dir.isValid () || !QDir (dir.path ()).mkdir ("target") || !fixture (dir.filePath ("synthetic.cfg"), cortex) ||
        !fixture (dir.filePath ("target/smart.cfg"), smart))
    {
        return 1;
    }
    QTimer watchdog;
    QObject::connect (&watchdog, &QTimer::timeout, &watchdog,
                      []
                      {
                          if (auto* dialog = modal ())
                          {
                              dialog->reject ();
                          }
                      });
    watchdog.start (3500);
    if (!regular (dir, true))
    {
        return 2;
    }
    if (!regular (dir, false))
    {
        return 3;
    }
    return smartFusion (dir) ? 0 : 4;
}
