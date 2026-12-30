/*!
 * \file debugsession.cpp
 * \brief Последовательный обмен с локальным Tcl RPC OpenOCD для Cortex-M.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "debugsession.h"
#include "thumb.h"
#include <QElapsedTimer>
#include <QProcess>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>

/*!
 * \struct DebugRpc
 * \brief Соединение живёт только в одном рабочем потоке.
 */
struct DebugRpc
{
    QProcess process; /*!< Единственный дочерний процесс. */
    QTcpSocket socket; /*!< Локальное соединение с Tcl. */
    LogSink log; /*!< Журнал. */
    const std::atomic_bool& canceled; /*!< Запрос отключения. */
    bool legacy; /*!< Поддержка старого синтаксиса SoftConsole. */
    bool hla; /*!< Режим старого ST-Link. */
    bool ru; /*!< Язык ошибок. */
    bool failed = false; /*!< Нарушена синхронизация потока. */
    bool halted = false; /*!< Последнее проверенное состояние. */
    bool cleanup = false; /*!< Идёт освобождение точек. */
    bool refresh = true; /*!< Нужно оповестить панели. */
    QString reason; /*!< Последняя причина остановки. */
    QString error; /*!< Причина отказа в последней команде. */
    QMap<quint32, int> points; /*!< Собственные аппаратные точки. */
    QString restore; /*!< Восстановление перехвата HardFault. */
    quint32 handler = 0; /*!< Адрес точки на входе в HardFault. */

    /*!
     * \brief Инициализирует параметры адаптера.
     * \param job Проверенный профиль.
     * \param sink Приёмник сообщений.
     * \param stop Признак остановки.
     */
    DebugRpc (const QJsonObject& job, LogSink sink, const std::atomic_bool& stop)
        : log (sink), canceled (stop), legacy (job["legacy"].toBool ()), hla (job["hla"].toBool ()), ru (job["ru"].toBool ())
    {
    }

    /*!
     * \brief Выполняет команду с одним ответом и проверкой catch.
     * \param command Внутренний сценарий без пользовательского текста.
     * \return Тело ответа.
     */
    QString call (const QString& command);
    /*!
     * \brief Читает последовательность слов в порядке little-endian.
     * \param address Начало чтения.
     * \param length Размер в байтах.
     * \param width Ширина доступа.
     * \return Сырые байты или пустой массив при ошибке.
     */
    QByteArray read (quint32 address, int length, int width);
    /*!
     * \brief Читает подтверждённое состояние ядра.
     * \return Состояние доступно.
     */
    bool poll ();
    /*!
     * \brief Проверяет остановку перед любыми изменениями.
     * \return Ядро остановлено.
     */
    bool requireHalt ();
    /*!
     * \brief Меняет способ перехвата с учётом возможностей адаптера.
     * \param enable Требуемое состояние.
     * \return Описание перехвата.
     */
    QString intercept (bool enable);
    /*! \brief Отключает точки и закрывает процесс без команды сброса. */
    void close ();
};

QString
DebugRpc::call (const QString& command)
{
    if (failed)
    {
        return {};
    }
    if (!cleanup && canceled.load ())
    {
        error = ru ? "Отключение от платы" : "Detaching from target";
        return {};
    }
    error.clear ();
    const QByteArray frame = ("if {[catch {\n" + command + "\n} fl_result]} {set fl_reply E$fl_result} else {set fl_reply O$fl_result}").toUtf8 () + '\x1a';
    QElapsedTimer timer;
    timer.start ();
    QByteArray data;
    if (socket.write (frame) == frame.size ())
    {
        socket.flush ();
        while (timer.elapsed () < (cleanup ? 1200 : 5000) && data.size () < 1024 * 1024)
        {
            /* При пакетном чтении ответ Tcl дублируется в канале журнала и может заполнить буфер процесса. */
            process.waitForReadyRead (0);
            process.readAll ();
            if (socket.bytesAvailable () || socket.waitForReadyRead (60))
            {
                data += socket.readAll ();
                if (data.endsWith ('\x1a'))
                {
                    data.chop (1);
                    const QString payload = QString::fromUtf8 (data.sliced (qMin (qsizetype (1), data.size ()))).trimmed ();
                    if (data.startsWith ('O'))
                    {
                        return payload;
                    }
                    if (data.startsWith ('E'))
                    {
                        error = payload.isEmpty () ? "OpenOCD RPC error" : payload;
                        return {};
                    }
                    break;
                }
            }
            if (socket.state () == QAbstractSocket::UnconnectedState)
            {
                break;
            }
        }
    }
    failed = true;
    error = ru ? "Нет ответа Tcl от OpenOCD" : "No Tcl response from OpenOCD";
    return {};
}

