/*!
 * \file debug_mock.cpp
 * \brief Проверка очереди DebugSession и границ сообщений Tcl через локальный имитатор.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "debugsession.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <stdexcept>

/* В тестовой цели обе точки входа заменены до связывания со статической библиотекой ядра. */
QJsonObject
withProbe (const QJsonObject& request, const LogSink& log, const std::atomic_bool& canceled, const ProbeOperation& operation)
{
    auto job = request;
    job["exe"] = QCoreApplication::applicationFilePath ();
    return operation (job, log, canceled);
}

QStringList
debugArguments (const QJsonObject& job, quint16 port, const QString& marker)
{
    return {"--mock-server", QString::number (port), marker, job["trace"].toString ()};
}

/*!
 * \struct Machine
 * \brief Имитирует минимальный набор регистров, состояния ядра и ответы на контролируемые команды.
 */
struct Machine
{
    bool halted = false; /*!< Признак остановки. */
    QByteArray reason; /*!< Причина остановки. */
    QByteArray word = "0x00000000"; /*!< Слово имитируемой памяти. */
    QByteArray r0 = "0x12345678"; /*!< Значение регистра r0. */

    /*!
     * \brief Возвращает ответ с индикатором успеха или ошибки без разделителя Tcl.
     * \param command Команда из принятого кадра.
     * \param marker Метка соединения, переданная процессу.
     * \return Байты ответа.
     */
    QByteArray reply (const QByteArray& command, const QByteArray& marker)
    {
        if (command == "set fl_session")
        {
            return "O" + marker;
        }
        if (command == "poll; [target current] curstate")
        {
            return halted ? "Ohalted" : "Orunning";
        }
        if (command.contains ("{debug_reason}"))
        {
            return "O" + reason;
        }
        if (command == "halt" || command == "halt 800" || command == "reset halt" || command == "step" || command == "resume")
        {
            halted = command != "resume";
            reason = command == "step" ? "single-step" : "debug-request";
            return "O";
        }
        if (command == "read_memory 0x20000000 32 1")
        {
            return "O" + word;
        }
        if (command == "read_memory 0x8000300 16 4")
        {
            return "O0x2001 0x4770 0xbf00 0xbf00";
        }
        if (command == "read_memory 0x20001000 8 1024")
        {
            return "O" + QByteArray ("0x5a ").repeated (1024);
        }
        const QMap<QByteArray, QByteArray> responses {{"read_memory 0x20001400 8 1", "O0x7f"},        {"read_memory 0x20000004 32 1", "Eread denied"},
                                                      {"read_memory 0x20000008 8 1", "O0x100"},       {"read_memory 0x2000000c 32 2", "O0x1"},
                                                      {"read_memory 0x20000020 32 1", "malformed"},   {"read_memory 0xe000edfc 32 1", "O0x1"},
                                                      {"read_memory 0xe000ed08 32 1", "O0x08000000"}, {"read_memory 0x800000c 32 1", "O0x08000101"}};
        if (responses.contains (command))
        {
            return responses.value (command);
        }
        if (!halted)
        {
            return "Etarget running";
        }
        if (command.startsWith ("get_reg {"))
        {
            return "Or0 " + r0 +
                   " r1 0x1 r2 0x2 r3 0x3 r4 0x4 r5 0x5 r6 0x6 r7 0x7 r8 0x8 r9 0x9 r10 0xa r11 0xb r12 0xc "
                   "sp 0x20001000 lr 0x08000201 pc 0x08000300 xpsr 0x01000000 msp 0x20001000 psp 0x20002000";
        }
        if (command.startsWith ("reg r0 "))
        {
            r0 = command.split (' ').last ();
            return "O";
        }
        if (command.startsWith ("mww 0x20000000 "))
        {
            word = command.split (' ').last ();
            return "O";
        }
        if (command.startsWith ("bp ") || command.startsWith ("wp ") || command.startsWith ("rbp ") || command.startsWith ("rwp ") ||
            command.startsWith ("cortex_m vector_catch "))
        {
            return "O";
        }
        return "Eunexpected command " + command;
    }
};

/*!
 * \brief Запускает локальный сервер в отдельном экземпляре теста.
 * \param args Порт, метка и путь к журналу, переданные из DebugSession.
 * \return Код завершения дочернего процесса.
 */
