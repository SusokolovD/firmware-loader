/*!
 * \file thumb.h
 * \brief Локальный дизассемблер Thumb для Cortex-M.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once

#include <QByteArray>
#include <QString>

/*!
 * \brief Декодирует снимок кода Thumb и Thumb-2 без доступа к отладчику.
 * \param address Адрес первой инструкции, младший бит Thumb игнорируется.
 * \param bytes Код в порядке возрастания адресов.
 * \param count Предельное число инструкций, от 1 до 256.
 * \return Строки адреса, кода и мнемоники в формате панели либо пустая строка.
 */
QString
thumbInstructions (quint32 address, QByteArray bytes, int count);
