/*!
 * \file settings.h
 * \brief Окно локальных профилей и сборок OpenOCD.
 * \version 0.9.0
 * \date 2026-12-29
 */

#pragma once

class QWidget;

/*!
 * \brief Открывает редактор конфигурации рядом с программой.
 * \param parent Владелец модального окна.
 * \param ru Выбор русского языка.
 * \return Истина после успешной записи пользовательского каталога.
 */
bool
editSettings (QWidget* parent, bool ru);