static int
simulate (const QStringList& args)
{
    const auto marker = args.value (3).toUtf8 ();
    QTcpServer server;
    QFile trace (args.value (4));
    if (marker.isEmpty () || !trace.open (QIODevice::WriteOnly | QIODevice::NewOnly) || !server.listen (QHostAddress::LocalHost, args.value (2).toUShort ()))
    {
        return 2;
    }
    QTextStream (stdout) << marker << "READY" << Qt::endl;
    if (!server.waitForNewConnection (5000))
    {
        return 3;
    }
    auto* socket = server.nextPendingConnection ();
    socket->setSocketOption (QAbstractSocket::LowDelayOption, 1);
    Machine machine;
    QByteArray buffer;
    while (socket->state () == QAbstractSocket::ConnectedState)
    {
        if (!socket->bytesAvailable () && !socket->waitForReadyRead (5000))
        {
            return 4;
        }
        buffer += socket->readAll ();
        while (buffer.contains ('\x1a'))
        {
            const auto stop = buffer.indexOf ('\x1a');
            const auto frame = buffer.left (stop);
            buffer.remove (0, stop + 1);
            if (frame == "shutdown")
            {
                trace.write ("shutdown\n");
                return 0;
            }
            if (!frame.startsWith ("if {[catch {\n") || !frame.contains ("\n} fl_result]}"))
            {
                return 5;
            }
            const auto command = frame.split ('\n').at (1);
            trace.write (command + '\n');
            const auto reply = machine.reply (command, marker);
            if (command == "set fl_session" || reply.size () > 100)
            {
                /* Отправляем начало ответа до остатка и терминатора. */
                socket->write (reply.left (3));
                socket->flush ();
                QThread::msleep (15);
                socket->write (reply.mid (3));
            }
            else
            {
                socket->write (reply);
            }
            socket->write ("\x1a");
            socket->flush ();
        }
    }
    return 6;
}

/*!
 * \brief Прерывает сценарий с сообщением о первой несовместимости.
 * \param condition Выполненное условие.
 * \param detail Описание проверяемого результата.
 */
static void
check (bool condition, const QString& detail)
{
    if (!condition)
    {
        throw std::runtime_error (detail.toStdString ());
    }
}

/*!
 * \brief Обрабатывает доставленные в главный поток ответы с ограниченным временем ожидания.
 * \param ready Условие завершения.
 */
static void
waitUntil (const std::function<bool ()>& ready)
{
    QElapsedTimer timer;
    timer.start ();
    while (!ready ())
    {
        check (timer.elapsed () < 8000, "No callback within timeout");
        QCoreApplication::processEvents ();
        QThread::msleep (1);
    }
}

/*!
 * \brief Проверяет обмен, защиту записей, переключение состояния и восстановление аппаратных точек.
 * \param hla Проверка перехвата через вектор вместо Vector Catch.
 */
