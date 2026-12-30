/*!
 * \file elfpane_test.cpp
 * \brief Автономная проверка привязки ELF и статусов сравнения Flash в интерфейсе.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "desk.h"
#include "elfpane.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QMessageBox>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QtEndian>
#include <QtPlugin>

Q_IMPORT_PLUGIN (QOffscreenIntegrationPlugin)

/*!
 * \brief Создаёт независимый ELF с функцией и сегментом данных, исполняемым из RAM.
 * \param external Физический адрес второго сегмента за границами Flash.
 * \return Исполняемый ELF32 с двумя непустыми PT_LOAD, один длиннее 16 КиБ.
 */
static QByteArray
firmware (bool external)
{
    QByteArray data (512 + 16389 + 4, '\0');
    const auto half = [&] (int pos, quint16 value) { qToLittleEndian (value, data.data () + pos); };
    const auto word = [&] (int pos, quint32 value) { qToLittleEndian (value, data.data () + pos); };
    data.replace (0, 7, QByteArray::fromHex ("7f454c46010101"));
    half (16, 2);
    half (18, 40);
    word (20, 1);
    word (24, 0x08000001);
    word (28, 52);
    word (32, 128);
    half (40, 52);
    half (42, 32);
    half (44, 2);
    half (46, 40);
    half (48, 4);
    const auto load = [&] (int pos, quint32 fileOffset, quint32 vma, quint32 lma, quint32 length)
    {
        word (pos, 1);
        word (pos + 4, fileOffset);
        word (pos + 8, vma);
        word (pos + 12, lma);
        word (pos + 16, length);
        word (pos + 20, length);
    };
    load (52, 512, 0x08000000, 0x08000000, 16389);
    load (84, 512 + 16389, 0x20000000, external ? 0x20000000 : 0x08008000, 4);
    word (172, 1);
    word (180, 0x08000000);
    word (184, 512);
    word (188, 16389);
    word (212, 2);
    word (224, 288);
    word (228, 32);
    word (232, 3);
    word (244, 16);
    word (252, 3);
    word (264, 320);
    word (268, 6);
    word (304, 1);
    word (308, 0x08000001);
    word (312, 16389);
    data[316] = 0x12;
    half (318, 1);
    data.replace (321, 4, "main");
    data.replace (512, 16389, QByteArray (16389, '\x5a'));
    data.replace (512 + 16389, 4, "INIT");
    return data;
}

/*!
 * \brief Записывает очередную редакцию образа только во временный каталог.
 * \param path Имя тестового файла.
 * \param bytes Синтетический ELF.
 * \return Файл записан целиком.
 */
static bool
store (const QString& path, const QByteArray& bytes)
{
    QFile file (path);
    return file.open (QIODevice::WriteOnly | QIODevice::Truncate) && file.write (bytes) == bytes.size () && file.flush ();
}

/*!
 * \brief Проверяет полное совпадение, сброс подтверждения, ошибку, отмену и повторное открытие проекта.
 * \param argc Число аргументов.
 * \param argv Параметры Qt.
 * \return Ноль при успешной проверке, иначе номер группы испытаний.
 */
