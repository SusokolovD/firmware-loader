/*!
 * \file window_test.cpp
 * \brief Проверка окна на имитаторе и отдельный ручной сценарий чтения параметров стенда.
 * \version 0.10.0
 * \date 2026-12-29
 */

#include "window.h"
#include "memorypane.h"
#include "debugpane.h"
#include "elfpane.h"
#include <QElapsedTimer>
#include <QThread>

#include <QApplication>
#include <QTableView>
#include <QTextBrowser>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMessageBox>
#include <QTemporaryDir>

/*!
 * \brief Проверяет сохранение пустого модуля, адресов и относительных путей.
 * \param output Каталог автономного теста.
 * \return Успешная запись и повторное открытие проекта.
 */
static bool
projectRoundTrip (const QDir& output)
{
    QTemporaryDir temporary (output.filePath ("project-XXXXXX"));
    if (!temporary.isValid ())
    {
        return false;
    }
    QFile file (temporary.filePath ("device.json"));
    const QByteArray source = R"({"groups":["A","B"],"devices":[
        {"id":"one","name":"Board","target":"STM32F405RG","probe":"tiny-h","group":"A","file":"images/a.bin","speed":400}]})";
    if (!file.open (QIODevice::WriteOnly | QIODevice::NewOnly) || file.write (source) != source.size ())
    {
        return false;
    }
    const QString name = file.fileName ();
    file.close ();
    LoaderWindow window (name, true);
    auto* tree = window.findChild<QTreeWidget*> ("devices");
    if (!tree || tree->topLevelItemCount () != 2 || !tree->currentItem () || tree->currentItem ()->text (0) != "Board")
    {
        return false;
    }
    auto* target = window.findChild<QComboBox*> ("target");
    target->setCurrentIndex (target->findData ("STM32F103C8"));
    for (auto* control : window.findChildren<QPushButton*> ())
    {
        if (control->text () == "Сохранить")
        {
            QTimer::singleShot (0, &window,
                                []
                                {
                                    if (auto* message = qobject_cast<QMessageBox*> (QApplication::activeModalWidget ()))
                                    {
                                        qWarning () << message->text ();
                                        message->reject ();
                                    }
                                });
            control->click ();
            break;
        }
    }
    QFile saved (name);
    if (!saved.open (QIODevice::ReadOnly))
    {
        return false;
    }
    const auto doc = QJsonDocument::fromJson (saved.readAll ()).object ();
    const auto device = doc["devices"].toArray ().at (0).toObject ();
    return doc["groups"].toArray () == QJsonArray {"A", "B"} && device["target"] == "STM32F103C8" && device["transport"] == "jtag" &&
           device["file"] == "images/a.bin" && device["speed"] == 400 && device["id"] == "one" && device["address"] == "0x08000000";
}

/*!
 * \brief Ожидает асинхронный ответ без блокирования цикла Qt.
 * \param predicate Условие готовности интерфейса.
 * \return Условие выполнено за отведённое время.
 */
static bool
waitForUi (const std::function<bool ()>& predicate)
{
    QElapsedTimer timer;
    timer.start ();
    while (!predicate () && timer.elapsed () < 20000)
    {
        QCoreApplication::processEvents (QEventLoop::AllEvents, 20);
        QThread::msleep (5);
    }
    return predicate ();
}

/*!
 * \brief Проверяет привязку файла и, только при отдельном ручном запросе, снимок периферии ST-Link.
 * \param output Временная рабочая папка.
 * \param linked Проверять чтение на стенде.
 * \return Код ошибки либо ноль.
 */
