/*!
 * \file window_test.cpp
 * \brief Проверка оконной программы без доступа к оборудованию.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "window.h"
#include "memorypane.h"

#include <QApplication>
#include <QTableView>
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

int
runWindowTest ()
{
    LoaderWindow window ({}, true);
    window.resize (1140, 800);
    window.show ();
    qApp->processEvents ();
    auto* tree = window.findChild<QTreeWidget*> ("devices");
    auto* tabs = window.findChild<QTabWidget*> ("modes");
    auto* target = window.findChild<QComboBox*> ("target");
    auto* bank = window.findChild<QComboBox*> ("memoryBank");
    auto* grid = window.findChild<QTableView*> ("hex");
    if (!tree || !tree->currentItem () || !tabs || tabs->count () != 2 || !target || !bank || !grid || target->count () < 6)
    {
        return 1;
    }
    const QDir output (QCoreApplication::applicationDirPath ());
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
    return projectRoundTrip (output) ? 0 : 10;
}
