/*!
 * \file core.h
 * \brief Общий интерфейс приложения и консольной утилиты.
 * \version 0.9.0
 * \date 2026-12-29
 */

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <atomic>
#include <functional>

using LogSink = std::function<void (const QString&)>; /*!< Приёмник строк журнала OpenOCD. */

/*!
 * \brief Получает геометрию основной Flash с подключённой платы до сохранения карты МК.
 * \param request Параметры адаптера, транспорта и сборки.
 * \param target Новый или существующий профиль контроллера.
 * \param log Приёмник сообщений.
 * \param canceled Признак отмены.
 * \return Проверенная геометрия для предварительного просмотра либо поле error.
 */
QJsonObject
readBoardMap (const QJsonObject& request, const QJsonObject& target, const LogSink& log, const std::atomic_bool& canceled);
using ProbeOperation = std::function<QJsonObject (const QJsonObject&, const LogSink&, const std::atomic_bool&)>; /*!< Работа с занятым адаптером. */

/*!
 * \brief Удерживает блокировку проверенного адаптера до завершения операции.
 * \param request Описание действия, адаптера и платы.
 * \param log Приёмник журнала.
 * \param canceled Признак отмены.
 * \param operation Операция с уже настроенным адаптером.
 * \return Итог выполнения или причина отказа.
 */
QJsonObject
withProbe (const QJsonObject& request, const LogSink& log, const std::atomic_bool& canceled, const ProbeOperation& operation);

/*!
 * \brief Готовит проверенные команды запуска длительного сеанса без сброса.
 * \param job Профиль из withProbe.
 * \param port Локальный порт Tcl.
 * \param marker Уникальная метка готовности.
 * \return Аргументы OpenOCD или пустой список при ошибке проверки.
 */
QStringList
debugArguments (const QJsonObject& job, quint16 port, const QString& marker);

/*!
 * \brief Выбирает заводской каталог из комплекта или из встроенных ресурсов.
 * \return Путь к файлу профилей для ядра и редактора настроек.
 */
QString
catalogPath ();

/*!
 * \brief Читает поставляемые и пользовательские профили.
 * \return Каталоги программаторов, микроконтроллеров и сборок OpenOCD.
 */
QJsonObject
catalog ();

/*!
 * \brief Проверяет отсутствие пересечений и согласованность размеров памяти.
 * \param target Профиль микроконтроллера.
 * \param ru Выбор русского языка диагностики.
 * \return Описание ошибки либо пустая строка для корректной карты.
 */
QString
validateMemoryMap (const QJsonObject& target, bool ru);

/*!
 * \brief Находит доступные USB-программаторы.
 * \param profiles Описания USB-идентификаторов поддерживаемых программаторов.
 * \return Список подключённых экземпляров.
 */
QJsonArray
discoverProbes (const QJsonArray& profiles);

/*!
 * \brief Подбирает сборку и программатор, выполняет задачу под блокировкой.
 * \param request Параметры выбранного устройства и действия.
 * \param log Приёмник журнала выполнения.
 * \param canceled Признак отмены операции.
 * \return Итог операции и диагностические данные.
 */
QJsonObject
runJob (const QJsonObject& request, const LogSink& log, const std::atomic_bool& canceled);

/*!
 * \brief Выполняет подготовленный сценарий OpenOCD.
 * \param job Проверенные параметры сеанса.
 * \param log Приёмник журнала выполнения.
 * \param canceled Признак отмены операции.
 * \return Результат выполнения с кодом и сообщением.
 */
QJsonObject
executeOpenOcd (const QJsonObject& job, const LogSink& log, const std::atomic_bool& canceled);
