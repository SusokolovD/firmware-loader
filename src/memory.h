/*!
 * \file memory.h
 * \brief Операции расширенного режима с адресными диапазонами памяти.
 * \version 0.9.0
 * \date 2026-12-29
 */
#pragma once

#include <QDir>
#include <QJsonObject>

/*!
 * \struct MemoryOperation
 * \brief Проверенный запрос и данные обмена с одной остановленной целью OpenOCD.
 */
struct MemoryOperation
{
    bool ru = false; /*!< Выбор русского языка диагностики. */
    QString action; /*!< Чтение, сравнение, запись или стирание. */
    QString region; /*!< Тип памяти из запроса. */
    quint64 address = 0; /*!< Начальный адрес данных пользователя. */
    int length = 0; /*!< Размер данных пользователя в байтах. */
    quint64 start = 0; /*!< Начало полного диапазона передачи. */
    int count = 0; /*!< Размер передачи с учётом соседних байтов. */
    bool envm = false; /*!< Запись страниц eNVM без отдельного стирания. */
    bool prepared = false; /*!< Разрешение на запись передано процессу. */
    QByteArray expected; /*!< Ожидаемые данные для сравнения с контрольным чтением. */
    QJsonObject details; /*!< Адреса и номера страниц для результата и предварительного просмотра. */

    /*!
     * \brief Проверяет запрос, геометрию памяти и входной файл.
     * \param job Параметры цели и операции.
     * \return Сообщение об ошибке или пустая строка.
     */
    QString prepare (const QJsonObject& job);

    /*!
     * \brief Составляет последовательность команд с остановом ядра.
     * \param setSpeed Восстановление заданной частоты после инициализации платы.
     * \return Проверенные команды Jim Tcl.
     */
    QStringList commands (const QString& setSpeed) const;

    /*!
     * \brief Публикует полный образ после чтения исходного содержимого секторов.
     * \param directory Временная папка рабочей сессии.
     * \return Сообщение об ошибке или пустая строка.
     */
    QString publish (const QDir& directory);

    /*!
     * \brief Проверяет результат обратным чтением и формирует данные для просмотра.
     * \param directory Временная папка рабочей сессии.
     * \return Сообщение об ошибке или пустая строка.
     */
    QString finish (const QDir& directory);
};

/*!
 * \brief Проверяет границы доступных приложению страниц eNVM.
 * \param job Профиль A2F с размером прикладной области.
 * \return Доступное число байтов либо ноль при ошибке.
 */
int
writableEnvm (const QJsonObject& job);