static void
exercise (bool hla)
{
    QTemporaryDir directory;
    check (directory.isValid (), "Temporary directory");
    const auto path = directory.filePath ("commands.log");
    bool finished = false;
    QString finalError;
    bool ready = false;
    QString error;
    QByteArray bytes;
    DebugLink::Registers values;
    QString description;
    DebugSession session;
    auto& link = session.link;
    link.target["ram"] = QJsonArray {QJsonObject {{"base", "0x20000000"}, {"size", 8192}}};
    session.finished = [&] (QString message)
    {
        finished = true;
        finalError = message;
    };
    const auto done = [&] (QString message)
    {
        error = message;
        ready = true;
    };
    const auto data = [&] (QByteArray payload, QString message)
    {
        bytes = payload;
        done (message);
    };
    const auto text = [&] (QString payload, QString message)
    {
        description = payload;
        done (message);
    };
    const auto registers = [&] (DebugLink::Registers result, QString message)
    {
        values = result;
        done (message);
    };
    const auto expect = [&] (bool success, const QString& action)
    {
        waitUntil ([&] { return ready || finished; });
        check (ready && success == error.isEmpty (), action + " / " + error + " " + finalError);
        ready = false;
    };

    session.start ({{"trace", path}, {"hla", hla}});
    waitUntil ([&] { return link.online || finished; });
    check (session.busy () && link.online && !link.halted, "Attach without reset " + finalError);
    const auto word = QByteArray::fromHex ("efbeadde");
    link.write (0x20000000, word, 32, done);
    expect (false, "Write while running");
    session.control ("halt", done);
    expect (true, "Halt");
    waitUntil ([&] { return link.halted; });
    link.registers (registers);
    expect (true, "Registers");
    check (values.size () == 19 && values["r0"] == 0x12345678 && values["pc"] == 0x08000300, "Initial register values");
    link.disassemble (values["pc"] | 1, 2, text);
    expect (true, "Thumb instructions without OpenOCD disassembly");
    check (description.contains ("0x08000300") && description.contains ("movs") && description.contains ("bx lr"), "Thumb byte order and alignment");
    link.setRegister ("r0", 0x76543210, done);
    expect (true, "Set r0");
    link.registers (registers);
    expect (true, "Read r0");
    check (values["r0"] == 0x76543210, "Register round trip");
    link.write (0x08000000, word, 32, done);
    expect (false, "Flash write denied");
    link.write (0x20000000, word, 32, done);
    expect (true, "RAM write");
    link.read (0x20000000, 4, 32, data);
    expect (true, "RAM read");
    check (bytes == word, "RAM byte order");
    link.read (0x20000004, 4, 32, data);
    expect (false, "Tcl failure");
    check (bytes.isEmpty () && error.contains ("read denied"), "Tcl error text");
    link.read (0x20000008, 1, 8, data);
    expect (false, "Too wide value");
    link.read (0x2000000c, 8, 32, data);
    expect (false, "Short response");
    link.read (0x20001000, 1025, 8, data);
    expect (true, "Split response after errors");
    check (bytes == QByteArray (1024, '\x5a') + '\x7f', "Joining memory chunks");
    session.control ("step", done);
    expect (true, "Step");
    waitUntil ([&] { return link.reason == "single-step"; });
    session.control ("reset halt", done);
    expect (true, "Reset halt");
    waitUntil ([&] { return link.halted && link.reason == "debug-request"; });
    session.point (0x08000300, 0, true, done);
    expect (true, "Instruction breakpoint");
    session.point (0x20000000, 4, true, done);
    expect (true, "Write watchpoint");
    session.point (0x20000000, 4, true, done);
    expect (false, "Duplicate point");
    session.point (0x08000400, 0, true, done);
    expect (true, "Second instruction breakpoint");
    session.point (0x08000400, 0, false, done);
    expect (true, "Manual breakpoint removal");
    session.catchFault (true, text);
    expect (true, "Intercept HardFault");
    check (description.contains (hla ? "08000100" : "Vector Catch"), "HardFault implementation");
    session.control ("resume", done);
    expect (true, "Resume");
    waitUntil ([&] { return !link.halted; });
    session.stop ();
    waitUntil ([&] { return finished; });
    check (!session.busy () && !link.online && finalError.isEmpty (), "Detach " + finalError);
    QFile trace (path);
    check (trace.open (QIODevice::ReadOnly), "Read mock trace");
    const auto lines = trace.readAll ().split ('\n');
    check (lines.count ("mww 0x20000000 0xdeadbeef") == 1 && lines.count ("reset halt") == 1, "No extra writes or resets");
    for (const auto& command : lines)
    {
        check (!command.startsWith ("mw") || command == "mww 0x20000000 0xdeadbeef", "Unexpected memory write");
    }
    check (lines.contains ("bp 0x8000300 2 hw") && lines.count ("wp 0x20000000 4 w") == 1, "Hardware points");
    check (lines.contains (hla ? "bp 0x08000100 2 hw" : "cortex_m vector_catch reset hard_err"), "Enable HardFault");
    const auto detach = lines.indexOf ("halt 800");
    check (lines.count ("rbp 0x8000400") == 1 && lines.indexOf ("rbp 0x8000400") < detach, "No double removal");
    check (detach >= 0 && lines.indexOf ("rbp 0x8000300") > detach && lines.indexOf ("rwp 0x20000000") > detach, "Cleanup breakpoints");
    check (lines.indexOf (hla ? "rbp 0x08000100" : "cortex_m vector_catch reset") > detach, "Restore HardFault");
    check (lines.lastIndexOf ("resume") > detach && lines.indexOf ("shutdown") > lines.lastIndexOf ("resume"), "Restore running state");

    finished = false;
    session.start ({{"trace", directory.filePath ("invalid.log")}});
    waitUntil ([&] { return link.online || finished; });
    check (link.online, "Reconnect");
    link.read (0x20000020, 4, 32, data);
    expect (false, "Malformed frame");
    waitUntil ([&] { return finished; });
    check (!finalError.isEmpty () && !session.busy () && !link.online, "Fatal transport error");
}

/*!
 * \brief Запускает тест или изолированный сервер дочернего процесса.
 * \param argc Число аргументов.
 * \param argv Аргументы процесса.
 * \return Ноль при успешном завершении.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    if (app.arguments ().value (1) == "--mock-server")
    {
        return simulate (app.arguments ());
    }
    try
    {
        exercise (false);
        exercise (true);
    }
    catch (const std::exception& error)
    {
        QTextStream (stderr) << error.what () << Qt::endl;
        return 1;
    }
    return 0;
}
