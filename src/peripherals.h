/*!
 * \file peripherals.h
 * \brief Панель периферийных регистров и снимков платы.
 * \version 0.10.0
 * \date 2026-12-29
 */

#pragma once

#include "debuglink.h"
#include "svd.h"

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

/*! \brief Отображает регистры выбранного МК и выполняет подтверждённые операции. */
class Peripherals final: public QWidget
{
public:
    using Result = std::function<void (QJsonObject, QString)>; /*!< Получатель снимка и описания ошибки. */

    /*! \brief Создаёт панель для текущей платы.
     * \param link Общий канал связи.
     * \param parent Владелец панели. */
    explicit Peripherals (DebugLink* link, QWidget* parent = nullptr);

    /*! \brief Восстанавливает пользовательскую карту и частоту генератора.
     * \param options Настройки текущей платы. */
    void load (const QJsonObject& options);

    /*! \brief Возвращает сохраняемые параметры панели.
     * \return Параметры для проекта. */
    QJsonObject save () const;

    /*! \brief Синхронизирует доступность действий с состоянием отладчика. */
    void refresh ();

    /*! \brief Возвращает результаты последнего опроса.
     * \return Словарь безопасных значений для сравнения. */
    QJsonObject snapshot () const;

    /*! \brief Запускает последовательное чтение безопасных блоков.
     * \param done Получатель снимка и ошибки. Пустой снимок без ошибки означает, что для опроса нет регистров. */
    void capture (Result done = {});

private:
    /*! \brief Загружает карту с диска либо из встроенного набора.
     * \param path Абсолютный путь либо пустая строка для встроенного набора.
     * \return Признак успешной загрузки. */
    bool profile (const QString& path);
    /*! \brief Заполняет дерево именами регистров. */
    void rebuild ();
    /*! \brief Отображает текущие данные без обращения к плате. */
    void render ();
    /*! \brief Возвращает индекс выбранного регистра.
     * \return Индекс либо минус один. */
    int index () const;
    /*! \brief Возвращает выбранное поле.
     * \return Указатель на поле либо пустой указатель. */
    const Svd::Field* field () const;
    /*! \brief Обновляет кнопки и разрядную сетку. */
    void controls ();
    /*! \brief Передаёт следующий непрерывный диапазон без пропусков. */
    void next ();
    /*! \brief Завершает текущую операцию.
     * \param error Причина сбоя или пустая строка.
     * \param complete Признак завершения полного набора. */
    void finish (const QString& error, bool complete = false);
    /*! \brief Читает выделенный регистр, предупреждая о побочном эффекте. */
    void single ();
    /*! \brief Меняет одно поле после проверки актуальности слова и подтверждения. */
    void edit ();
    /*! \brief Добавляет безопасный регистр в опрос либо исключает его. */
    void select ();

    DebugLink* link; /*!< Общий асинхронный канал. */
    Svd::Device device; /*!< Проверенная карта текущей платы. */
    QString custom; /*!< Путь пользовательского переопределения. */
    QString digest; /*!< Контрольная сумма файла карты. */
    QSet<QString> watched; /*!< Разрешённые регистры импортированного описания. */
    Svd::Values values; /*!< Последние показания. */
    Svd::Values changes; /*!< Изменившиеся разряды. */
    Svd::Values pending; /*!< Незавершённый снимок. */
    Result callback; /*!< Получатель удалённого запроса. */
    int cursor = 0; /*!< Следующий регистр для чтения. */
    int generation = 0; /*!< Защита от ответов старой сессии. */
    bool busy = false; /*!< Выполняется запрос. */
    bool editing = false; /*!< Открыт диалог ввода. */
    bool wasOnline = false; /*!< Предыдущее состояние соединения. */
    QList<QTreeWidgetItem*> rows; /*!< Регистры в дереве. */
    QTreeWidget* tree; /*!< Дерево профиля. */
    QTreeWidget* pins; /*!< Состояния выводов GPIO. */
    QSpinBox* hse; /*!< Частота внешнего генератора. */
    QLineEdit* search; /*!< Фильтр дерева. */
    QCheckBox* automatic; /*!< Опрос видимой панели. */
    QLabel* caption; /*!< Источник карты. */
    QLabel* clocks; /*!< Частоты шин. */
    QLabel* summary; /*!< UART и IRQ. */
    QLabel* bits; /*!< Подсветка отдельных битов. */
    QLabel* status; /*!< Результат операции. */
    QPushButton* open; /*!< Выбор файла SVD. */
    QPushButton* reset; /*!< Возврат к описанию из каталога. */
    QPushButton* poll; /*!< Чтение снимка. */
    QPushButton* read; /*!< Чтение регистра. */
    QPushButton* write; /*!< Изменение поля. */
    QPushButton* watch; /*!< Выбор регистра для опроса. */
};