bool
DebugRpc::poll ()
{
    const auto state = call ("poll; [target current] curstate");
    if (state != "halted" && state != "running" && state != "debug-running")
    {
        if (error.isEmpty ())
        {
            error = (ru ? "Неизвестное состояние ядра " : "Unknown target state ") + state;
        }
        return false;
    }
    const bool stopped = state == "halted";
    QString why;
    if (stopped)
    {
        why = call ("if {[catch {debug_reason} fl_why]} {set fl_why halted}; set fl_why");
        if (!error.isEmpty ())
        {
            return false;
        }
    }
    refresh |= halted != stopped || reason != why;
    reason = why;
    halted = stopped;
    return true;
}

bool
DebugRpc::requireHalt ()
{
    if (!poll ())
    {
        return false;
    }
    if (!halted)
    {
        error = ru ? "Сначала остановите ядро" : "Halt the core first";
    }
    return halted;
}

QByteArray
DebugRpc::read (quint32 address, int length, int width)
{
    QByteArray result;
    const int stride = width / 8;
    if ((width != 8 && width != 16 && width != 32) || length <= 0 || length > 1024 * 1024 || address % stride || length % stride ||
        quint64 (address) + length > 0x100000000ULL)
    {
        error = ru ? "Проверьте длину и выравнивание" : "Invalid length or alignment";
        return {};
    }
    result.reserve (length);
    while (result.size () < length)
    {
        if (canceled.load ())
        {
            error = ru ? "Отключение" : "Disconnecting";
            return {};
        }
        const int count = qMin (1024, (length - int (result.size ())) / stride);
        const auto location = QString ("0x%1").arg (address + result.size (), 0, 16);
        const auto code =
            legacy ? QString ("mem2array fl_buf %1 %2 %3; set fl_list {}; for {set i 0} {$i < %3} {incr i} {lappend fl_list $fl_buf($i)}; set fl_list")
                         .arg (width)
                         .arg (location)
                         .arg (count)
                   : QString ("read_memory %1 %2 %3").arg (location).arg (width).arg (count);
        const auto words = call (code).simplified ().split (' ', Qt::SkipEmptyParts);
        if (!error.isEmpty ())
        {
            return {};
        }
        if (words.size () != count)
        {
            error = ru ? "Неполный ответ при чтении" : "Short memory read";
            return {};
        }
        for (const auto& token : words)
        {
            bool ok = false;
            const quint32 value = token.toUInt (&ok, 0);
            if (!ok || (stride < 4 && (value >> width)))
            {
                error = ru ? "Повреждён ответ памяти" : "Invalid memory response";
                return {};
            }
            const quint32 raw = qToLittleEndian (value);
            result.append (reinterpret_cast<const char*> (&raw), stride);
        }
    }
    return result;
}

