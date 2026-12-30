/*!
 * \file svd.h
 * \brief Регистры CMSIS-SVD и расчёт параметров STM32F405/407.
 * \version 0.10.0
 * \date 2026-12-29
 */

#pragma once

#include <QJsonObject>
#include <QMap>
#include <QSet>

namespace Svd
{
    /*! \brief Описывает поле внутри слова регистра. */
    struct Field
    {
        QString name; /*!< Краткое имя. */
        int shift = 0; /*!< Смещение младшего бита. */
        int bits = 1; /*!< Ширина поля. */
        bool writable = false; /*!< Разрешение на изменение поля. */
        QMap<quint32, QString> choices; /*!< Расшифровка значений. */
        QString description; /*!< Подсказка из SVD. */

        /*! \brief Возвращает маску поля до сдвига.
         * \return Единицы по ширине поля. */
        quint32 mask () const;

        /*! \brief Извлекает значение поля.
         * \param word Значение регистра.
         * \return Значение без сдвига. */
        quint32 get (quint32 word) const;
    };

    /*! \brief Описывает регистр и ограничения доступа к нему. */
    struct Register
    {
        QString group; /*!< Блок периферии. */
        QString name; /*!< Имя внутри блока. */
        quint32 address = 0; /*!< Абсолютный адрес. */
        QList<Field> fields; /*!< Поля регистра. */
        int bits = 32; /*!< Ширина обращения к шине. */
        bool readable = true; /*!< Допускается чтение. */
        bool writable = false; /*!< Можно изменять отдельные поля. */
        bool risky = false; /*!< Возможен побочный эффект чтения. */
        QString description; /*!< Описание из SVD. */
        quint32 gate = 0; /*!< Адрес разрешения тактирования блока. */
        int enableBit = 0; /*!< Бит тактирования блока. */

        /*! \brief Возвращает имя регистра вместе с блоком.
         * \return Ключ для сравнения и сохранения. */
        QString key () const;
    };

    /*! \brief Содержит обработанное описание периферии. */
    struct Device
    {
        QString name; /*!< Имя устройства. */
        QList<Register> regs; /*!< Регистры в порядке чтения. */
        QMap<int, QString> irqs; /*!< Названия внешних прерываний. */
        bool builtin = false; /*!< Известный список безопасных адресов. */
        int skipped = 0; /*!< Число неподдержанных записей. */
    };

    using Values = QMap<quint32, quint32>; /*!< Снимок значений по абсолютному адресу. */

    /*! \brief Разбирает описание CMSIS-SVD без внешних ссылок.
     * \param xml Исходное описание.
     * \param error Причина отказа.
     * \return Профиль или пустой результат при ошибке. */
    Device parse (const QByteArray& xml, QString& error);

    /*! \brief Создаёт сокращённую карту по RM0090 и DS8626.
     * \param id Обозначение МК.
     * \return Карта регистров или пустая карта для неизвестной серии. */
    Device stm32f4 (const QString& id);

    /*! \brief Проверяет право на опрос регистра и наличие тактирования.
     * \param reg Проверяемый регистр.
     * \param preset Используется встроенная карта.
     * \param selected Явно одобренные пользователем регистры.
     * \param values Ранее прочитанные разрешения тактирования.
     * \return Допускается ли пакетное чтение. */
    bool pollable (const Register& reg, bool preset, const QSet<QString>& selected, const Values& values);

    /*! \brief Готовит расшифрованные значения для отображения и сравнения.
     * \param device Карта периферии.
     * \param values Прочитанные слова.
     * \param hseHz Частота внешнего генератора в герцах.
     * \param selected Одобренные регистры импортированного описания.
     * \return Плоский словарь без опасных регистров. */
    QJsonObject decode (const Device& device, const Values& values, int hseHz, const QSet<QString>& selected = {});
}
