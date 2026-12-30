/*!
 * \file debug_test.cpp
 * \brief Проверки параметров и отдельная ручная проверка чтения STM32F405.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "debugsession.h"
#include <QCoreApplication>
#include <QDebug>
#include <QTimer>
#include <QtEndian>

/*!
 * \brief Проверяет запуск без записи в плату.
 * \param argc Число аргументов.
 * \param argv Аргументы, --stlink для явного подключения к стенду.
 * \return Нулевой код при успехе.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    QJsonObject job {{"action", "debug"},
                     {"target", "STM32F405RG"},
                     {"probe", "stlink"},
                     {"transport", "swd"},
                     {"engine", "xpack"},
                     {"speed", 1000},
                     {"interfaceCfg", "interface/stlink.cfg"},
                     {"targetCfg", "target/stm32f4x.cfg"},
                     {"chipId", "0x413"}};
    const auto args = debugArguments (job, 51551, "flTest").join (' ');
    if (!args.contains ("tcl port 51551") || !args.contains ("bindto 127.0.0.1") || args.contains ("reset") || args.contains ("halt") ||
        !args.contains ("DBGMCU ID mismatch") || !debugArguments (job, 0, "bad").isEmpty () || !debugArguments (job, 51551, "x;exit").isEmpty ())
    {
        return 1;
    }
    DebugSession session;
    if (!app.arguments ().contains ("--stlink"))
    {
        bool denied = false;
        session.link.write (0x08000000, QByteArray (4, 0), 32, [&] (QString error) { denied = error == "Invalid write range"; });
        return denied ? 0 : 1;
    }
    bool ok = false;
    bool started = false;
    session.link.log = [] (const QString& line) { qInfo ().noquote () << line; };
    session.finished = [&] (const QString& error)
    {
        qInfo () << "Closed" << error;
        app.exit (ok && error.isEmpty () ? 0 : 2);
    };
    session.changed = [&]
    {
        qInfo () << "halted" << session.link.halted << session.link.reason;
        if (started)
        {
            return;
        }
        started = true;
        session.link.read (0x08000000, 256, 32,
                           [&] (QByteArray data, QString error)
                           {
                               qInfo () << "Vector table" << data.size () << error;
                               if (data.size () != 256)
                               {
                                   session.stop ();
                                   return;
                               }
                               const auto entry = qFromLittleEndian<quint32> (data.constData () + 4) & ~1u;
                               if (entry < 0x08000000 || entry >= 0x080fffe0)
                               {
                                   session.stop ();
                                   return;
                               }
                               session.link.disassemble (entry, 5,
                                                         [&] (QString text, QString problem)
                                                         {
                                                             qInfo () << "Thumb" << text << problem;
                                                             session.link.read (0x20000000, 8192, 8,
                                                                                [&, text, problem] (QByteArray ram, QString message)
                                                                                {
                                                                                    qInfo () << "RAM" << ram.size () << message;
                                                                                    ok = ram.size () == 8192 && message.isEmpty () && !text.isEmpty () &&
                                                                                         problem.isEmpty ();
                                                                                    session.stop ();
                                                                                });
                                                         });
                           });
    };
    QTimer::singleShot (30000, &session, [&] { session.stop (); });
    session.start (job);
    return app.exec ();
}
