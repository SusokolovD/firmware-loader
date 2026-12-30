/*!
 * \file mapimport.h
 * \brief Извлечение проверяемых параметров памяти для предварительного просмотра.
 * \version 0.10.0
 * \date 2026-12-30
 */
#pragma once

#include <QJsonObject>
#include <QString>

/*!
 * \brief Читает объявления памяти из CFG без исполнения команд Tcl.
 * \param path Путь к файлу OpenOCD.
 * \param id Точный идентификатор МК в таблице параметров.
 * \param ru Выбор русского языка диагностики.
 * \return Известные поля карты и note либо описание отказа в error.
 */
QJsonObject
mapFromCfg (const QString& path, const QString& id, bool ru);

/*!
 * \brief Проверяет полноту и непрерывность секторов в ответе OpenOCD.
 * \param report Вывод flash info для банка 0.
 * \param ru Выбор русского языка диагностики.
 * \return Геометрия подтверждённого банка и note либо описание отказа в error.
 */
QJsonObject
mapFromFlashInfo (const QString& report, bool ru);
