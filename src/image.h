/*!
 * \file image.h
 * \brief Проверка образов перед передачей в OpenOCD.
 * \version 0.9.0
 * \date 2026-12-29
 */
#pragma once

#include <QByteArray>
#include <QJsonObject>

/*!
 * \struct FirmwareImage
 * \brief Снимок файла, прошедшего проверку формата и диапазона адресов.
 */
struct FirmwareImage
{
    QByteArray data; /*!< Исходные байты файла. */
    QString name; /*!< Имя копии внутри рабочего каталога OpenOCD. */
    QString offset; /*!< Адрес начала для BIN. */
    quint64 bytes = 0; /*!< Размер полезных данных без записей формата HEX. */
};

/*!
 * \brief Загружает и проверяет непустой образ BIN или Intel HEX.
 * \param job Параметры файла и доступной флеш-памяти.
 * \param image Проверенный снимок файла.
 * \return Текст ошибки либо пустая строка при успехе.
 */
QString
loadImage (const QJsonObject& job, FirmwareImage& image);
