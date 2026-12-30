/*!
 * \file elf.h
 * \brief Символы и физические диапазоны образов ELF32 для Cortex-M.
 * \version 0.10.0
 * \date 2026-12-30
 */
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>

/*!
 * \struct ElfSymbol
 * \brief Определённая функция или переменная в адресном пространстве исполнения.
 */
struct ElfSymbol
{
    QString name; /*!< Имя из связанной таблицы строк. */
    quint32 address = 0; /*!< Адрес во время исполнения без признака Thumb у функций. */
    quint32 size = 0; /*!< Размер в байтах, ноль при неизвестной границе. */
    bool function = false; /*!< Признак функции. */
};

/*!
 * \struct ElfSegment
 * \brief Байты образа для сравнения с физическими адресами Flash.
 */
struct ElfSegment
{
    quint32 address = 0; /*!< Начальный физический адрес. */
    QByteArray bytes; /*!< Содержимое файла без неинициализированного хвоста. */
};

/*!
 * \struct ElfImage
 * \brief Разобранный ELF и сведения о полноте возможной проверки.
 */
struct ElfImage
{
    QList<ElfSymbol> symbols; /*!< Символы в порядке возрастания адресов. */
    QList<ElfSegment> segments; /*!< Доступные для проверки диапазоны Flash. */
    int skipped = 0; /*!< Число непустых сегментов, полностью или частично выходящих за карту Flash. */
    QString error; /*!< Причина отказа, при успехе пустая строка. */

    /*!
     * \brief Находит символ по точному адресу или с учётом его известного размера.
     * \param address Адрес в памяти исполнения.
     * \return Имя с необязательным смещением или пустая строка вне символов.
     */
    QString symbol (quint32 address) const;

private:
    QList<quint64> limits; /*!< Максимальный конец диапазона среди символов до текущего включительно. */
    friend ElfImage parseElf (const QByteArray&, const QJsonObject&, bool);
};

/*!
 * \brief Разбирает исполняемый образ ARM ELF32 с порядком байтов little-endian.
 * \param data Содержимое ELF.
 * \param target Профиль контроллера с полями base и size для физической Flash.
 * \param ru Выбор русского языка диагностики.
 * \return Образ либо причину отказа. Для полного совпадения необходимы непустые segments и нулевой skipped.
 */
ElfImage
parseElf (const QByteArray& data, const QJsonObject& target, bool ru);