QString
DebugRpc::intercept (bool enable)
{
    if (!enable)
    {
        if (!restore.isEmpty ())
        {
            call (restore);
            if (error.isEmpty ())
            {
                restore.clear ();
                handler = 0;
            }
        }
        return {};
    }
    if (!restore.isEmpty ())
    {
        error = ru ? "Перехват уже включён" : "Already enabled";
        return {};
    }
    if (!hla && !legacy)
    {
        const auto bytes = read (0xe000edfc, 4, 32);
        if (bytes.size () != 4)
        {
            return {};
        }
        const quint32 bits = qFromLittleEndian<quint32> (bytes.constData ());
        const QMap<int, QString> names {{0, "reset"},     {4, "mm_err"},  {5, "nocp_err"}, {6, "chk_err"},
                                        {7, "state_err"}, {8, "bus_err"}, {9, "irq_err"},  {10, "hard_err"}};
        QStringList flags;
        for (auto it = names.cbegin (); it != names.cend (); ++it)
        {
            if (bits & (1u << it.key ()))
            {
                flags << it.value ();
            }
        }
        const QString command = "cortex_m vector_catch ";
        const QString original = flags.isEmpty () ? "none" : flags.join (' ');
        if (!flags.contains ("hard_err"))
        {
            flags << "hard_err";
        }
        call (command + flags.join (' '));
        if (error.isEmpty ())
        {
            restore = command + original;
            return "HardFault · Vector Catch";
        }
        if (failed)
        {
            return {};
        }
    }
    const auto vtor = read (0xe000ed08, 4, 32);
    if (vtor.size () != 4)
    {
        return {};
    }
    const auto vector = read ((qFromLittleEndian<quint32> (vtor.constData ()) & 0xffffff80u) + 12, 4, 32);
    if (vector.size () != 4)
    {
        return {};
    }
    const auto value = qFromLittleEndian<quint32> (vector.constData ());
    if (!(value & 1) || value == 0xffffffffu || value == 1 || points.contains (value - 1))
    {
        error = ru ? "Недоступен вектор HardFault или точка уже занята" : "Invalid HardFault vector or breakpoint already in use";
        return {};
    }
    const auto address = QString ("0x%1").arg (value - 1, 8, 16, QChar ('0'));
    call ("bp " + address + " 2 hw");
    if (error.isEmpty ())
    {
        handler = value - 1;
        restore = "rbp " + address;
        return "HardFault · HW " + address;
    }
    return {};
}

void
DebugRpc::close ()
{
    cleanup = true;
    if ((!points.isEmpty () || !restore.isEmpty ()) && !failed)
    {
        bool resume = false;
        if (poll () && !halted)
        {
            call ("halt 800");
            resume = error.isEmpty ();
        }
        if (requireHalt ())
        {
            intercept (false);
            if (!error.isEmpty ())
            {
                log (error);
            }
            for (auto it = points.cbegin (); it != points.cend (); ++it)
            {
                call (QString (it.value () ? "rwp 0x%1" : "rbp 0x%1").arg (it.key (), 0, 16));
                if (!error.isEmpty ())
                {
                    log (error);
                }
            }
            if (resume)
            {
                call ("resume");
            }
        }
        if (!error.isEmpty ())
        {
            log (error);
        }
    }
    if (socket.state () == QAbstractSocket::ConnectedState)
    {
        socket.write ("shutdown\x1a");
        socket.flush ();
    }
    if (process.state () != QProcess::NotRunning && !process.waitForFinished (1000))
    {
        process.kill ();
        process.waitForFinished (1000);
    }
}

/*!
 * \brief Проверяет целиком диапазон операции записи без переполнения.
 * \param target Карта выбранного МК.
 * \param address Начало операции.
 * \param length Длина в байтах.
 * \return Разрешён пользовательский диапазон.
 */
static bool
writable (const QJsonObject& target, quint32 address, int length)
{
    const quint64 end = quint64 (address) + length;
    if (address >= 0x40000000 && end <= 0x60000000)
    {
        return true;
    }
    for (const auto& entry : target["ram"].toArray ())
    {
        const auto row = entry.toObject ();
        const quint64 base = row["base"].toString ().toUInt (nullptr, 0);
        if (base <= address && end <= base + row["size"].toInt ())
        {
            return true;
        }
    }
    return false;
}

