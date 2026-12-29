/*!
 * \file memorypane.h
 * \brief Панель операций с памятью и просмотра снимков.
 * \version 0.9.0
 * \date 2026-12-29
 */

#pragma once
#include "desk.h"
#include <functional>
#include <QTemporaryDir>

class HexModel;
class QTableView;

/*!
 * \class MemoryPane
 * \brief Позволяет выбрать банк и страницы, читать, сохранять и изменять память.
 */
class MemoryPane final: public QWidget
{
public:
    /*!
     * \brief Создаёт панель расширенного режима.
     * \param parent Окно владельца.
     */
    explicit MemoryPane (QWidget* parent = nullptr);

    /*!
     * \brief Меняет карту адресов, сбрасывая снимок предыдущего устройства.
     * \param target Выбранная модель контроллера.
     */
    void configure (const QJsonObject& target);

    /*!
     * \brief Принимает проверенный снимок из рабочего потока.
     * \param result Результат команды чтения.
     */
    void display (const QJsonObject& result);

    /*! \brief Снимает признак изменений только после подтверждённой записи буфера на устройство. */
    void markWritten ();

    /*!
     * \brief Защищает от потери изменённых байтов при смене контекста.
     * \return Разрешено ли закрыть снимок.
     */
    bool canDiscard ();

    std::function<void (QJsonObject)> launch; /*!< Передача параметров операции в диспетчер. */
private:
    /*! \brief Обновляет элементы при смене банка памяти. */
    void selectBank ();
    /*! \brief Обновляет строку диапазона, доступность операций и просмотр. */
    void updateRange ();
    /*!
     * \brief Проверяет диапазон в пределах выбранного банка, включая последнюю страницу.
     * \param start Адрес первого байта.
     * \param count Фактическое число байтов операции.
     * \return Истина для непустого диапазона внутри текущего банка.
     */
    bool containsRange (quint64 start, qint64 count) const;
    /*! \brief Предлагает выбрать диапазон полных страниц для работы. */
    void selectPages ();
    /*!
     * \brief Формирует запрос выбранного действия.
     * \param action Имя операции памяти.
     * \param buffer Признак записи изменённого снимка.
     */
    void operate (const QString& action, bool buffer = false);
    /*! \brief Сохраняет отображаемые байты в BIN. */
    void saveDump ();

    QComboBox* bank = new QComboBox; /*!< Область памяти. */
    QLineEdit* address = new QLineEdit; /*!< Первый байт диапазона. */
    QLineEdit* length = new QLineEdit; /*!< Число байтов. */
    QLabel* range = nullptr; /*!< Подробности выбранного участка. */
    QPushButton* pages = nullptr; /*!< Выбор границ по геометрии. */
    QPushButton* write = nullptr; /*!< Запись файла. */
    QPushButton* erase = nullptr; /*!< Стирание диапазона. */
    QPushButton* save = nullptr; /*!< Выгрузка дампа. */
    QPushButton* apply = nullptr; /*!< Применение ручного ввода. */
    HexModel* model = nullptr; /*!< Содержимое буфера. */
    QTableView* view = nullptr; /*!< Постраничный просмотр байтов. */
    QJsonObject profile; /*!< Карта выбранного контроллера. */
    int lastBank = 0; /*!< Банк текущего снимка. */
    QVector<quint64> starts; /*!< Смещения границ страниц внутри банка. */
    std::unique_ptr<QTemporaryDir> scratch; /*!< Копия буфера для передачи в OpenOCD. */
};
