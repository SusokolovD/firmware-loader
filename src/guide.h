/*!
 * \file guide.h
 * \brief Встроенная справка Firmware Loader.
 * \version 0.9.0
 * \date 2026-12-29
 */
#pragma once

class QWidget;

/*!
 * \brief Открывает иллюстрированную справку рядом с рабочим окном.
 * \param parent Окно приложения, которому принадлежит справка.
 * \param ru Выбор русского языка вместо английского.
 */
void
showGuide (QWidget* parent, bool ru);
