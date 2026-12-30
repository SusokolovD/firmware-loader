/*!
 * \file cpupane.h
 * \brief Окна состояния ядра и диагностики исключений Cortex-M.
 * \version 0.10.0
 * \date 2026-12-29
 */
#pragma once

#include "debuglink.h"
#include "fault.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTextBrowser;

/*!
 * \class CpuPane
 * \brief Отображает согласованный снимок остановленного ядра и анализ его стека.
 */
class CpuPane final: public QWidget
{
public:
    /*!
     * \brief Строит таблицы ядра и страницу диагностики.
     * \param link Общий канал отладки текущего устройства.
     * \param parent Родитель панели.
     */
    explicit CpuPane (DebugLink* link, QWidget* parent = nullptr);
    /*!
     * \brief Предоставляет страницу анализа исключения для помещения во вкладку.
     * \return Виджет отчёта.
     */
    QWidget* diagnosisPage ();
    /*! \brief Обновляет снимок при остановке либо очищает устаревшие данные. */
    void refresh ();
    /*!
     * \brief Запрашивает код в пределах профиля.
     * \param start Адрес начала дизассемблирования.
     */
    void showCode (quint32 start);

private:
    /*!
     * \brief Проверяет, что ответ относится к текущей остановке.
     * \param ticket Номер запроса.
     * \return Истина для действующего снимка.
     */
    bool current (quint64 ticket) const;
    /*!
     * \brief Добавляет известный символ ELF или MAP.
     * \param address Адрес инструкции.
     * \return Имя и смещение либо пустая строка.
     */
    QString symbol (quint32 address) const;
    /*!
     * \brief Обновляет таблицу и подсвечивает изменённые значения.
     * \param values Полученные регистры.
     */
    void showRegisters (const DebugLink::Registers& values);
    /*!
     * \brief Подтверждает изменение доступного регистра.
     * \param row Номер строки таблицы.
     */
    void editRegister (int row);
    /*! \brief Запрашивает фрагмент выбранного стека. */
    void readStack ();
    /*! \brief Фильтрует слова стека по признакам адресов возврата. */
    void showStack ();
    /*! \brief Проверяет модель ядра и считывает VECTACTIVE без остановки. */
    void sampleFault ();
    /*!
     * \brief Читает признаки отказа и при остановке проверяет границы аппаратного кадра.
     * \param icsr Значение ICSR для снимка без остановки.
     */
    void diagnose (quint32 icsr = 0);
    /*!
     * \brief Запрашивает одну инструкцию по проверенному сохранённому PC.
     * \param fault Разобранный кадр.
     */
    void inspect (const Cortex::Fault& fault);
    /*!
     * \brief Формирует копируемый отчёт с расшифровкой регистров.
     * \param fault Результат анализа.
     * \param instruction Описание инструкции либо причина отсутствия.
     */
    void report (const Cortex::Fault& fault, const QString& instruction = {});

    DebugLink* link; /*!< Канал выбранного устройства. */
    quint64 generation = 0; /*!< Версия остановки. */
    quint64 codeRequest = 0; /*!< Номер запроса дизассемблера. */
    quint64 stackRequest = 0; /*!< Номер запроса стека. */
    DebugLink::Registers registers; /*!< Снимок для текущей остановки. */
    DebugLink::Registers previous; /*!< Последний успешный снимок для сравнения. */
    QByteArray stack; /*!< Данные от SP в сторону увеличения адресов. */
    quint32 stackBase = 0; /*!< Начало прочитанного стека. */
    QTableWidget* codeTable; /*!< Машинный код и мнемоники Thumb. */
    QTableWidget* registerTable; /*!< Регистры ядра. */
    QTableWidget* stackTable; /*!< Слова стека. */
    QLineEdit* address; /*!< Адрес первой инструкции. */
    QComboBox* stackSource; /*!< Выбор SP, MSP или PSP. */
    QCheckBox* returnsOnly; /*!< Отбор предполагаемых возвратов. */
    QLabel* codeStatus; /*!< Состояние чтения инструкций. */
    QLabel* stackStatus; /*!< Диапазон стека или сообщение об ошибке. */
    QLabel* status; /*!< Общее состояние снимка. */
    QWidget* tools; /*!< Действия над снимком. */
    QPushButton* reload; /*!< Ручное обновление. */
    QWidget* diagnosis; /*!< Страница диагностики. */
    QTextBrowser* output; /*!< Разбор причин и кадра. */
    QPushButton* analyze; /*!< Запрос нового отчёта. */
    QPushButton* copy; /*!< Копирование текста отчёта. */
};
