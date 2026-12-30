/*!
 * \file watches.h
 * \brief Панели наблюдения и последовательного поиска переменных в ОЗУ.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once

#include <QJsonObject>
#include <QWidget>
#include <memory>

struct DebugLink;
struct ElfImage;

/*!
 * \class Watches
 * \brief Наблюдение за переменными и поиск по снимкам выбранного банка.
 */
class Watches final: public QWidget
{
public:
    /*! \brief Создаёт обе страницы одного устройства.
     * \param link Общий канал асинхронных команд.
     * \param parent Родитель панели наблюдения.
     */
    explicit Watches (DebugLink* link, QWidget* parent = nullptr);

    /*! \brief Освобождает историю и снимки. */
    ~Watches () override;

    /*! \brief Предоставляет вторую страницу для помещения в контейнер.
     * \return Панель поиска ОЗУ.
     */
    QWidget* searchPage ();

    /*! \brief Восстанавливает параметры без запуска опроса или записи.
     * \param options Настройки выбранного устройства.
     */
    void load (const QJsonObject& options);

    /*! \brief Заменяет переменные ELF без изменения пользовательских наблюдений и карты MAP.
     * \param image Образ с символами или пустой образ для отключения ELF.
     */
    void setElf (const ElfImage& image);

    /*! \brief Подставляет адрес из таблицы символов и предлагает выбрать представление.
     * \param address Адрес переменной в памяти МК.
     */
    void selectAddress (quint32 address);

    /*! \brief Сохраняет список переменных, условия и путь к карте.
     * \return Настройки без содержимого памяти.
     */
    QJsonObject save () const;

    /*! \brief Обновляет доступность команд при смене состояния ядра. */
    void refresh ();

    /*! \brief Подбирает имя для команды дизассемблера.
     * \param address Адрес команды.
     * \return Имя символа с указанным смещением.
     */
    QString symbol (quint32 address) const;

private:
    struct Panel;
    std::unique_ptr<Panel> panel; /*!< Состояние обеих страниц. */
};