static int
debugProjectTest (const QDir& output, bool linked)
{
    QTemporaryDir directory (output.filePath ("debug-project-XXXXXX"));
    QFile file (directory.filePath ("debug.json"));
    const auto project = R"({"devices":[{"id":"cpu","name":"Board","probe":"stlink","target":"STM32F405RG","transport":"swd","engine":"xpack"}]})";
    if (!directory.isValid () || !file.open (QIODevice::NewOnly | QIODevice::WriteOnly) || file.write (project) < 1)
    {
        return 20;
    }
    file.close ();
    LoaderWindow window (file.fileName (), true);
    window.resize (1280, 900);
    window.show ();
    auto* modes = window.findChild<QTabWidget*> ("modes");
    auto* tools = window.findChild<QTabWidget*> ("debugTools");
    auto* tree = window.findChild<QTreeWidget*> ("devices");
    auto* target = window.findChild<QComboBox*> ("target");
    if (!modes || !tree || !tools || !target || target->currentData ().toString () != "STM32F405RG")
    {
        return 21;
    }
    modes->setCurrentIndex (2);
    auto* pane = static_cast<DebugPane*> (modes->widget (2)->layout ()->itemAt (0)->widget ());
    const auto example = output.filePath ("elf-fixture/cortex-m4.elf");
    const bool realElf = QFileInfo (example).isFile ();
    if (realElf)
    {
        tools->setCurrentIndex (7);
        auto* elf = static_cast<ElfPane*> (tools->currentWidget ());
        if (!QFile::copy (example, directory.filePath ("firmware.elf")) || !elf->open (directory.filePath ("firmware.elf")) ||
            elf->symbol (0x08000064) != "Reset_Handler" || elf->symbol (0x20000000) != "g_period" || elf->symbol (0x20000004) != "g_counter")
        {
            return 22;
        }
        qApp->processEvents ();
        window.grab ().save (output.filePath ("elf-example.png"));
    }
    tools->setCurrentIndex (3);
    for (auto* control : tools->currentWidget ()->findChildren<QSpinBox*> ())
    {
        if (control->accessibleName () == "Интервал опроса")
        {
            control->setValue (700);
        }
    }
    if (pane->save ()["watches"].toObject ()["interval"].toInt () != 700)
    {
        return 23;
    }
    if (linked)
    {
        auto* attach = pane->findChild<QPushButton*> ("debugAttach");
        auto* reference = pane->findChild<QPushButton*> ("debugReference");
        auto* compare = pane->findChild<QPushButton*> ("debugCompare");
        auto* table = pane->findChild<QTableWidget*> ("debugDiff");
        tools->setCurrentIndex (6);
        attach->click ();
        if (!waitForUi ([&] { return !pane->busy () || reference->isEnabled (); }) || !pane->busy () || tree->isEnabled () || modes->isTabEnabled (0) ||
            modes->isTabEnabled (1) || target->isEnabled ())
        {
            return 24;
        }
        reference->click ();
        if (!waitForUi ([&] { return compare->isEnabled (); }) || table->rowCount () < 3)
        {
            return 25;
        }
        compare->click ();
        if (!waitForUi ([&] { return compare->isEnabled (); }) || !table->item (0, 2) || table->item (0, 2)->text () == "—")
        {
            return 26;
        }
        tools->setCurrentIndex (2);
        qApp->processEvents ();
        window.grab ().save (output.filePath ("live-peripherals.png"));
        tools->setCurrentIndex (1);
        auto* report = tools->findChild<QTextBrowser*> ("faultReport");
        if (!report || !waitForUi ([&] { return report->toPlainText ().contains ("HFSR"); }))
        {
            return 29;
        }
        window.grab ().save (output.filePath ("live-diagnosis.png"));
        if (realElf)
        {
            tools->setCurrentIndex (7);
            auto* verify = tools->findChild<QPushButton*> ("elfVerify");
            verify->click ();
            if (!waitForUi ([&] { return tools->tabText (7).contains ('!') || tools->tabText (7).contains ("OK"); }))
            {
                return 27;
            }
            window.grab ().save (output.filePath ("live-elf.png"));
        }
        QTimer::singleShot (0, &window,
                            []
                            {
                                if (auto* question = qobject_cast<QMessageBox*> (QApplication::activeModalWidget ()))
                                {
                                    question->done (QMessageBox::Yes);
                                }
                            });
        attach->click ();
        if (!waitForUi ([&] { return !pane->busy (); }) || !tree->isEnabled () || !modes->isTabEnabled (0) || !modes->isTabEnabled (1))
        {
            return 28;
        }
    }
    for (auto* control : window.findChildren<QPushButton*> ())
    {
        if (control->shortcut () == QKeySequence::Save)
        {
            control->click ();
            break;
        }
    }
    if (!file.open (QIODevice::ReadOnly))
    {
        return 29;
    }
    const auto settings = QJsonDocument::fromJson (file.readAll ()).object ()["devices"].toArray ().at (0).toObject ()["debug"].toObject ();
    if ((realElf && settings["elf"].toObject ()["path"] != "firmware.elf") || settings["watches"].toObject ()["interval"].toInt () != 700 ||
        (linked && !settings["reference"].toObject ().contains ("SCB.CFSR")))
    {
        return 30;
    }
    LoaderWindow restored (file.fileName (), true);
    auto* tabs = restored.findChild<QTabWidget*> ("debugTools");
    if (!tabs || (realElf && static_cast<ElfPane*> (tabs->widget (7))->symbol (0x0800005c) != "main"))
    {
        return 31;
    }
    return 0;
}