DebugSession::DebugSession (QObject* parent): QObject (parent)
{
    link.log = [] (QString) {};
    link.read = [this] (quint32 address, int length, int width, DebugLink::Data done)
    {
        if (!enqueue (
                [=, this] (DebugRpc& rpc)
                {
                    const auto data = rpc.read (address, length, width);
                    post ([done, data, error = rpc.error] { done (data, error); });
                }))
        {
            done ({}, "OpenOCD offline / busy");
        }
    };
    link.write = [this] (quint32 address, QByteArray bytes, int width, DebugLink::Done done)
    {
        const int stride = width / 8;
        if ((width != 8 && width != 16 && width != 32) || bytes.size () != stride || address % stride || !writable (link.target, address, stride))
        {
            done ("Invalid write range");
            return;
        }
        bytes.resize (4, 0);
        const auto value = qFromLittleEndian<quint32> (bytes.constData ());
        if (!enqueue (
                [=, this] (DebugRpc& rpc)
                {
                    if (rpc.requireHalt ())
                    {
                        const auto cmd = width == 32 ? "mww" : width == 16 ? "mwh" : "mwb";
                        rpc.call (QString ("%1 0x%2 0x%3").arg (cmd).arg (address, 0, 16).arg (value, 0, 16));
                        rpc.refresh = true;
                    }
                    post ([done, error = rpc.error] { done (error); });
                }))
        {
            done ("OpenOCD offline / busy");
        }
    };
    link.registers = [this] (std::function<void (DebugLink::Registers, QString)> done)
    {
        if (!enqueue (
                [=, this] (DebugRpc& rpc)
                {
                    DebugLink::Registers values;
                    if (rpc.requireHalt ())
                    {
                        const auto text = rpc.legacy ? rpc.call ("capture {reg}")
                                                     : rpc.call ("get_reg {r0 r1 r2 r3 r4 r5 r6 r7 r8 r9 r10 r11 r12 sp lr pc xpsr msp psp}");
                        const QRegularExpression reg (R"(\b(r[0-9]+|sp|lr|pc|xpsr|msp|psp)\s+(?:\(/\d+\):\s*)?(0x[0-9a-f]{1,8})\b)");
                        auto it = reg.globalMatch (text.toLower ());
                        while (it.hasNext ())
                        {
                            const auto match = it.next ();
                            values[match.captured (1)] = match.captured (2).toUInt (nullptr, 16);
                        }
                        if (values.size () < 19 && rpc.error.isEmpty ())
                        {
                            rpc.error = rpc.ru ? "Неполный ответ регистров ядра" : "Incomplete register set";
                        }
                    }
                    post ([done, values, error = rpc.error] { done (values, error); });
                }))
        {
            done ({}, "OpenOCD offline / busy");
        }
    };
    link.setRegister = [this] (QString name, quint32 value, DebugLink::Done done)
    {
        static const QRegularExpression allowed (R"(\A(r[0-9]|r1[0-2]|sp|lr|pc|msp|psp|xpsr)\z)");
        if (!allowed.match (name).hasMatch ())
        {
            done ("Invalid register");
            return;
        }
        if (!enqueue (
                [=, this] (DebugRpc& rpc)
                {
                    if (rpc.requireHalt ())
                    {
                        rpc.call (QString ("reg %1 0x%2").arg (name).arg (value, 0, 16));
                        rpc.refresh = true;
                    }
                    post ([done, error = rpc.error] { done (error); });
                }))
        {
            done ("OpenOCD offline / busy");
        }
    };
    link.disassemble = [this] (quint32 address, int count, DebugLink::Text done)
    {
        if (count < 1 || count > 256 ||
            !enqueue (
                [=, this] (DebugRpc& rpc)
                {
                    const auto data = thumbInstructions (address, rpc.read (address & ~1u, count * 4, 16), count);
                    if (data.isEmpty () && rpc.error.isEmpty ())
                    {
                        rpc.error = rpc.ru ? "Не распознана инструкция Thumb" : "Cannot decode Thumb instruction";
                    }
                    post ([done, data, error = rpc.error] { done (data, error); });
                }))
        {
            done ({}, "OpenOCD offline / busy");
        }
    };
}

DebugSession::~DebugSession ()
{
    stop ();
    if (thread)
    {
        thread->wait ();
    }
}

void
DebugSession::post (std::function<void ()> callback)
{
    QMetaObject::invokeMethod (this, std::move (callback), Qt::QueuedConnection);
}

bool
DebugSession::enqueue (Task task)
{
    QMutexLocker lock (&mutex);
    if (!link.online || canceled.load () || queue.size () >= 256)
    {
        return false;
    }
    queue.enqueue (std::move (task));
    wake.wakeOne ();
    return true;
}

