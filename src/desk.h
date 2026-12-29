/*!
 * \file desk.h
 * \brief Общие элементы интерфейса и форматирование адресов.
 * \version 0.9.0
 * \date 2026-12-29
 */

#pragma once

#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace UiKit
{
    extern bool ru; /*!< Выбран русский язык. */
    extern bool night; /*!< Включена тёмная тема. */

    /*!
     * \brief Выбирает локализованную надпись.
     * \param russian Русский текст.
     * \param english Английский текст.
     * \return Текст текущей локали.
     */
    QString txt (const QString& russian, const QString& english);

    /*!
     * \brief Форматирует адрес в системе ARM.
     * \param address Числовой адрес.
     * \return Шестнадцатеричный адрес с префиксом.
     */
    QString hexAddress (quint64 address);

    /*!
     * \brief Форматирует размер памяти.
     * \param count Размер в байтах.
     * \return Строка с единицами измерения.
     */
    QString amount (qint64 count);

    /*!
     * \brief Ищет запись каталога.
     * \param rows Записи одного типа.
     * \param key Идентификатор записи.
     * \return Профиль или пустой объект.
     */
    QJsonObject byId (const QJsonArray& rows, const QString& key);

    /*!
     * \brief Применяет выбранную тему ко всему приложению.
     */
    void applyTheme ();

    /*!
     * \brief Рисует линейную пиктограмму для текущей темы.
     * \param name Имя рисунка.
     * \param color Явный цвет контура или пустая строка.
     * \return Масштабируемое изображение.
     */
    QIcon glyph (const QString& name, const QString& color = {});

    /*!
     * \brief Создаёт кнопку действия.
     * \param text Подпись кнопки.
     * \param icon Имя значка.
     * \param role Роль для таблицы стилей.
     * \return Кнопка без родителя до добавления в компоновку.
     */
    QPushButton* button (const QString& text, const QString& icon = {}, const QString& role = {});

    /*!
     * \brief Создаёт подпись без разбора разметки.
     * \param text Показываемая строка.
     * \param role Идентификатор стиля.
     * \return Виджет подписи.
     */
    QLabel* label (const QString& text, const QString& role = {});

    /*!
     * \brief Создаёт поле с подписью над ним.
     * \param caption Заголовок.
     * \param widget Поле ввода.
     * \return Скомпонованное поле.
     */
    QWidget* field (const QString& caption, QWidget* widget);

    /*!
     * \brief Создаёт горизонтальный разделитель.
     * \return Тонкая линия.
     */
    QWidget* rule ();
}