int
runWindowTest ()
{
    const QDir output (QCoreApplication::applicationDirPath ());
    if (QCoreApplication::arguments ().contains ("--stlink-read-only"))
    {
        return debugProjectTest (output, true);
    }
    LoaderWindow window ({}, true);
    window.resize (1140, 800);
    window.show ();
    qApp->processEvents ();
    auto* tree = window.findChild<QTreeWidget*> ("devices");
    auto* tabs = window.findChild<QTabWidget*> ("modes");
    auto* target = window.findChild<QComboBox*> ("target");
    auto* bank = window.findChild<QComboBox*> ("memoryBank");
    auto* grid = tabs && tabs->widget (1) ? tabs->widget (1)->findChild<QTableView*> ("hex") : nullptr;
    if (!tree || !tree->currentItem () || !tabs || tabs->count () != 3 || !target || !bank || !grid || target->count () < 6)
    {
        return 1;
    }
    if (!window.grab ().save (output.filePath ("firmware.png")))
    {
        return 2;
    }
    tabs->setCurrentIndex (1);
    for (int i = 0; i < target->count (); ++i)
    {
        target->setCurrentIndex (i);
        if (bank->count () < 2 || bank->currentData () != "flash" || bank->itemData (bank->count () - 1) != "raw")
        {
            return 3;
        }
    }
    target->setCurrentIndex (0);
    bank->setCurrentIndex (1);
    if (bank->currentData () != "ram")
    {
        return 4;
    }
    auto* pane = static_cast<MemoryPane*> (tabs->widget (1));
    QByteArray data;
    for (int i = 0; i < 256; ++i)
    {
        data.append (char (i));
    }
    pane->display ({{"data", QString::fromLatin1 (data.toBase64 ())}, {"address", "0x20000000"}});
    qApp->processEvents ();
    const auto byte = grid->model ()->index (1, 1);
    if (grid->model ()->rowCount () != 16 || byte.data () != "10" || !grid->model ()->setData (byte, "AA") || byte.data () != "AA")
    {
        return 5;
    }
    if (!window.grab ().save (output.filePath ("memory.png")))
    {
        return 6;
    }
    auto* original = tree->currentItem ();
    tree->setCurrentItem (original->parent ());
    tree->setCurrentItem (original);
    if (byte.data () != "AA")
    {
        return 7;
    }
    pane->markWritten ();
    if (!pane->canDiscard ())
    {
        return 8;
    }
    bank->setCurrentIndex (0);
    tabs->setCurrentIndex (2);
    auto* debug = tabs->findChild<QTabWidget*> ("debugTools");
    auto* attach = tabs->findChild<QPushButton*> ("debugAttach");
    auto* focus = window.findChild<QPushButton*> ("debugFocus");
    if (!debug || !attach || !attach->isEnabled () || debug->count () != 8 || !focus)
    {
        return 11;
    }
    focus->click ();
    for (int page = 0; page < debug->count (); ++page)
    {
        debug->setCurrentIndex (page);
        qApp->processEvents ();
        if (!debug->currentWidget ()->isVisible () || !window.grab ().save (output.filePath (QString ("debug-%1.png").arg (page))))
        {
            return 12;
        }
    }
    debug->setCurrentIndex (0);
    for (auto* control : window.findChildren<QPushButton*> ())
    {
        if (control->toolTip () == "Сменить тему")
        {
            control->click ();
            break;
        }
    }
    qApp->processEvents ();
    if (!UiKit::night || !window.grab ().save (output.filePath ("night.png")))
    {
        return 9;
    }
    return projectRoundTrip (output) ? debugProjectTest (output, false) : 10;
}