void
DebugSession::control (QString operation, DebugLink::Done done)
{
    static const QStringList commands {"halt", "resume", "step", "reset halt", "poll"};
    if (!commands.contains (operation) || !enqueue (
                                              [=, this] (DebugRpc& rpc)
                                              {
                                                  if ((operation != "resume" && operation != "step") || rpc.requireHalt ())
                                                  {
                                                      rpc.call (operation);
                                                      rpc.refresh = true;
                                                  }
                                                  const auto error = rpc.error;
                                                  rpc.poll ();
                                                  post ([done, error] { done (error); });
                                              }))
    {
        done ("OpenOCD offline / busy");
    }
}

void
DebugSession::point (quint32 address, int width, bool enable, DebugLink::Done done)
{
    if ((width != 0 && width != 1 && width != 2 && width != 4) || address % (width ? width : 2))
    {
        done ("Invalid alignment");
        return;
    }
    if (!enqueue (
            [=, this] (DebugRpc& rpc)
            {
                const QString location = QString (" 0x%1").arg (address, 0, 16);
                if ((enable && (rpc.points.contains (address) || (rpc.handler && address == rpc.handler))) ||
                    (!enable && rpc.points.value (address, -1) != width))
                {
                    rpc.error = rpc.ru ? "Проверьте список точек" : "Check the breakpoint list";
                }
                else if (rpc.requireHalt ())
                {
                    if (enable)
                    {
                        rpc.call (width ? "wp" + location + " " + QString::number (width) + " w" : "bp" + location + " 2 hw");
                        if (rpc.error.isEmpty ())
                        {
                            rpc.points.insert (address, width);
                        }
                    }
                    else
                    {
                        rpc.call ((width ? "rwp" : "rbp") + location);
                        if (rpc.error.isEmpty ())
                        {
                            rpc.points.remove (address);
                        }
                    }
                }
                post ([done, error = rpc.error] { done (error); });
            }))
    {
        done ("OpenOCD offline / busy");
    }
}

void
DebugSession::catchFault (bool enable, DebugLink::Text done)
{
    if (!enqueue (
            [=, this] (DebugRpc& rpc)
            {
                const auto text = rpc.requireHalt () ? rpc.intercept (enable) : QString ();
                post ([done, text, error = rpc.error] { done (text, error); });
            }))
    {
        done ({}, "OpenOCD offline / busy");
    }
}

bool
DebugSession::busy () const
{
    return thread != nullptr;
}

void
DebugSession::stop ()
{
    QMutexLocker lock (&mutex);
    canceled.store (true);
    wake.wakeOne ();
}

void
DebugSession::start (QJsonObject request)
{
    if (busy ())
    {
        return;
    }
    canceled.store (false);
    request["action"] = "debug";
    request["dryRun"] = false;
    request["production"] = false;
    const auto logger = [this] (QString line) { post ([this, line] { link.log (line); }); };
    thread = QThread::create (
        [this, request, logger]
        {
            const auto result = withProbe (request, logger, canceled,
                                           [this] (const QJsonObject& job, const LogSink& log, const std::atomic_bool&) { return serve (job, log); });
            const QString error = canceled.load () ? QString () : result["message"].toString ();
            post (
                [this, error]
                {
                    thread->wait ();
                    thread->deleteLater ();
                    thread = nullptr;
                    queue.clear ();
                    link.online = false;
                    link.halted = false;
                    link.reason.clear ();
                    if (finished)
                    {
                        finished (error);
                    }
                });
        });
    thread->setParent (this);
    thread->start ();
}