int
main (int argc, char** argv)
{
    qputenv ("QT_QPA_PLATFORM", "offscreen");
    QApplication app (argc, argv);
    UiKit::ru = false;
    QTemporaryDir directory;
    const auto path = directory.filePath ("firmware.elf");
    if (!directory.isValid () || !store (path, firmware (false)))
    {
        QTextStream (stderr) << "Temporary ELF fixture unavailable " << directory.errorString () << Qt::endl;
        return 1;
    }

    DebugLink link;
    link.target = {{"base", "0x08000000"}, {"size", 65536}};
    int saved = 0;
    int reports = 0;
    QString badge;
    QString published;
    QStringList reads;
    bool mismatch = false;
    bool delay = false;
    bool shortRead = false;
    DebugLink::Data pending;
    link.changed = [&] { ++saved; };
    link.log = [&] (const QString&) { ++reports; };
    link.read = [&] (quint32 address, int length, int width, DebugLink::Data done)
    {
        reads.append (QString ("%1/%2/%3").arg (address, 0, 16).arg (length).arg (width));
        if (delay)
        {
            pending = std::move (done);
            return;
        }
        if (address == 0x08008000)
        {
            done (mismatch ? "INZT" : "INIT", {});
            return;
        }
        done (QByteArray (shortRead ? length - 1 : length, '\x5a'), {});
    };
    ElfPane pane (&link);
    pane.badge = [&] (const QString& value) { badge = value; };
    pane.symbolsChanged = [&] (const ElfImage& image) { published = image.symbol (0x08000000); };
    auto* verify = pane.findChild<QPushButton*> ("elfVerify");
    auto* result = pane.findChild<QLabel*> ("elfResult");
    auto* table = pane.findChild<QTableView*> ("elfSymbols");
    QTimer guard;
    QObject::connect (&guard, &QTimer::timeout, &pane,
                      []
                      {
                          if (auto* warning = qobject_cast<QMessageBox*> (QApplication::activeModalWidget ()))
                          {
                              QTextStream (stderr) << warning->text () << Qt::endl;
                              warning->reject ();
                          }
                      });
    guard.start (100);
    if (!verify || !result || !table || !pane.open (path) || verify->isEnabled () || badge != "?" || published != "main" || saved != 1 ||
        pane.symbol (0x08000002) != "main+0x2" || table->model ()->rowCount () != 1)
    {
        return 2;
    }
    const auto initial = pane.save ();
    if (initial["sha256"].toString ().size () != 64 || initial["path"].toString () != path)
    {
        return 3;
    }
    link.online = true;
    pane.refresh ();
    const auto compare = [&] (const QString& expected)
    {
        const auto before = reports;
        reads.clear ();
        verify->click ();
        QElapsedTimer timer;
        timer.start ();
        while (before == reports && timer.elapsed () < 1500)
        {
            QCoreApplication::processEvents ();
        }
        if (reports != before + 1 || badge != expected)
        {
            QTextStream (stderr) << "Expected " << expected << ", got " << badge << " " << result->text () << Qt::endl;
            return false;
        }
        return true;
    };
    const QStringList full {"8000000/16384/32", "8004000/5/8", "8008000/4/32"};
    if (!verify->isEnabled () || !compare ("OK") || reads != full || !result->text ().contains ("16393") || pane.save () != initial)
    {
        return 4;
    }
    link.online = false;
    pane.refresh ();
    if (verify->isEnabled () || badge != "?")
    {
        return 5;
    }
    link.online = true;
    pane.refresh ();
    mismatch = true;
    if (!compare ("!") || !result->text ().contains ("0x08008002", Qt::CaseInsensitive) || !published.isEmpty () || !pane.symbol (0x08000000).isEmpty ())
    {
        return 6;
    }
    mismatch = false;
    if (!compare ("OK") || published != "main" || pane.symbol (0x08000000) != "main")
    {
        return 7;
    }
    shortRead = true;
    if (!compare ("?") || reads.size () != 1)
    {
        return 8;
    }
    shortRead = false;
    delay = true;
    verify->click ();
    if (!pending)
    {
        return 9;
    }
    verify->click ();
    const auto afterCancel = reports;
    pending (QByteArray (16384, '\0'), {});
    QCoreApplication::processEvents ();
    if (badge != "?" || reports != afterCancel || published != "main")
    {
        return 10;
    }
    delay = false;
    pane.load (initial);
    if (saved != 1 || badge != "?" || published != "main" || !verify->isEnabled ())
    {
        return 11;
    }
    auto updated = firmware (false);
    updated.replace (321, 4, "poll");
    if (!store (path, updated))
    {
        return 12;
    }
    pane.load (initial);
    if (badge != "!" || verify->isEnabled () || !published.isEmpty () || table->model ()->rowCount () || !pane.symbol (0x08000000).isEmpty ())
    {
        return 13;
    }
    if (!pane.open (path) || badge != "?" || published != "poll" || pane.save ()["sha256"] == initial["sha256"])
    {
        return 14;
    }
    if (!store (path, firmware (true)) || !pane.open (path) || !compare ("?") || reads != full.mid (0, 2) || !result->text ().contains ("16389"))
    {
        return 15;
    }
    pane.load ({});
    if (!badge.isEmpty () || verify->isEnabled () || !pane.save ().isEmpty () || !published.isEmpty ())
    {
        QTextStream (stderr) << "Unlink left badge '" << badge << "', verify=" << verify->isEnabled () << ", fields=" << pane.save ().keys ().join (',')
                             << ", symbol='" << published << "'" << Qt::endl;
        return 16;
    }
    return 0;
}
