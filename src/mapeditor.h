/*!
 * \file mapeditor.h
 * \brief Редактор физических секторов Flash и отображаемых страниц ОЗУ.
 * \version 0.9.0
 * \date 2026-12-29
 */

#pragma once

#include <QJsonObject>

class QWidget;

/*!
 * \brief Полностью заменяет геометрию памяти в профиле.
 * \param target Исходный профиль МК.
 * \param map Полная новая карта.
 * \return Профиль без устаревших полей карты.
 */
QJsonObject
withMemoryMap (QJsonObject target, const QJsonObject& map);

/*!
 * \brief Показывает табличный редактор памяти выбранного контроллера.
 * \param parent Окно настроек или импорта профиля.
 * \param target Профиль с текущей картой.
 * \param ru Выбор русского языка.
 * \return Только поля проверенной карты либо пустой объект при отмене.
 */
QJsonObject
editMemoryMap (QWidget* parent, const QJsonObject& target, bool ru);
