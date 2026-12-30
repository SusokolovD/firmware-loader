/*!
 * \file settings.h
 * \brief Окно локальных профилей и сборок OpenOCD.
 * \version 0.10.0
 * \date 2026-12-30
 */

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

class QWidget;

/*!
 * \brief Создаёт профиль микроконтроллера и открывает редактор его карты памяти.
 * \param parent Владелец диалога.
 * \param ids Занятые идентификаторы МК.
 * \param probes Доступные профили программаторов.
 * \param scripts Каталоги scripts настроенных сборок.
 * \param ru Выбор русского языка.
 * \return Проверенный профиль или пустой объект при отмене.
 */
QJsonObject
newTarget (QWidget* parent, const QSet<QString>& ids, const QJsonArray& probes, const QStringList& scripts, bool ru);

/*!
 * \brief Открывает редактор конфигурации рядом с программой.
 * \param parent Владелец модального окна.
 * \param ru Выбор русского языка.
 * \return Истина после успешной записи пользовательского каталога.
 */
bool
editSettings (QWidget* parent, bool ru);
