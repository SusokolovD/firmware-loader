/*!
 * \file window.h
 * \brief Окно проекта Firmware Loader.
 * \version 0.9.0
 * \date 2026-12-29
 */

#pragma once

#include "desk.h"
#include <QMainWindow>
#include <QSettings>
#include <QTreeWidget>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QSpinBox>
#include <QTimer>
#include <QProgressBar>
#include <atomic>
#include <memory>

class MemoryPane;
class DebugPane;

#ifdef FW_UI_TEST
/*!
 * \brief Проверяет вкладки, доступ к плате разрешает только отдельный ключ ручного теста.
 * \return Ноль при успешной проверке.
 */
int
runWindowTest ();
#endif

/*!
 * \class LoaderWindow
 * \brief Организует профили плат, выбор подключений и работу отдельных сеансов.
 */
class LoaderWindow final: public QMainWindow
{
public:
    /*!
     * \brief Восстанавливает интерфейс и открывает проект.
     * \param file Путь к проекту.
     * \param testing Изолированный запуск для тестов.
     */
    explicit LoaderWindow (const QString& file = {}, bool testing = false);

protected:
    /*!
     * \brief Проверяет состояние операций и проекта перед закрытием.
     * \param event Запрос на закрытие.
     */
    void closeEvent (QCloseEvent* event) override;
    /*!
     * \brief Распознаёт локальный файл образа.
     * \param event Данные перетаскивания.
     */
    void dragEnterEvent (QDragEnterEvent* event) override;
    /*!
     * \brief Назначает перетащенный образ выбранному устройству.
     * \param event Данные переноса.
     */
    void dropEvent (QDropEvent* event) override;

private:
    /*!
     * \brief Строит окно на выбранном языке.
     */
    void createUi ();
    /*!
     * \brief Создаёт панель управления проектом.
     * \return Панель верхнего уровня.
     */
    QWidget* toolbar ();
    /*!
     * \brief Строит дерево проекта и список обнаруженных программаторов.
     * \return Боковая панель.
     */
    QWidget* sidebar ();
    /*!
     * \brief Создаёт общие настройки активной платы и вкладки.
     * \return Рабочая область.
     */
    QWidget* workspace ();
    /*!
     * \brief Создаёт основной режим прошивки.
     * \return Страница с параметрами образа.
     */
    QWidget* simplePage ();
    /*!
     * \brief Строит панель сообщений и отмены.
     * \return Журнал операций.
     */
    QWidget* journal ();
    /*!
     * \brief Регистрирует сообщение с отметкой времени.
     * \param message Текст события.
     * \param detail Признак подробного вывода.
     */
    void record (const QString& message, bool detail = false);
    /*!
     * \brief Восстанавливает дерево и выделение из проекта.
     * \param project Документ с устройствами.
     * \param id Идентификатор для выделения.
     */
    void restore (QJsonObject project, const QString& id = {});
    /*!
     * \brief Формирует снимок проекта с абсолютными путями.
     * \return Проект для сериализации.
     */
    QJsonObject snapshot () const;
    /*!
     * \brief Добавляет плату в текущий модуль.
     * \param data Исходные параметры.
     */
    void addDevice (QJsonObject data = {});
    /*!
     * \brief Применяет команду к выбранному узлу дерева.
     * \param action Вид изменения.
     */
    void manage (const QString& action);
    /*!
     * \brief Атомарно записывает документ с относительными путями.
     * \param choose Запрашивать новое имя файла.
     * \return Удалось сохранить.
     */
    bool saveProject (bool choose = false);
    /*!
     * \brief Проверяет и открывает проект.
     * \param path Путь или пустая строка для выбора.
     */
    void openProject (QString path = {});
    /*!
     * \brief Предлагает сохранить изменённый документ.
     * \return Разрешена смена проекта.
     */
    bool leave ();
    /*!
     * \brief Загружает параметры выбранной платы.
     */
    void selectDevice ();
    /*!
     * \brief Обновляет данные активного профиля.
     */
    void updateDevice ();
    /*!
     * \brief Обновляет путь, адрес и размер образа.
     * \param path Файл прошивки.
     */
    void updateFile (const QString& path);
    /*!
     * \brief Проверяет подключённые USB-устройства.
     */
    void updateProbes ();
    /*!
     * \brief Восстанавливает выбранный экземпляр по привязке.
     * \param item Профиль устройства.
     */
    void fillProbes (const QJsonObject& item);
    /*!
     * \brief Задаёт допустимые интерфейсы.
     * \param previous Предыдущий интерфейс.
     */
    void fillTransports (const QString& previous);
    /*!
     * \brief Читает параметры активной платы.
     * \return Профиль для формирования задания.
     */
    QJsonObject current () const;
    /*!
     * \brief Обновляет состояние элементов ввода и заголовки.
     */
    void syncState ();
    /*!
     * \brief Перестраивает инструменты при выборе платы.
     * \param profile Карта памяти и описание микроконтроллера.
     */
    void configureDebug (const QJsonObject& profile);
    /*!
     * \brief Проверяет занятость адаптера отладчиком.
     * \return Активно подключение к основной или эталонной плате.
     */
    bool debugging () const;
    /*! \brief Освобождает место для таблиц и графиков при отладке. */
    void debugView ();
    /*!
     * \brief Проверяет и подтверждает операцию.
     * \param options Параметры запроса.
     */
    void start (QJsonObject options);
    /*!
     * \brief Выполняет операцию в рабочем потоке.
     * \param job Полные параметры сеанса.
     */
    void dispatch (const QJsonObject& job);
    /*!
     * \brief Отображает результат и обрабатывает серийный режим.
     * \param job Исходный запрос.
     * \param result Ответ ядра.
     */
    void finish (const QJsonObject& job, const QJsonObject& result);
    /*!
     * \brief Запускает или выключает ожидание смены платы.
     */
    void toggleBatch ();
    /*!
     * \brief Запрашивает идентификатор очередного контроллера.
     */
    void pollBatch ();
    /*!
     * \brief Меняет оформление без потери настроек проекта.
     */
    void refreshUi ();

