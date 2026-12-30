/*!
 * \file mapeditor.h
 * \brief Редактор физических секторов Flash и отображаемых страниц ОЗУ.
 * \version 0.10.0
 * \date 2026-12-30
 */

#pragma once

#include <QJsonObject>
#include <QStringList>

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
 * \param scriptDirs Дополнительные каталоги CFG из ещё не сохранённых настроек.
 * \return Только поля проверенной карты либо пустой объект при отмене.
 */
QJsonObject
editMemoryMap (QWidget* parent, const QJsonObject& target, bool ru, const QStringList& scriptDirs = {});
