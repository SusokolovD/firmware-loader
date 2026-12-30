/*!
 * \file debugpane.h
 * \brief Рабочее место отладки выбранной платы без ELF.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once
#include "debugsession.h"
#include "desk.h"
#include <QCheckBox>
#include <QTabWidget>
#include <QTableWidget>

class Peripherals;
class Watches;
class CpuPane;
class ElfPane;

/*!
 * \class DebugPane
 * \brief Управляет подключением, точками останова и сравнением плат.
 */
class DebugPane final: public QWidget
{
public:
    /*!
     * \brief Настраивает вкладки, не устанавливая соединения.
     * \param target Модель МК и карта памяти.
     * \param options Сохранённые настройки.
     * \param parent Родительская страница.
     */
    DebugPane (QJsonObject target, QJsonObject options, QWidget* parent = nullptr);
    /*!
     * \brief Определяет занятость адаптеров.
     * \return Есть активная сессия.
     */
    bool busy () const;
    /*!
     * \brief Привязывает перетащенный ELF к устройству.
     * \param path Путь к файлу.
     */
    void openElf (const QString& path);
    /*!
     * \brief Формирует настройки отладки устройства.
     * \return Настройки без сырых дампов.
     */
    QJsonObject save () const;
    std::function<QJsonObject ()> device; /*!< Текущий профиль устройства. */
    std::function<QJsonArray ()> boards; /*!< Платы проекта. */
    std::function<void ()> state; /*!< Изменение блокировки интерфейса. */
    std::function<void ()> modified; /*!< Изменение параметров проекта. */
    LogSink journal; /*!< Вывод сообщений. */

private:
    /*! \brief Синхронизирует кнопки и панели с состоянием адаптера. */
    void updateControls ();
    /*! \brief Обновляет панели после остановки ядра или отключения. */
    void refresh ();
    /*!
     * \brief Отображает результат команды.
     * \param error Причина отказа или пустая строка.
     */
    void report (QString error);
    /*!
     * \brief Выполняет действие над ядром.
     * \param operation Команда панели управления.
     */
    void control (QString operation);
    /*!
     * \brief Создаёт панель точек.
     * \return Таблица и форма адреса.
     */
    QWidget* pointsPage ();
    /*!
     * \brief Изменяет набор точек и показывает аппаратные ограничения.
     * \param address Адрес операции.
     * \param width Ноль для кода, размер данных для записи.
     * \param toggle Разрешить удаление при повторном выборе.
     */
    void point (quint32 address, int width, bool toggle);
    /*!
     * \brief Формирует таблицу эталона и измерений.
     * \return Страница сравнения.
     */
    QWidget* comparePage ();
    /*!
     * \brief Получает данные платы или эталонного адаптера.
     * \param reference Сохранить результат в проекте.
     */
    void capture (bool reference);
    /*!
     * \brief Читает заданный набор периферии и признаки отказов.
     * \param source Активная сессия.
     * \param model Панель с описанием периферии.
     * \param reference Сохранять эталон.
     */
    void measure (DebugSession* source, Peripherals* model, bool reference);
    /*! \brief Выделяет отличающиеся параметры с учётом исключений. */
    void render ();
    DebugSession session; /*!< Сеанс выбранной платы. */
    DebugSession other; /*!< Временная вторая сессия для эталона. */
    CpuPane* cpu; /*!< Регистры и стек. */
    ElfPane* elf; /*!< Источник символов и образ для сверки. */
    Peripherals* peripheral; /*!< Текущая периферия. */
    Peripherals* peer = nullptr; /*!< Модель второй платы. */
    Watches* watch; /*!< Пользовательские адреса. */
    QTabWidget* pages; /*!< Инструменты отладки. */
    QPushButton* attach; /*!< Подключение без сброса. */
    QPushButton* pause; /*!< Остановка ядра. */
    QPushButton* resume; /*!< Запуск. */
    QPushButton* step; /*!< Одиночный шаг. */
    QPushButton* reset; /*!< Сброс с остановкой. */
    QPushButton* fault; /*!< Аппаратный перехват. */
    QLabel* status; /*!< Текущий статус сеанса. */
    QString exception; /*!< Обработчик отказа в последнем снимке без остановки. */
    QTableWidget* points; /*!< Аппаратные точки. */
    QWidget* pointActions; /*!< Поля изменения точек. */
    QComboBox* sourceBox; /*!< Источник эталона. */
    QTableWidget* comparison; /*!< Пары значений. */
    QCheckBox* differences; /*!< Фильтр отличий. */
    QCheckBox* flash; /*!< Дополнительная проверка Flash. */
    QPushButton* baseline; /*!< Получение эталона. */
    QPushButton* compare; /*!< Чтение параметров. */
    QLabel* result; /*!< Итог сравнения. */
    QJsonObject referenceData; /*!< Эталон в проекте. */
    QJsonObject measured; /*!< Последний результат. */
    QSet<QString> ignore; /*!< Исключаемые динамические поля. */
    bool sampling = false; /*!< Выполняется съём данных. */
    bool closing = false; /*!< Завершается сессия. */
    bool pending = false; /*!< Ожидание управления ядром. */
};
