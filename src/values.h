/*!
 * \file values.h
 * \brief Преобразование данных Cortex-M, условия наблюдения и поиск в снимках ОЗУ.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once

#include <QByteArray>
#include <QMap>
#include <QStringList>
#include <optional>

namespace Values
{
    /*!
     * \enum Type
     * \brief Форматы little-endian для наблюдения и поиска.
     */
    enum Type
    {
        U8, /*!< Беззнаковый байт. */
        I8, /*!< Знаковый байт. */
        U16, /*!< Беззнаковое полуслово. */
        I16, /*!< Знаковое полуслово. */
        U32, /*!< Беззнаковое слово. */
        I32, /*!< Знаковое слово. */
        F32, /*!< IEEE 754 binary32. */
        All /*!< Поиск по всем форматам. */
    };

    /*!
     * \enum Condition
     * \brief Условия сравнения с введённым значением или предыдущим снимком.
     */
    enum Condition
    {
        Any, /*!< Без фильтра. */
        Equal, /*!< Равно. */
        NotEqual, /*!< Не равно. */
        Above, /*!< Больше порога. */
        Below, /*!< Меньше порога. */
        Range, /*!< Замкнутый диапазон. */
        Changed, /*!< Байты изменились. */
        Same, /*!< Байты не изменились. */
        Increased, /*!< Число возросло. */
        Decreased, /*!< Число уменьшилось. */
        Delta /*!< Разность с предыдущим значением с учётом знака. */
    };

    /*!
     * \struct Rule
     * \brief Проверенный фильтр.
     */
    struct Rule
    {
        Condition op = Any; /*!< Способ сравнения. */
        double first = 0; /*!< Порог или приращение. */
        double last = 0; /*!< Верхняя граница. */
    };

    /*!
     * \struct Hit
     * \brief Найденная переменная относительно начала снимка.
     */
    struct Hit
    {
        quint32 offset; /*!< Смещение в байтах. */
        Type type; /*!< Представление числа. */
    };

    /*! \brief Возвращает стабильные обозначения типов.
     * \return Имена в порядке перечисления без All.
     */
    QStringList names ();

    /*! \brief Определяет размер числа.
     * \param type Формат.
     * \return Размер в байтах или ноль для All.
     */
    int width (Type type);

    /*! \brief Кодирует число для ручной записи.
     * \param type Формат.
     * \param text Десятичное число или целое с префиксом 0x.
     * \return Байты числа или пустой массив при ошибке.
     */
    QByteArray encode (Type type, QString text);

    /*! \brief Декодирует число без требования выравнивания.
     * \param type Формат.
     * \param bytes Данные начиная с адреса переменной.
     * \return Точное значение или NaN для неполных данных.
     */
    double number (Type type, QByteArrayView bytes);

    /*! \brief Представляет значение без потери точности.
     * \param type Формат.
     * \param bytes Данные переменной.
     * \return Число в десятичном виде.
     */
    QString display (Type type, QByteArrayView bytes);

    /*! \brief Проверяет ввод условия.
     * \param op Сравнение.
     * \param first Число, нижний предел либо приращение.
     * \param last Верхний предел.
     * \return Готовое условие или пустой результат при ошибке.
     */
    std::optional<Rule> rule (Condition op, const QString& first, const QString& last);

    /*! \brief Сравнивает новый отсчёт с условием.
     * \param filter Условие.
     * \param type Тип переменной.
     * \param now Новый отсчёт.
     * \param before Предыдущий отсчёт, если он имеется.
     * \return Истина при выполнении условия.
     */
    bool matches (const Rule& filter, Type type, QByteArrayView now, QByteArrayView before);

    /*! \brief Выполняет первый поиск или сужает набор предыдущих совпадений.
     * \param base Адрес начала области.
     * \param type Выбранный тип либо All.
     * \param aligned Искать только по выровненным адресам.
     * \param filter Условие сравнения.
     * \param now Новый снимок.
     * \param before Предыдущий снимок или пустой массив для первого прохода.
     * \param previous Результаты предыдущего прохода.
     * \return Новые совпадения с адресами внутри снимка.
     */
    QList<Hit> search (quint32 base, Type type, bool aligned, const Rule& filter, QByteArrayView now, QByteArrayView before = {},
                       const QList<Hit>& previous = {});

    /*! \brief Разбирает имена и адреса из текстовых карт компоновщика.
     * \param text Содержимое MAP.
     * \return Таблица имён с адресами ARM.
     */
    QMap<quint32, QString> symbols (const QString& text);

    /*! \brief Ищет ближайший символ, в том числе для команды Thumb.
     * \param map Индекс символов.
     * \param address Адрес команды.
     * \return Имя со смещением или пустая строка.
     */
    QString symbol (const QMap<quint32, QString>& map, quint32 address);
}