QJsonObject
DebugSession::serve (const QJsonObject& job, const LogSink& log)
{
    DebugRpc rpc (job, log, canceled);
    const auto fail = [] (const QString& error) { return QJsonObject {{"ok", false}, {"message", error}, {"code", "connect"}}; };
    QTemporaryDir directory;
    QTcpServer reserve;
    if (!directory.isValid () || !reserve.listen (QHostAddress::LocalHost))
    {
        return fail (rpc.ru ? "Нет временного каталога или свободного порта" : "Cannot allocate a temporary folder or port");
    }
    const quint16 port = reserve.serverPort ();
    const QString marker = "fl" + QUuid::createUuid ().toString (QUuid::Id128);
    auto args = debugArguments (job, port, marker);
    if (args.isEmpty ())
    {
        return fail (rpc.ru ? "Недопустимые параметры сеанса" : "Invalid debug settings");
    }
    args.insert (4, "-c");
    args.insert (5, "set fl_session " + marker);
    rpc.process.setWorkingDirectory (directory.path ());
    rpc.process.setProcessChannelMode (QProcess::MergedChannels);
    reserve.close ();
    if (canceled.load ())
    {
        return fail (rpc.ru ? "Подключение отменено" : "Attach canceled");
    }
    rpc.process.start (job["exe"].toString (), args);
    if (!rpc.process.waitForStarted (4000))
    {
        return fail (rpc.process.errorString ());
    }
    QByteArray output;
    QElapsedTimer timer;
    timer.start ();
    const auto ready = (marker + "READY").toUtf8 ();
    while (!canceled.load () && timer.elapsed () < 12000 && rpc.process.state () != QProcess::NotRunning && output.size () < 256 * 1024)
    {
        rpc.process.waitForReadyRead (80);
        output += rpc.process.readAll ();
        if (output.contains (ready))
        {
            break;
        }
    }
    output += rpc.process.readAll ();
    auto report = QString::fromUtf8 (output).trimmed ();
    const bool identified = report.contains (marker + "ID ");
    report.remove (marker + "READY").remove (marker);
    log (report.trimmed ());
    if (!output.contains (ready) || canceled.load ())
    {
        auto error = fail ((rpc.ru ? "Не удалось подключиться. " : "Attach failed. ") + report.section ('\n', -3).left (500));
        error["requiresHla"] = report.contains ("only supports deprecated HLA", Qt::CaseInsensitive) && !identified;
        rpc.close ();
        return error;
    }
    rpc.socket.connectToHost (QHostAddress::LocalHost, port);
    if (!rpc.socket.waitForConnected (2000) || rpc.call ("set fl_session") != marker)
    {
        rpc.socket.abort ();
        rpc.close ();
        return fail (rpc.ru ? "Не удалось проверить канал Tcl" : "Cannot verify Tcl connection");
    }
    rpc.socket.setSocketOption (QAbstractSocket::LowDelayOption, 1);
    log ((rpc.ru ? "Отладчик подключён · " : "Debugger attached · ") + job["target"].toString () + (rpc.hla ? " · HLA" : ""));
    QString failure;
    QElapsedTimer pollTimer;
    while (!canceled.load ())
    {
        if (!pollTimer.isValid () || pollTimer.elapsed () >= 250 || rpc.refresh)
        {
            if (!rpc.poll ())
            {
                failure = rpc.error;
                break;
            }
            pollTimer.start ();
            if (rpc.refresh)
            {
                rpc.refresh = false;
                post (
                    [this, halted = rpc.halted, reason = rpc.reason]
                    {
                        if (canceled.load ())
                        {
                            return;
                        }
                        link.online = true;
                        link.halted = halted;
                        link.reason = reason;
                        if (changed)
                        {
                            changed ();
                        }
                    });
            }
        }
        Task task;
        {
            QMutexLocker lock (&mutex);
            if (queue.isEmpty () && !canceled.load ())
            {
                wake.wait (&mutex, 100);
            }
            if (!queue.isEmpty () && !canceled.load ())
            {
                task = queue.dequeue ();
            }
        }
        if (task)
        {
            task (rpc);
        }
        rpc.process.waitForReadyRead (0);
        /* В консоли OpenOCD дублирует ответы Tcl, включая содержимое памяти. */
        rpc.process.readAll ();
        if (rpc.failed || rpc.process.state () == QProcess::NotRunning)
        {
            failure = rpc.error.isEmpty () ? "OpenOCD disconnected" : rpc.error;
            break;
        }
    }
    rpc.close ();
    return failure.isEmpty () ? QJsonObject {{"ok", true}} : fail (failure);
}
