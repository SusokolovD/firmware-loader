/*!
 * \file debugsession.h
 * \brief Длительное соединение с единственным выбранным адаптером.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once
#include "debuglink.h"
#include "core.h"
#include <QMutex>
#include <QQueue>
#include <QThread>
#include <QWaitCondition>

class DebugRpc;

/*!
 * \class DebugSession
 * \brief Сериализует обмен в отдельном потоке и возвращает ответы в поток владельца.
 */
class DebugSession final: public QObject
{
public:
    /*!
     * \brief Связывает операции панелей с очередью.
     * \param parent Владелец соединения.
     */
    explicit DebugSession (QObject* parent = nullptr);
    /*! \brief Завершает рабочий поток до освобождения памяти. */
    ~DebugSession () override;
    /*!
     * \brief Подключается без сброса.
     * \param request Профиль платы из проекта.
     */
    void start (QJsonObject request);
    /*! \brief Прерывает опрос и удаляет собственные точки. */
    void stop ();
    /*!
     * \brief Проверяет занятость адаптера, включая запуск и отключение.
     * \return Признак работающего потока.
     */
    bool busy () const;
    /*!
     * \brief Выполняет разрешённую команду управления ядром.
     * \param operation halt, resume, step, reset halt или poll.
     * \param done Ответ после уточнения состояния.
     */
    void control (QString operation, DebugLink::Done done);
    /*!
     * \brief Устанавливает либо снимает аппаратную точку по адресу.
     * \param address Адрес инструкции или данных.
     * \param width Ноль для инструкции, иначе длина в байтах.
     * \param enable Признак установки.
     * \param done Результат.
     */
    void point (quint32 address, int width, bool enable, DebugLink::Done done);
    /*!
     * \brief Включает перехват HardFault или восстанавливает прежнее состояние.
     * \param enable Включение перехвата.
     * \param done Результат и описание выбранного способа.
     */
    void catchFault (bool enable, DebugLink::Text done);
    DebugLink link; /*!< Интерфейс панелей. */
    std::function<void ()> changed; /*!< Оповещение о новом состоянии ядра. */
    DebugLink::Done finished; /*!< Завершение сессии с необязательным сообщением об ошибке. */

private:
    using Task = std::function<void (DebugRpc&)>; /*!< Один запрос в контексте процесса OpenOCD. */
    /*!
     * \brief Добавляет задачу в очередь с ограничением размера.
     * \param task Работа с каналом.
     * \return Запрос принят.
     */
    bool enqueue (Task task);
    /*!
     * \brief Выполняет цикл сеанса под блокировкой.
     * \param job Полный профиль OpenOCD.
     * \param log Приёмник диагностики.
     * \return Результат для withProbe.
     */
    QJsonObject serve (const QJsonObject& job, const LogSink& log);
    /*!
     * \brief Копирует сообщение в основной поток.
     * \param callback Обработчик GUI.
     */
    void post (std::function<void ()> callback);
    QThread* thread = nullptr; /*!< Поток с блокирующим вводом и выводом. */
    QQueue<Task> queue; /*!< Запросы в порядке поступления. */
    QMutex mutex; /*!< Защита очереди. */
    QWaitCondition wake; /*!< Прерываемый интервал опроса. */
    std::atomic_bool canceled = false; /*!< Признак отключения. */
};
