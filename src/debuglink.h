/*!
 * \file debuglink.h
 * \brief Асинхронный интерфейс панелей отладки Cortex-M.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once
#include <QJsonObject>
#include <functional>
#include <QMap>

/*!
 * \struct DebugLink
 * \brief Единый канал отладки. Ошибка передаётся последним аргументом, при успехе она пуста.
 */
struct DebugLink
{
    using Data = std::function<void (QByteArray, QString)>; /*!< Получение байтов в порядке адресов. */
    using Text = std::function<void (QString, QString)>; /*!< Получение текста. */
    using Done = std::function<void (QString)>; /*!< Завершение записи. */
    using Registers = QMap<QString, quint32>; /*!< Регистры ядра в нижнем регистре. */
    QJsonObject target; /*!< Профиль МК из каталога, с id, base, size и ram. */
    bool online = false; /*!< Соединение проверено. */
    bool halted = false; /*!< Ядро остановлено. */
    QString reason; /*!< Причина остановки. */
    std::function<void (quint32, int, int, Data)> read; /*!< Адрес, длина в байтах, ширина шины 8/16/32 бит, ответ. */
    std::function<void (quint32, QByteArray, int, Done)> write; /*!< Адрес, байты, ширина 8/16/32 бит, ответ. Только после подтверждения в панели. */
    std::function<void (std::function<void (Registers, QString)>)> registers; /*!< Снимок r0..r12, sp, lr, pc, xpsr, msp, psp. */
    std::function<void (QString, quint32, Done)> setRegister; /*!< Имя регистра, значение, ответ. После подтверждения. */
    std::function<void (quint32, int, Text)> disassemble; /*!< Адрес, число инструкций и результат декодирования Thumb. */
    std::function<void (quint32)> breakpoint; /*!< Переключение точки исполнения. */
    std::function<void (quint32, int)> watchpoint; /*!< Адрес, длина в байтах для точки на запись. */
    std::function<QString (quint32)> symbol; /*!< Ближайший символ ELF или MAP. */
    std::function<void (QString)> exception; /*!< Обработчик отказа в последнем снимке без остановки. */
    std::function<void ()> changed; /*!< Параметры изменились, сохранить проект. */
    std::function<void ()> pause; /*!< Запрос остановки. */
    std::function<void (QString)> log; /*!< Сообщение в журнал. */
};
