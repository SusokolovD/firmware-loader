/*!
 * \file fault.h
 * \brief Разбор инструкций Thumb и снимка исключения Cortex-M3/M4.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once

#include <QJsonObject>
#include <QMap>
#include <QStringList>

namespace Cortex
{
    /*!
     * \struct Instruction
     * \brief Строка вывода дизассемблера OpenOCD.
     */
    struct Instruction
    {
        quint32 address; /*!< Адрес первого полуслова инструкции. */
        QString opcode; /*!< Машинный код. */
        QString text; /*!< Мнемоника с операндами. */
    };

    /*!
     * \struct Fault
     * \brief Результат разбора состояния ядра и аппаратного кадра исключения.
     */
    struct Fault
    {
        QString title; /*!< Текущее исключение по IPSR или VECTACTIVE. */
        QStringList causes; /*!< Объяснение установленных флагов SCB. */
        QStringList notes; /*!< Достоверность кадра и ограничения интерпретации. */
        QList<QPair<QString, QString>> status; /*!< Регистры SCB и признаки достоверности адресов. */
        QList<QPair<QString, quint32>> saved; /*!< Сохранённые в кадре регистры прерванного кода. */
        quint32 address = 0; /*!< Адрес начала кадра в ОЗУ. */
        int frameSize = 0; /*!< Размер ожидаемого кадра без выравнивания, ноль запрещает чтение. */
        quint32 pc = 0; /*!< Сохранённое значение PC. */
        bool inspect = false; /*!< Можно запросить инструкцию в пределах описанной памяти. */
    };

    /*!
     * \brief Ограничивает автоматические чтения границей непрерывной области.
     * \param target Профиль контроллера.
     * \param address Начало чтения.
     * \param ramOnly Разрешить только память стека.
     * \return Число байтов до конца области либо ноль для неизвестного адреса.
     */
    quint64 available (const QJsonObject& target, quint32 address, bool ramOnly = false);

    /*!
     * \brief Проверяет гипотезу о сохранённом адресе возврата Thumb во Flash.
     * \param target Профиль контроллера.
     * \param word Значение из стека или LR.
     * \return Истина для адреса с установленным битом Thumb внутри области программы.
     */
    bool possibleReturn (const QJsonObject& target, quint32 word);

    /*!
     * \brief Извлекает инструкции из нескольких форматов вывода OpenOCD.
     * \param output Текст ответа команды дизассемблирования.
     * \return Инструкции в порядке получения.
     */
    QList<Instruction> instructions (const QString& output);

    /*!
     * \brief Показывает байты и инструкцию по сохранённому адресу, включая неопределённые команды.
     * \param pc Адрес инструкции.
     * \param bytes Четыре байта программы.
     * \param ru Выбор русского языка.
     * \return Строка инструкции или объяснение невозможности декодирования.
     */
    QString faultInstruction (quint32 pc, const QByteArray& bytes, bool ru);

    /*!
     * \brief Сверяет адрес назначения прямого вызова Thumb с сохранённым PC.
     * \param address Адрес проверяемой инструкции перед возвратом.
     * \param bytes Четыре байта программы.
     * \param pc Сохранённый PC из кадра исключения.
     * \return Строка подтверждённого BL или пустая строка.
     */
    QString directCall (quint32 address, const QByteArray& bytes, quint32 pc);

    /*!
     * \brief Возвращает название текущего обработчика отказа.
     * \param number Номер исключения из IPSR или VECTACTIVE.
     * \return Название для исключений 3–6 или пустая строка.
     */
    QString faultName (quint32 number);

    /*!
     * \brief Расшифровывает снимок системных регистров без остановки ядра.
     * \param icsr Содержимое регистра ICSR.
     * \param scb Шесть 32-битных слов от SHCSR до BFAR.
     * \param ru Выбор русского языка.
     * \return Состояние обработчика и флаги, без предположений о стеке и адресе сбоя.
     */
    Fault liveFault (quint32 icsr, const QByteArray& scb, bool ru);

    /*!
     * \brief Расшифровывает флаги ошибок и проверяет аппаратный кадр ARMv7-M.
     * \param target Профиль контроллера для проверки адресов.
     * \param regs Снимок регистров ядра в нижнем регистре.
     * \param scb Шесть 32-битных слов от SHCSR до BFAR в порядке младшего байта первым.
     * \param frame Содержимое стека, пустое при первом запросе адреса кадра.
     * \param ru Выбор русского языка.
     * \return Причины, границы кадра и результат проверки сохранённых регистров.
     */
    Fault analyze (const QJsonObject& target, const QMap<QString, quint32>& regs, const QByteArray& scb, const QByteArray& frame, bool ru);
}
