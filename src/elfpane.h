/*!
 * \file elfpane.h
 * \brief Привязка файла символов и побайтовая проверка его образа.
 * \version 0.10.0
 * \date 2026-12-30
 */
#pragma once
#include "debuglink.h"
#include "elf.h"
#include <QWidget>

class QLabel;
class QPushButton;
class QTableView;
class SymbolModel;

/*!
 * \class ElfPane
 * \brief Обзор символов без запуска содержимого ELF и без записи в плату.
 */
class ElfPane final: public QWidget
{
public:
    /*!
     * \brief Создаёт панель файла отладки для текущего устройства.
     * \param link Общая очередь обмена.
     * \param parent Родительская страница.
     */
    explicit ElfPane (DebugLink* link, QWidget* parent = nullptr);
    /*!
     * \brief Восстанавливает привязку только при совпадении контрольной суммы.
     * \param options Путь и хеш файла.
     */
    void load (const QJsonObject& options);
    /*!
     * \brief Сохраняет привязку без образа и результатов проверки.
     * \return Параметры файла.
     */
    QJsonObject save () const;
    /*!
     * \brief Импортирует локальный файл, выбранный оператором.
     * \param path Абсолютный путь.
     * \return Привязка обновилась.
     */
    bool open (const QString& path);
    /*! \brief Сбрасывает результат при завершении сеанса. */
    void refresh ();
    /*!
     * \brief Находит символ по адресу, исключая заведомо чужой образ.
     * \param address Адрес инструкции.
     * \return Подпись или пустая строка.
     */
    QString symbol (quint32 address) const;
    std::function<void (const ElfImage&)> symbolsChanged = [] (const ElfImage&) {}; /*!< Передача символов в другие инструменты. */
    std::function<void (const ElfSymbol&)> navigate; /*!< Переход к функции или переменной. */
    std::function<void (QString)> badge = [] (QString) {}; /*!< Обозначение проверки для вкладки. */

private:
    /*!
     * \brief Читает файл ограниченного размера и проверяет соответствие профилю.
     * \param path Выбранный путь.
     * \param hash Ожидаемый хеш либо пустая строка при ручном выборе.
     * \return Текст ошибки либо пустая строка.
     */
    QString readFile (const QString& path, const QString& hash);
    /*! \brief Обновляет таблицу, подписи и доступность кнопок. */
    void display ();
    /*! \brief Сравнивает следующую порцию данных, ограничивая длину одной операции. */
    void next ();
    /*!
     * \brief Завершает текущую проверку и обновляет её статус.
     * \param message Итог для пользователя.
     * \param mark Краткий статус для заголовка.
     */
    void finish (const QString& message, const QString& mark);
    DebugLink* link; /*!< Канал выбранного адаптера. */
    ElfImage image; /*!< Неизменяемый до нового выбора снимок файла. */
    QJsonObject settings; /*!< Имя и хеш последнего выбранного файла. */
    SymbolModel* model; /*!< Отфильтрованный список символов. */
    QTableView* table; /*!< Представление списка. */
    QPushButton* browse; /*!< Выбор файла. */
    QPushButton* remove; /*!< Удаление привязки. */
    QPushButton* verify; /*!< Проверка Flash или отмена. */
    QLabel* name; /*!< Имя файла. */
    QLabel* result; /*!< Ход проверки и ошибки. */
    QLabel* details; /*!< Состав образа. */
    quint64 generation = 0; /*!< Номер запроса для исключения запоздалых ответов. */
    int segment = 0; /*!< Номер проверяемого сегмента. */
    int offset = 0; /*!< Смещение внутри сегмента. */
    qint64 checked = 0; /*!< Количество совпавших байтов. */
    qint64 total = 0; /*!< Объём доступной части образа. */
    bool checking = false; /*!< Признак активной проверки. */
    bool mismatch = false; /*!< В текущем сеансе найдено расхождение. */
    bool connected = false; /*!< Признак предыдущей связи. */
};