    bool testMode; /*!< Изолированный режим тестирования. */
    QSettings preferences; /*!< Переносимые параметры интерфейса. */
    QJsonObject profiles; /*!< Каталог компонентов. */
    QJsonObject document; /*!< Дополнительные поля проекта. */
    QJsonArray probes; /*!< Подключённые адаптеры. */
    QString projectPath; /*!< Путь открытого документа. */
    bool dirty = false; /*!< Проект требует сохранения. */
    bool loading = false; /*!< Подавление событий при заполнении полей. */
    QTimer usbTimer; /*!< Опрос USB. */
    QTimer productionTimer; /*!< Интервал между чтениями UID. */
    QJsonObject batch; /*!< Зафиксированная конфигурация серийного режима. */
    QSet<QString> flashed; /*!< Уже записанные UID текущей серии. */
    QHash<QString, std::shared_ptr<std::atomic_bool>> tasks; /*!< Флаги отмены по устройствам. */
    QHash<QString, QString> states; /*!< Результат последней операции для каждой платы. */
    QStringList history; /*!< Все строки журнала. */
    QStringList summary; /*!< Краткий журнал. */
    QTreeWidget* tree = nullptr; /*!< Дерево устройств. */
    QTreeWidgetItem* active = nullptr; /*!< Текущий профиль в дереве. */
    QListWidget* ports = nullptr; /*!< Список программаторов. */
    QLabel* projectName = nullptr; /*!< Имя открытого проекта. */
    QLabel* title = nullptr; /*!< Имя устройства. */
    QLabel* status = nullptr; /*!< Результат текущего устройства. */
    QLabel* usbCount = nullptr; /*!< Счётчик USB. */
    QLabel* fileLabel = nullptr; /*!< Имя образа прошивки. */
    QLabel* fileInfo = nullptr; /*!< Информация о файле. */
    QLabel* sizeInfo = nullptr; /*!< Ёмкость памяти. */
    QWidget* controls = nullptr; /*!< Параметры соединения. */
    QWidget* actions = nullptr; /*!< Действия над проектом. */
    QTabWidget* tabs = nullptr; /*!< Рабочие режимы. */
    MemoryPane* memory = nullptr; /*!< Вкладка расширенного режима. */
    DebugPane* debug = nullptr; /*!< Инструменты отладки выбранной платы. */
    QVBoxLayout* debugLayout = nullptr; /*!< Сменное содержимое страницы отладки. */
    QWidget* navigation = nullptr; /*!< Дерево и операции над устройствами. */
    QPushButton* focusDebug = nullptr; /*!< Компактное представление соединения. */
    QComboBox* target = nullptr; /*!< Выбор контроллера. */
    QComboBox* probe = nullptr; /*!< Выбор адаптера и его номера. */
    QComboBox* bus = nullptr; /*!< Выбор интерфейса. */
    QComboBox* engine = nullptr; /*!< Сборка OpenOCD. */
    QSpinBox* speed = nullptr; /*!< Частота обмена. */
    QSpinBox* available = nullptr; /*!< Доступные страницы eNVM. */
    QLineEdit* address = nullptr; /*!< Адрес записи BIN. */
    QLineEdit* fpPort = nullptr; /*!< Имя порта FlashPro в ПО Microsemi. */
    QPushButton* flash = nullptr; /*!< Прошивка образа. */
    QPushButton* series = nullptr; /*!< Серийная прошивка. */
    QPushButton* scan = nullptr; /*!< Сканирование линии. */
    QPushButton* cancel = nullptr; /*!< Остановка задания. */
    QPushButton* detailed = nullptr; /*!< Переключатель полноты журнала. */
    QProgressBar* progress = nullptr; /*!< Индикатор активного сеанса. */
    QPlainTextEdit* logView = nullptr; /*!< Журнал в окне. */
};
