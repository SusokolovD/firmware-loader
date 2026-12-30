/*!
 * \file watches.cpp
 * \brief Опрос переменных, история, условия остановки и поиск по снимкам ОЗУ.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "watches.h"

#include "debuglink.h"
#include "desk.h"
#include "elf.h"
#include "values.h"

#include <QCheckBox>
#include <QCompleter>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <QSet>
#include <QSpinBox>
#include <QTableWidget>
#include <QTextStream>
#include <QTimer>
#include <QTimeZone>
#include <algorithm>
#include <cmath>
#include <utility>

using namespace UiKit;
using namespace Values;

namespace
{
    constexpr int historyLimit = 4096; /*!< Число последних отсчётов одной переменной. */
    constexpr int rowLimit = 128; /*!< Максимальное число наблюдаемых адресов. */
    constexpr int pageRows = 256; /*!< Число совпадений на странице. */
    constexpr int snapshotLimit = 1024 * 1024; /*!< Максимальный диапазон одного запроса. */

    /*! \struct Sample
     * \brief Отсчёт переменной с признаком срабатывания условия.
     */
    struct Sample
    {
        qint64 time; /*!< Время получения в миллисекундах UTC. */
        QByteArray bytes; /*!< Исходные байты. */
        bool triggered; /*!< Условие сработало. */
    };

    /*! \struct Watch
     * \brief Переменная, её фильтр и последние значения.
     */
    struct Watch
    {
        QString name; /*!< Название переменной. */
        quint32 address; /*!< Адрес в памяти цели. */
        Type type; /*!< Представление значения. */
        Rule filter; /*!< Активное условие. */
        QString first; /*!< Исходный текст порога. */
        QString last; /*!< Исходный текст второго порога. */
        bool halt = false; /*!< Останавливать ядро при срабатывании. */
        bool matched = false; /*!< Состояние порога на прошлом опросе. */
        QByteArray current; /*!< Последнее успешно прочитанное значение. */
        QList<Sample> samples; /*!< Кольцевая история отсчётов. */
    };

    /*! \struct Choice
     * \brief Переменная из ELF или имя из MAP в общем списке адресов.
     */
    struct Choice
    {
        ElfSymbol symbol; /*!< Имя и адрес, размер при его наличии. */
        bool elf = false; /*!< Признак источника ELF. */
    };

    /*! \brief Показывает размер символа без вывода типа по количеству байтов.
     * \param symbol Переменная в исполняемом образе.
     * \return Размер в байтах или явная отметка неизвестного размера.
     */
    QString symbolSize (const ElfSymbol& symbol)
    {
        return symbol.size ? QString::number (symbol.size) + txt (" Б", " B") : txt ("размер неизвестен", "size unknown");
    }

    /*! \brief Формирует однозначную строку выбора переменной ELF.
     * \param symbol Переменная из файла.
     * \return Имя, адрес, источник и размер.
     */
    QString elfTitle (const ElfSymbol& symbol)
    {
        return symbol.name + "  " + hexAddress (symbol.address) + "  ·  ELF  ·  " + symbolSize (symbol);
    }

    /*! \brief Форматирует число как шестнадцатеричное слово.
     * \param bytes Байты от младшего к старшему.
     * \return Представление с префиксом.
     */
    QString rawHex (QByteArray bytes)
    {
        std::reverse (bytes.begin (), bytes.end ());
        return "0x" + QString::fromLatin1 (bytes.toHex ().toUpper ());
    }

    /*! \brief Проверяет принадлежность диапазона единственному банку.
     * \param bank Запись карты памяти.
     * \param address Начало чтения.
     * \param length Число байтов.
     * \return Истина, если весь диапазон помещается внутри банка.
     */
    bool containsBytes (const QJsonObject& bank, quint32 address, int length)
    {
        bool ok = false;
        const quint32 base = bank["base"].toString ().toUInt (&ok, 0);
        const int size = bank["size"].toInt ();
        return ok && size > 0 && length > 0 && address >= base && quint64 (base) + size <= (quint64 (1) << 32) &&
               quint64 (address) + length <= quint64 (base) + size;
    }

    /*! \brief Создаёт таблицу с построчным выбором и доступной навигацией.
     * \param headers Названия столбцов.
     * \return Таблица для добавления в компоновку.
     */
    QTableWidget* grid (const QStringList& headers)
    {
        auto* table = new QTableWidget (0, int (headers.size ()));
        table->setHorizontalHeaderLabels (headers);
        table->setEditTriggers (QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior (QAbstractItemView::SelectRows);
        table->setSelectionMode (QAbstractItemView::SingleSelection);
        table->verticalHeader ()->hide ();
        table->verticalHeader ()->setDefaultSectionSize (29);
        table->horizontalHeader ()->setStretchLastSection (true);
        table->setAlternatingRowColors (true);
        table->setShowGrid (false);
        table->setColumnWidth (0, 144);
        table->setColumnWidth (1, 84);
        table->setColumnWidth (2, 128);
        table->setColumnWidth (3, 110);
        return table;
    }

    /*! \brief Обновляет строку без сброса выделения.
     * \param table Таблица значений.
     * \param row Номер строки.
     * \param values Данные для отображения.
     */
    void cells (QTableWidget* table, int row, const QStringList& values)
    {
        for (int i = 0; i < values.size (); ++i)
        {
            if (!table->item (row, i))
            {
                table->setItem (row, i, new QTableWidgetItem ());
            }
            auto* item = table->item (row, i);
            item->setText (values[i]);
            item->setToolTip (values[i]);
        }
    }

    /*! \struct Filter
     * \brief Общая форма условий для поиска и наблюдения.
     */
    struct Filter
    {
        QComboBox* mode = new QComboBox; /*!< Вид сравнения. */
        QLineEdit* first = new QLineEdit; /*!< Первое число. */
        QLineEdit* last = new QLineEdit; /*!< Вторая граница. */

        /*! \brief Добавляет элементы ввода и адаптирует поля к условию.
         * \param line Строка формы.
         * \param watch Выбор режима наблюдения.
         */
        void setup (QHBoxLayout* line, bool watch)
        {
            mode->addItems ({watch ? txt ("Без условия", "No trigger") : txt ("Все значения", "Any value"), txt ("Равно", "Equal"),
                             txt ("Не равно", "Not equal"), txt ("Больше", "Above"), txt ("Меньше", "Below"), txt ("В диапазоне", "Between"),
                             txt ("Изменилось", "Changed"), txt ("Не изменилось", "Unchanged"), txt ("Возросло", "Increased"), txt ("Уменьшилось", "Decreased"),
                             txt ("На величину ±", "Delta ±")});
            mode->setAccessibleName (txt ("Условие", "Condition"));
            first->setAccessibleName (txt ("Значение или нижняя граница", "Value or lower bound"));
            last->setAccessibleName (txt ("Верхняя граница", "Upper bound"));
            first->setMinimumWidth (76);
            last->setMinimumWidth (76);
            last->setPlaceholderText (txt ("До", "To"));
            line->addWidget (mode);
            line->addWidget (first, 1);
            line->addWidget (last, 1);
            const auto update = [this] (int index)
            {
                first->setEnabled ((index >= Equal && index <= Range) || index == Delta);
                first->setPlaceholderText (index == Delta ? "+5 / -5" : index == Range ? txt ("От", "From") : txt ("Число", "Value"));
                last->setVisible (index == Range);
            };
            QObject::connect (mode, &QComboBox::currentIndexChanged, mode, update);
            update (Any);
        }

        /*! \brief Проверяет выбранные поля.
         * \return Фильтр либо пустой результат при неверном числе.
         */
        std::optional<Rule> get () const
        {
            return rule (Condition (mode->currentIndex ()), first->text (), last->text ());
        }
    };

    /*! \class Graph
     * \brief График истории выбранной переменной с отметками триггеров.
     */
    class Graph final: public QWidget
    {
    public:
        QList<Sample> data; /*!< Разделяемый с моделью список отсчётов. */
        Type type = U32; /*!< Формат данных. */

        /*! \brief Рисует шкалу значений и времени, пропуская NaN и бесконечности.
         * \param event Запрос перерисовки.
         */
        void paintEvent (QPaintEvent* event) override
        {
            Q_UNUSED (event)
            QPainter p (this);
            p.fillRect (rect (), palette ().base ());
            p.setPen (palette ().text ().color ());
            double low = qInf ();
            double high = -qInf ();
            for (const Sample& sample : data)
            {
                const double value = number (type, sample.bytes);
                if (std::isfinite (value))
                {
                    low = qMin (low, value);
                    high = qMax (high, value);
                }
            }
            if (low > high)
            {
                p.drawText (rect (), Qt::AlignCenter, txt ("Выберите переменную и запустите опрос", "Select a variable and start sampling"));
                return;
            }
            const QRectF plot = QRectF (rect ()).adjusted (105, 10, -10, -24);
            p.drawText (8, 17, QString::number (high, 'g', 6));
            p.drawText (8, int (plot.bottom ()), QString::number (low, 'g', 6));
            const qint64 start = data.first ().time;
            const qint64 span = qMax<qint64> (1, data.last ().time - start);
            p.drawText (8, height () - 5, QString::number (data.size ()) + " / " + QString::number (historyLimit));
            p.drawText (int (plot.left ()), height () - 5, QDateTime::fromMSecsSinceEpoch (start).toString ("HH:mm:ss.zzz"));
            p.drawText (width () - 100, height () - 5, QDateTime::fromMSecsSinceEpoch (data.last ().time).toString ("HH:mm:ss.zzz"));
            p.setPen (palette ().mid ().color ());
            p.drawRect (plot);
            p.setRenderHint (QPainter::Antialiasing);
            QPointF previous;
            bool valid = false;
            for (const Sample& sample : data)
            {
                const double value = number (type, sample.bytes);
                if (!std::isfinite (value))
                {
                    valid = false;
                    continue;
                }
                const QPointF point (plot.left () + plot.width () * (sample.time - start) / span,
                                     high == low ? plot.center ().y () : plot.bottom () - plot.height () * (value - low) / (high - low));
                p.setPen (QPen (night ? QColor ("#58d4c4") : QColor ("#007e70"), 1.8));
                if (valid)
                {
                    p.drawLine (previous, point);
                }
                else
                {
                    p.drawPoint (point);
                }
                if (sample.triggered)
                {
                    p.setPen (QPen (night ? QColor ("#ffbd68") : QColor ("#bd4a08"), 6, Qt::SolidLine, Qt::RoundCap));
                    p.drawPoint (point);
                }
                previous = point;
                valid = true;
            }
        }
    };
}

/*! \struct Watches::Panel
 * \brief Общее состояние двух страниц одного устройства.
 */
struct Watches::Panel
{
    Watches* owner; /*!< Страница наблюдения и контекст подключений. */
    DebugLink* link; /*!< Канал выбранного устройства. */
    QWidget* searchWidget; /*!< Страница поиска. */
    bool online = false; /*!< Предыдущее состояние подключения. */
    bool busy = false; /*!< Идёт опрос, запись или получение снимка. */
    bool scanning = false; /*!< Границы снимка зафиксированы до окончания чтения. */
    int revision = 0; /*!< Поколение подключения для проверки отложенных ответов. */
    QList<Watch> rows; /*!< Переменные в порядке опроса. */
    QMap<quint32, QString> map; /*!< Символы по адресам. */
    QList<ElfSymbol> variables; /*!< Переменные текущего ELF без функций. */
    QMap<quint32, QStringList> elfLabels; /*!< Имена и размеры переменных ELF по адресу. */
    QMap<QString, Choice> named; /*!< Обратный поиск по полной подписи либо однозначному имени. */
    QSet<QString> duplicates; /*!< Имена, требующие уточнения адреса. */
    QString mapPath; /*!< Путь к MAP в проекте. */
    QTimer timer; /*!< Интервал последовательного опроса. */
    QComboBox* input = new QComboBox; /*!< Адрес или символ MAP и ELF. */
    QComboBox* type = new QComboBox; /*!< Формат новой переменной. */
    QPushButton* importMap = button ("MAP", "open"); /*!< Загрузка карты. */
    QPushButton* add = button (txt ("Добавить", "Add"), "add", "primary"); /*!< Добавить переменную. */
    QPushButton* remove = button (txt ("Удалить", "Remove"), "close"); /*!< Удалить выбранную строку. */
    QPushButton* once = button (txt ("Прочитать", "Read"), "scan"); /*!< Один проход. */
    QCheckBox* poll = new QCheckBox (txt ("Опрос", "Poll")); /*!< Периодическое чтение. */
    QSpinBox* delay = new QSpinBox; /*!< Период опроса в мс. */
    QPushButton* csv = button ("CSV", "save"); /*!< Экспорт истории. */
    QPushButton* point = button (txt ("Точка записи", "Watchpoint")); /*!< Точка DWT. */
    QTableWidget* table = nullptr; /*!< Таблица наблюдений. */
    Graph* graph = new Graph; /*!< История выбранной переменной. */
    Filter trigger; /*!< Редактор триггера. */
    QCheckBox* halt = new QCheckBox (txt ("Остановить ядро", "Halt core")); /*!< Реакция на условие. */
    QPushButton* apply = button (txt ("Применить", "Apply")); /*!< Применить триггер. */
    QLineEdit* replacement = new QLineEdit; /*!< Новое значение в ОЗУ. */
    QPushButton* write = button (txt ("Записать", "Write"), "edit", "danger"); /*!< Подтверждаемая запись. */
    QLabel* status = label ("", "muted"); /*!< Сообщение наблюдения. */

    QComboBox* bank = new QComboBox; /*!< Банк ОЗУ. */
    QLineEdit* start = new QLineEdit; /*!< Адрес начала поиска. */
    QSpinBox* length = new QSpinBox; /*!< Длина снимка. */
    QComboBox* format = new QComboBox; /*!< Тип поиска. */
    QCheckBox* aligned = new QCheckBox (txt ("Выравнивание", "Aligned")); /*!< Фильтровать невыровненные адреса. */
    Filter criterion; /*!< Фильтр поиска. */
    QPushButton* initial = button (txt ("Новый поиск", "New search"), "scan", "primary"); /*!< Первый снимок. */
    QPushButton* narrow = button (txt ("Сузить", "Narrow")); /*!< Следующий снимок. */
    QPushButton* transfer = button (txt ("В наблюдение", "Add watch"), "add"); /*!< Передача найденной переменной. */
    QPushButton* breakpoint = button (txt ("Точка записи", "Watchpoint")); /*!< Точка DWT по результату поиска. */
    QTableWidget* results = nullptr; /*!< Текущая страница результатов. */
    QLabel* found = label ("", "muted"); /*!< Число результатов или ошибка. */
    QSpinBox* page = new QSpinBox; /*!< Страница результатов. */
    QList<Hit> hits; /*!< Совпадения текущего прохода. */
    QByteArray previous; /*!< Предыдущий снимок. */
    QByteArray current; /*!< Новый снимок. */
    quint32 base = 0; /*!< Базовый адрес обоих снимков. */
    int pass = 0; /*!< Номер прохода. */

    /*! \brief Создаёт элементы и связывает команды с одним каналом.
     * \param widget Владелец панелей.
     * \param channel Интерфейс устройства.
     */
    Panel (Watches* widget, DebugLink* channel): owner (widget), link (channel), searchWidget (new QWidget (widget))
    {
        setupWatches ();
        setupSearch ();
        refresh ();
    }

    /*! \brief Создаёт форму списка, графика и действий наблюдения. */
    void setupWatches ()
    {
        auto* layout = new QVBoxLayout (owner);
        auto* top = new QHBoxLayout;
        input->setEditable (true);
        input->setInsertPolicy (QComboBox::NoInsert);
        input->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
        input->setMinimumContentsLength (10);
        input->lineEdit ()->setPlaceholderText (txt ("Адрес или символ ELF / MAP", "Address or ELF / MAP symbol"));
        input->setAccessibleName (input->lineEdit ()->placeholderText ());
        input->completer ()->setFilterMode (Qt::MatchContains);
        input->completer ()->setCaseSensitivity (Qt::CaseInsensitive);
        type->addItems (names ());
        type->setPlaceholderText (txt ("Тип…", "Type…"));
        type->setCurrentIndex (U32);
        type->setAccessibleName (txt ("Тип переменной", "Variable type"));
        importMap->setToolTip (txt ("Загрузить символы из файла MAP", "Import symbols from a MAP file"));
        top->addWidget (importMap);
        top->addWidget (input, 1);
        top->addWidget (type);
        top->addWidget (add);
        top->addWidget (remove);
        layout->addLayout (top);

        auto* actions = new QHBoxLayout;
        delay->setRange (100, 60000);
        delay->setSingleStep (100);
        delay->setValue (500);
        delay->setSuffix (txt (" мс", " ms"));
        delay->setAccessibleName (txt ("Интервал опроса", "Poll interval"));
        csv->setToolTip (txt ("Сохранить до 4096 последних отсчётов каждой переменной", "Export up to 4096 latest samples per variable"));
        actions->addWidget (once);
        actions->addWidget (poll);
        actions->addWidget (delay);
        actions->addStretch ();
        actions->addWidget (point);
        actions->addWidget (csv);
        layout->addLayout (actions);
        table = grid ({txt ("Имя / адрес", "Name / address"), txt ("Тип", "Type"), txt ("Значение", "Value"), "HEX", txt ("Условие", "Condition"),
                       txt ("ELF · имя и размер", "ELF · name and size")});
        table->setColumnHidden (5, true);
        table->setColumnWidth (5, 172);
        table->setAccessibleName (txt ("Наблюдаемые переменные", "Watch list"));
        table->horizontalHeaderItem (0)->setToolTip (txt ("Двойной щелчок по строке меняет имя", "Double-click a row to rename the watch"));
        layout->addWidget (table, 3);

        auto* condition = new QHBoxLayout;
        trigger.setup (condition, true);
        halt->setToolTip (
            txt ("При срабатывании на очередном отсчёте запросить остановку ядра", "Request a core halt when this condition fires during sampling"));
        condition->addWidget (halt);
        condition->addWidget (apply);
        layout->addLayout (condition);
        graph->setMinimumHeight (83);
        graph->setAccessibleName (txt ("История значений по времени", "Value history over time"));
        layout->addWidget (graph, 2);
        auto* bottom = new QHBoxLayout;
        status->setWordWrap (true);
        status->setText (txt ("Введите адрес в ОЗУ или Flash.", "Enter a RAM or Flash address."));
        bottom->addWidget (status, 1);
        replacement->setPlaceholderText (txt ("Новое значение", "New value"));
        replacement->setAccessibleName (replacement->placeholderText ());
        replacement->setMaximumWidth (160);
        bottom->addWidget (replacement);
        bottom->addWidget (write);
        layout->addLayout (bottom);

        connect (importMap, &QPushButton::clicked, owner,
                 [this]
                 {
                     const QString path = QFileDialog::getOpenFileName (owner, txt ("Карта компоновщика", "Linker map"), mapPath, "MAP (*.map *.MAP);;*");
                     if (!path.isEmpty () && readMap (path))
                     {
                         changed ();
                     }
                 });
        connect (input, &QComboBox::currentTextChanged, owner,
                 [this] (const QString& text)
                 {
                     const auto choice = named.value (text.trimmed ());
                     if (choice.elf)
                     {
                         type->setCurrentIndex (-1);
                         status->setText (hexAddress (choice.symbol.address) + " · " + symbolSize (choice.symbol) +
                                          txt (" · Выберите тип чтения", " · Choose a representation"));
                     }
                     else if (duplicates.contains (text.trimmed ()))
                     {
                         status->setText (txt ("Несколько адресов. Выберите строку из списка.", "Several addresses. Choose an entry from the list."));
                     }
                 });
        connect (add, &QPushButton::clicked, owner,
                 [this]
                 {
                     const QString text = input->currentText ().trimmed ();
                     bool ok = false;
                     const quint32 address = text.toUInt (&ok, 0);
                     if (duplicates.contains (text))
                     {
                         status->setText (txt ("Несколько адресов. Выберите строку из списка.", "Several addresses. Choose an entry from the list."));
                         return;
                     }
                     if (type->currentIndex () < 0)
                     {
                         status->setText (txt ("Выберите представление значения.", "Choose a value representation."));
                         type->setFocus ();
                         return;
                     }
                     const auto kind = Type (type->currentIndex ());
                     if (named.contains (text))
                     {
                         const auto choice = named.value (text);
                         const auto& symbol = choice.symbol;
                         if (choice.elf && symbol.size && quint32 (Values::width (kind)) > symbol.size)
                         {
                             status->setText (txt ("Выбранный тип больше переменной ELF.", "Representation exceeds ELF variable size."));
                             return;
                         }
                         if (append (symbol.address, kind, symbol.name) && choice.elf && symbol.size > quint32 (Values::width (kind)))
                         {
                             status->setText (txt ("Чтение с начала переменной · ", "Reading from the start of the variable · ") +
                                              amount (Values::width (kind)) + " / " + symbolSize (symbol));
                         }
                     }
                     else if (ok)
                     {
                         append (address, kind, map.value (address));
                     }
                     else
                     {
                         status->setText (txt ("Нужен адрес или символ ELF / MAP.", "Enter an address or an ELF / MAP symbol."));
                     }
                 });
        connect (input->lineEdit (), &QLineEdit::returnPressed, add, &QPushButton::click);
        connect (remove, &QPushButton::clicked, owner,
                 [this]
                 {
                     const int index = table->currentRow ();
                     if (index >= 0 && !busy)
                     {
                         rows.removeAt (index);
                         table->removeRow (index);
                         select ();
                         changed ();
                     }
                 });
        connect (once, &QPushButton::clicked, owner, [this] { sample (); });
        connect (poll, &QCheckBox::toggled, owner,
                 [this] (bool checked)
                 {
                     if (checked)
                     {
                         timer.start (delay->value ());
                         sample ();
                     }
                     else
                     {
                         timer.stop ();
                     }
                 });
        connect (&timer, &QTimer::timeout, owner, [this] { sample (); });
        connect (delay, &QSpinBox::valueChanged, owner,
                 [this] (int ms)
                 {
                     timer.setInterval (ms);
                     changed ();
                 });
        connect (csv, &QPushButton::clicked, owner, [this] { exportCsv (); });
        connect (table, &QTableWidget::cellDoubleClicked, owner,
                 [this] (int row, int)
                 {
                     if (row < 0 || row >= rows.size ())
                     {
                         return;
                     }
                     const auto& item = rows.at (row);
                     bool accepted = false;
                     const QPointer<Watches> guard (owner);
                     const auto name =
                         QInputDialog::getText (owner, txt ("Имя переменной", "Watch name"), hexAddress (item.address), QLineEdit::Normal, item.name, &accepted)
                             .trimmed ()
                             .left (256);
                     if (guard && accepted && row < rows.size () && rows.at (row).name != name)
                     {
                         rows[row].name = name;
                         drawRow (row);
                         changed ();
                     }
                 });
        connect (table, &QTableWidget::currentCellChanged, owner,
                 [this] (int row, int, int old)
                 {
                     if (row != old)
                     {
                         select ();
                     }
                 });
        connect (point, &QPushButton::clicked, owner,
                 [this]
                 {
                     const Watch& item = rows.at (table->currentRow ());
                     link->watchpoint (item.address, Values::width (item.type));
                 });
        connect (apply, &QPushButton::clicked, owner,
                 [this]
                 {
                     const auto checked = trigger.get ();
                     if (!checked)
                     {
                         status->setText (txt ("Проверьте пороги условия.", "Check the trigger thresholds."));
                         return;
                     }
                     const int index = table->currentRow ();
                     auto& item = rows[index];
                     item.filter = *checked;
                     item.first = trigger.first->text ();
                     item.last = trigger.last->text ();
                     item.halt = halt->isChecked () && checked->op != Any;
                     item.matched = false;
                     drawRow (index);
                     status->setText (txt ("Условие обновлено.", "Trigger updated."));
                     changed ();
                 });
        connect (write, &QPushButton::clicked, owner, [this] { writeValue (); });
    }

    /*! \brief Создаёт элементы выбора диапазона и уточнения поиска. */
    void setupSearch ()
    {
        auto* layout = new QVBoxLayout (searchWidget);
        auto* top = new QHBoxLayout;
        for (const auto& entry : link->target["ram"].toArray ())
        {
            bank->addItem (entry.toObject ()["name"].toString (), entry.toObject ());
        }
        bank->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
        bank->setMinimumContentsLength (7);
        start->setMinimumWidth (110);
        start->setObjectName ("mono");
        length->setRange (1, snapshotLimit);
        length->setGroupSeparatorShown (false);
        format->addItems (names ());
        format->addItem (txt ("Все типы", "All types"));
        format->setCurrentIndex (All);
        aligned->setChecked (true);
        aligned->setToolTip (
            txt ("Снять для поиска упакованных переменных со смещением в один байт.", "Clear to include unaligned values at every byte offset."));
        top->addWidget (field (txt ("Банк ОЗУ", "RAM bank"), bank), 2);
        top->addWidget (field (txt ("Начало", "Start"), start), 2);
        top->addWidget (field (txt ("Байты", "Bytes"), length), 2);
        top->addWidget (field (txt ("Тип", "Type"), format));
        top->addWidget (aligned, 0, Qt::AlignBottom);
        layout->addLayout (top);
        auto* options = new QHBoxLayout;
        criterion.setup (options, false);
        criterion.mode->setCurrentIndex (Equal);
        criterion.first->setPlaceholderText (txt ("Например, 25", "For example, 25"));
        options->addWidget (initial);
        options->addWidget (narrow);
        layout->addLayout (options);

        results = grid ({txt ("Адрес", "Address"), txt ("Тип", "Type"), txt ("Сейчас", "Current"), txt ("Ранее", "Previous"), "HEX", "ELF / MAP"});
        results->setAccessibleName (txt ("Совпадения в ОЗУ", "RAM matches"));
        layout->addWidget (results, 1);
        found->setWordWrap (true);
        layout->addWidget (found);
        auto* actions = new QHBoxLayout;
        actions->addWidget (label (txt ("Страница", "Page")));
        page->setRange (1, 1);
        page->setAccessibleName (txt ("Страница результатов", "Result page"));
        actions->addWidget (page);
        actions->addStretch ();
        actions->addWidget (transfer);
        actions->addWidget (breakpoint);
        layout->addLayout (actions);
        connect (bank, &QComboBox::currentIndexChanged, owner, [this] { chooseBank (); });
        connect (start, &QLineEdit::textChanged, owner, [this] { resetSearch (); });
        connect (length, &QSpinBox::valueChanged, owner, [this] { resetSearch (); });
        connect (format, &QComboBox::currentIndexChanged, owner, [this] { resetSearch (); });
        connect (aligned, &QCheckBox::toggled, owner, [this] { resetSearch (); });
        connect (initial, &QPushButton::clicked, owner, [this] { snapshot (false); });
        connect (narrow, &QPushButton::clicked, owner, [this] { snapshot (true); });
        connect (page, &QSpinBox::valueChanged, owner, [this] { renderHits (); });
        connect (results, &QTableWidget::currentCellChanged, owner, [this] { refresh (); });
        connect (transfer, &QPushButton::clicked, owner,
                 [this]
                 {
                     const Hit hit = hits.at (selectedHit ());
                     const quint32 address = base + hit.offset;
                     found->setText (append (address, hit.type, map.value (address))
                                         ? txt ("Добавлено в наблюдение", "Added to watch list") + " · " + hexAddress (address)
                                         : status->text ());
                 });
        connect (results, &QTableWidget::cellDoubleClicked, transfer, &QPushButton::click);
        connect (breakpoint, &QPushButton::clicked, owner,
                 [this]
                 {
                     const Hit hit = hits.at (selectedHit ());
                     link->watchpoint (base + hit.offset, Values::width (hit.type));
                 });
        chooseBank ();
    }

    /*! \brief Отправляет уведомление о настройках проекта. */
    void changed () const
    {
        if (link->changed)
        {
            link->changed ();
        }
    }

    /*! \brief Проверяет целиком адрес переменной в ОЗУ.
     * \param address Начало значения.
     * \param kind Тип значения.
     * \return Признак принадлежности одному банку.
     */
    bool ram (quint32 address, Type kind) const
    {
        for (const auto& entry : link->target["ram"].toArray ())
        {
            if (containsBytes (entry.toObject (), address, Values::width (kind)))
            {
                return true;
            }
        }
        return false;
    }

    /*! \brief Возвращает индекс выбранного совпадения во всём списке.
     * \return Индекс или -1.
     */
    int selectedHit () const
    {
        const int row = results->currentRow ();
        return row < 0 ? -1 : (page->value () - 1) * pageRows + row;
    }

    /*! \brief Переключает доступность элементов при смене подключения. */
    void refresh ()
    {
        if (online && !link->online)
        {
            online = false;
            ++revision;
            busy = false;
            poll->setChecked (false);
            for (int i = 0; i < rows.size (); ++i)
            {
                rows[i].current.clear ();
                rows[i].matched = false;
                drawRow (i);
            }
            resetSearch ();
        }
        online = link->online;
        const int index = table->currentRow ();
        const bool selected = index >= 0 && index < rows.size ();
        const bool writable = selected && ram (rows[index].address, rows[index].type) && rows[index].address % Values::width (rows[index].type) == 0;
        const bool connected = online && !busy;
        const bool stopped = connected && link->halted;
        const bool hasRows = !rows.isEmpty ();
        if (!online || !hasRows)
        {
            poll->setChecked (false);
        }
        add->setEnabled (!busy);
        remove->setEnabled (selected && !busy);
        once->setEnabled (connected && hasRows);
        poll->setEnabled (online && hasRows);
        apply->setEnabled (selected);
        replacement->setEnabled (writable && online && link->halted);
        write->setEnabled (writable && stopped);
        write->setToolTip (txt ("Запись по выровненному адресу в ОЗУ при остановленном ядре", "RAM writes require alignment and a halted core"));
        point->setEnabled (stopped && writable);
        csv->setEnabled (std::any_of (rows.cbegin (), rows.cend (), [] (const Watch& row) { return !row.samples.isEmpty (); }));
        const int hit = selectedHit ();
        const bool match = hit >= 0 && hit < hits.size ();
        transfer->setEnabled (match && !busy);
        breakpoint->setEnabled (stopped && match && (base + hits[hit].offset) % Values::width (hits[hit].type) == 0);
        initial->setEnabled (connected && bank->count ());
        narrow->setEnabled (connected && !hits.isEmpty ());
        bank->setEnabled (!scanning);
        start->setEnabled (!scanning);
        length->setEnabled (!scanning);
        aligned->setEnabled (!scanning);
        format->setEnabled (!scanning);
    }

    /*! \brief Импортирует имена карты без изменения старой карты при ошибке.
     * \param path Локальный путь к карте.
     * \return Успех импорта.
     */
    bool readMap (const QString& path)
    {
        const auto local = QDir::fromNativeSeparators (path);
        QFile file (local);
        if (local.startsWith ("//") || !QDir::isAbsolutePath (local) || !QFileInfo (file).isFile () || !file.open (QIODevice::ReadOnly) ||
            file.size () > 32 * 1024 * 1024)
        {
            status->setText (txt ("Не удалось прочитать MAP до 32 МиБ.", "Cannot read MAP up to 32 MiB."));
            return false;
        }
        const auto symbolsByAddress = Values::symbols (QString::fromUtf8 (file.read (32 * 1024 * 1024 + 1)));
        if (symbolsByAddress.isEmpty ())
        {
            status->setText (txt ("В MAP не найдены символы.", "No symbols found in MAP."));
            return false;
        }
        map = symbolsByAddress;
        mapPath = path;
        rebuildSymbols ();
        importMap->setToolTip (path);
        status->setText (txt ("Символов в MAP — ", "MAP symbols · ") + QString::number (map.size ()));
        return true;
    }

    /*! \brief Объединяет таблицы ELF и MAP, исключая неоднозначный выбор по одному имени. */
    void rebuildSymbols ()
    {
        const auto text = input->currentText ();
        const bool previousSymbol = named.contains (text);
        named.clear ();
        duplicates.clear ();
        elfLabels.clear ();
        QStringList items;
        QMap<QString, Choice> aliases;
        const auto include = [this, &items, &aliases] (const QString& key, const Choice& choice)
        {
            if (named.contains (key))
            {
                return;
            }
            const auto& symbol = choice.symbol;
            if (aliases.contains (symbol.name))
            {
                const auto existing = aliases.value (symbol.name);
                if (existing.symbol.address != symbol.address || (existing.elf && choice.elf && existing.symbol.size != symbol.size))
                {
                    duplicates.insert (symbol.name);
                }
            }
            aliases.insert (symbol.name, choice);
            named.insert (key, choice);
            items.append (key);
        };
        for (auto it = map.cbegin (); it != map.cend (); ++it)
        {
            include (it.value () + "  " + hexAddress (it.key ()) + "  ·  MAP", {{it.value (), it.key ()}, false});
        }
        for (const auto& symbol : std::as_const (variables))
        {
            const auto key = elfTitle (symbol);
            if (!named.contains (key))
            {
                include (key, {symbol, true});
                elfLabels[symbol.address].append (symbol.name + " · " + symbolSize (symbol));
            }
        }
        /* Свободное имя не должно перекрывать числовой адрес или полную строку другого символа. */
        for (auto it = aliases.cbegin (); it != aliases.cend (); ++it)
        {
            bool address = false;
            it.key ().toUInt (&address, 0);
            if (address || named.contains (it.key ()))
            {
                duplicates.remove (it.key ());
            }
            else if (!duplicates.contains (it.key ()))
            {
                named.insert (it.key (), it.value ());
            }
        }
        items.sort (Qt::CaseInsensitive);
        {
            const QSignalBlocker blocker (input);
            input->clear ();
            input->addItems (items);
            input->setCurrentIndex (-1);
        }
        if (!previousSymbol || named.contains (text))
        {
            input->setEditText (text);
        }
        else
        {
            status->setText (txt ("Выберите переменную или введите адрес.", "Choose a variable or enter an address."));
        }
        table->setColumnHidden (5, variables.isEmpty ());
        for (int i = 0; i < rows.size (); ++i)
        {
            drawRow (i);
        }
        renderHits ();
    }

    /*! \brief Добавляет наблюдение, проверяя карту устройства и дубликаты.
     * \param address Адрес значения.
     * \param kind Размер и представление.
     * \param name Необязательное имя переменной.
     * \return Истина для новой переменной.
     */
    bool append (quint32 address, Type kind, const QString& name)
    {
        if (!ram (address, kind) && !containsBytes (link->target, address, Values::width (kind)))
        {
            status->setText (txt ("Переменная вне ОЗУ и Flash.", "Value outside RAM and Flash."));
            return false;
        }
        for (int i = 0; i < rows.size (); ++i)
        {
            if (rows[i].address == address && rows[i].type == kind)
            {
                table->setCurrentCell (i, 0);
                status->setText (txt ("Уже в наблюдении.", "Already watched."));
                return false;
            }
        }
        if (rows.size () >= rowLimit)
        {
            status->setText (txt ("До 128 переменных.", "Up to 128 variables."));
            return false;
        }
        const int row = int (rows.size ());
        rows.append (Watch {name, address, kind});
        table->insertRow (row);
        drawRow (row);
        table->setCurrentCell (row, 0);
        status->setText (hexAddress (address) + " · " + names ().at (kind));
        changed ();
        return true;
    }

    /*! \brief Обновляет строку значений и условие.
     * \param index Индекс наблюдения.
     */
    void drawRow (int index)
    {
        const auto& item = rows.at (index);
        const QString address = hexAddress (item.address);
        const bool valid = !item.current.isEmpty ();
        QString condition = trigger.mode->itemText (item.filter.op);
        if ((item.filter.op >= Equal && item.filter.op <= Range) || item.filter.op == Delta)
        {
            condition += " " + item.first;
        }
        if (item.filter.op == Range)
        {
            condition += " … " + item.last;
        }
        if (item.halt)
        {
            condition += " · Halt";
        }
        cells (table, index,
               {item.name.isEmpty () ? address : item.name + " · " + address, names ().at (item.type), valid ? display (item.type, item.current) : "—",
                valid ? rawHex (item.current) : "—", condition, elfLabels.value (item.address).join (", ")});
        const bool fired = valid && !item.samples.isEmpty () && item.samples.last ().triggered;
        table->item (index, 0)->setToolTip (table->item (index, 0)->text () + "\n" + txt ("Двойной щелчок меняет имя", "Double-click to rename"));
        table->item (index, 2)->setForeground (fired ? QBrush (night ? QColor ("#ffbd68") : QColor ("#bd4a08")) : QBrush ());
        if (table->currentRow () == index)
        {
            graph->data = item.samples;
            graph->type = item.type;
            graph->update ();
        }
    }

    /*! \brief Загружает триггер и историю при выборе другой переменной. */
    void select ()
    {
        const int index = table->currentRow ();
        replacement->clear ();
        if (index >= 0 && index < rows.size ())
        {
            const Watch& item = rows.at (index);
            trigger.mode->setCurrentIndex (item.filter.op);
            trigger.first->setText (item.first);
            trigger.last->setText (item.last);
            halt->setChecked (item.halt);
            graph->type = item.type;
            graph->data = item.samples;
            status->setText (hexAddress (item.address) + " · " + names ().at (item.type));
        }
        else
        {
            graph->data.clear ();
            trigger.mode->setCurrentIndex (Any);
            trigger.first->clear ();
            trigger.last->clear ();
            halt->setChecked (false);
        }
        graph->update ();
        refresh ();
    }

    /*! \brief Принимает отсчёт и проверяет условие триггера.
     * \param index Индекс переменной.
     * \param data Новое значение.
     */
    void record (int index, const QByteArray& data)
    {
        auto& item = rows[index];
        const Condition op = item.filter.op;
        const bool match = op != Any && matches (item.filter, item.type, data, item.current);
        const bool fired = match && (!item.matched || op >= Changed);
        item.current = data;
        item.matched = match;
        if (table->currentRow () == index)
        {
            graph->data.clear ();
        }
        if (item.samples.size () == historyLimit)
        {
            item.samples.removeFirst ();
        }
        item.samples.append ({QDateTime::currentMSecsSinceEpoch (), data, fired});
        drawRow (index);
        if (fired)
        {
            const QString text = txt ("Триггер", "Trigger") + " · " + hexAddress (item.address) + " · " + display (item.type, data);
            status->setText (text);
            if (link->log)
            {
                link->log (text);
            }
            if (item.halt && !link->halted && link->pause)
            {
                poll->setChecked (false);
                link->pause ();
            }
        }
    }

    /*! \brief Начинает очередной проход без наложения на предыдущий. */
    void sample ()
    {
        if (!link->online || busy || rows.isEmpty ())
        {
            return;
        }
        busy = true;
        refresh ();
        readRow (0);
    }

    /*! \brief Последовательно читает переменные, не создавая очередь опросов.
     * \param index Индекс следующей переменной.
     */
    void readRow (int index)
    {
        if (!link->online || index >= rows.size ())
        {
            busy = false;
            refresh ();
            return;
        }
        const Watch& item = rows.at (index);
        const int size = Values::width (item.type);
        link->read (item.address, size, item.address % size ? 8 : size * 8,
                    [this, guard = QPointer<Watches> (owner), cycle = revision, index, size] (QByteArray data, QString error)
                    {
                        if (!guard || cycle != revision)
                        {
                            return;
                        }
                        if (!error.isEmpty () || data.size () != size)
                        {
                            rows[index].current.clear ();
                            rows[index].matched = false;
                            drawRow (index);
                            poll->setChecked (false);
                            status->setText (error.isEmpty () ? txt ("Неполный ответ.", "Incomplete reply.") : error);
                            busy = false;
                            refresh ();
                            return;
                        }
                        record (index, data);
                        if (guard && cycle == revision)
                        {
                            readRow (index + 1);
                        }
                    });
    }

    /*! \brief Запрашивает подтверждение записи в ОЗУ и выполняет контрольное чтение. */
    void writeValue ()
    {
        const int index = table->currentRow ();
        if (busy || index < 0 || !link->online || !link->halted)
        {
            return;
        }
        const Watch& item = rows.at (index);
        const int size = Values::width (item.type);
        const quint32 address = item.address;
        const Type kind = item.type;
        const QByteArray data = encode (kind, replacement->text ());
        if (data.isEmpty () || !ram (address, kind) || address % size)
        {
            status->setText (txt ("Проверьте тип и диапазон числа.", "Check the value and its type."));
            return;
        }
        poll->setChecked (false);
        const int cycle = revision;
        const QPointer<Watches> guard (owner);
        const QString prompt = txt ("Записать в ОЗУ", "Write to RAM") + " " + hexAddress (address) + " (" + names ().at (kind) + ")?\n" +
                               (item.current.isEmpty () ? "—" : display (kind, item.current)) + " → " + display (kind, data) + " (" + rawHex (data) + ")";
        const auto answer =
            QMessageBox::question (owner, txt ("Подтверждение записи", "Confirm write"), prompt, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (!guard || cycle != revision || answer != QMessageBox::Yes || !link->online || !link->halted || !ram (address, kind))
        {
            return;
        }
        busy = true;
        refresh ();
        const int bits = size * 8;
        link->write (address, data, bits,
                     [this, guard, cycle, index, data, size, bits, address] (QString error)
                     {
                         if (!guard || cycle != revision)
                         {
                             return;
                         }
                         if (!error.isEmpty ())
                         {
                             status->setText (error);
                             busy = false;
                             refresh ();
                             return;
                         }
                         link->read (address, size, bits,
                                     [this, guard, cycle, index, data] (QByteArray bytes, QString readError)
                                     {
                                         if (!guard || cycle != revision)
                                         {
                                             return;
                                         }
                                         if (!readError.isEmpty () || bytes != data)
                                         {
                                             rows[index].current.clear ();
                                             rows[index].matched = false;
                                             drawRow (index);
                                             status->setText (txt ("Запись не подтверждена. ", "Write not verified. ") + readError);
                                         }
                                         else
                                         {
                                             record (index, bytes);
                                             status->setText (txt ("Запись проверена.", "Write verified."));
                                             if (index == table->currentRow ())
                                             {
                                                 replacement->clear ();
                                             }
                                         }
                                         busy = false;
                                         refresh ();
                                     });
                     });
    }

    /*! \brief Выгружает все сохранённые отсчёты и метки срабатывания в CSV UTF-8. */
    void exportCsv ()
    {
        const QString path = QFileDialog::getSaveFileName (owner, txt ("История наблюдения", "Watch history"), "watches.csv", "CSV (*.csv)");
        if (path.isEmpty ())
        {
            return;
        }
        QSaveFile file (path);
        if (!file.open (QIODevice::WriteOnly))
        {
            status->setText (file.errorString ());
            return;
        }
        QTextStream out (&file);
        out.setEncoding (QStringConverter::Utf8);
        out.setGenerateByteOrderMark (true);
        out << "utc,name,address,type,value,hex,triggered\r\n";
        for (const Watch& item : std::as_const (rows))
        {
            QString title = item.name;
            if (!title.trimmed ().isEmpty () && QString ("=+-@").contains (title.trimmed ().front ()))
            {
                title.prepend ('\'');
            }
            title.replace ('"', "\"\"");
            const QString prefix = ",\"" + title + "\"," + hexAddress (item.address) + "," + names ().at (item.type) + ",";
            for (const auto& sample : item.samples)
            {
                out << QDateTime::fromMSecsSinceEpoch (sample.time, QTimeZone::UTC).toString (Qt::ISODateWithMs) << prefix << display (item.type, sample.bytes)
                    << ',' << rawHex (sample.bytes) << ',' << int (sample.triggered) << "\r\n";
            }
        }
        out.flush ();
        const bool ok = out.status () == QTextStream::Ok && file.commit ();
        status->setText (ok ? txt ("История сохранена.", "History saved.") : file.errorString ());
    }

    /*! \brief Устанавливает границы нового банка поиска. */
    void chooseBank ()
    {
        const auto item = bank->currentData ().toJsonObject ();
        start->setText (item["base"].toString ());
        length->setMaximum (qBound (1, item["size"].toInt (), snapshotLimit));
        length->setValue (length->maximum ());
        resetSearch ();
    }

    /*! \brief Сбрасывает совпадения при изменении границ или типа поиска. */
    void resetSearch ()
    {
        pass = 0;
        scanning = false;
        current.clear ();
        previous.clear ();
        hits.clear ();
        page->setRange (1, 1);
        page->setSuffix (" / 1");
        results->setRowCount (0);
        found->setText (bank->count () ? txt ("Первый поиск создаёт снимок ОЗУ. Для сравнения выберите условие и нажмите «Сузить».",
                                              "Start a search to capture RAM. Choose a comparison and click Narrow for the next snapshot.")
                                       : txt ("В профиле нет банков ОЗУ.", "No RAM banks in the target profile."));
        refresh ();
    }

    /*! \brief Запрашивает полный снимок без потери предыдущего при ошибке.
     * \param refine Продолжать сужение по ранее найденным адресам.
     */
    void snapshot (bool refine)
    {
        const auto filter = criterion.get ();
        if (!filter)
        {
            found->setText (txt ("Введите число или корректный диапазон.", "Enter a number or a valid range."));
            return;
        }
        if (!refine && filter->op >= Changed)
        {
            found->setText (txt ("Сначала выберите «Все значения» или числовое условие.", "Select Any value or a numeric condition first."));
            return;
        }
        bool ok = false;
        const quint32 address = start->text ().trimmed ().toUInt (&ok, 0);
        const int size = length->value ();
        const Type kind = Type (format->currentIndex ());
        const bool natural = aligned->isChecked ();
        if (!ok || size < Values::width (kind) || !containsBytes (bank->currentData ().toJsonObject (), address, size))
        {
            found->setText (txt ("Проверьте адрес и длину в выбранном банке ОЗУ.", "Check address and length within the selected RAM bank."));
            return;
        }
        if (!link->online || busy || (refine && (hits.isEmpty () || address != base || current.size () != size)))
        {
            return;
        }
        busy = true;
        scanning = true;
        refresh ();
        found->setText (txt ("Чтение ОЗУ…", "Reading RAM…") + " " + amount (size));
        link->read (address, size, 8,
                    [this, guard = QPointer<Watches> (owner), cycle = revision, refine, filter, address, size, kind, natural] (QByteArray data, QString error)
                    {
                        if (!guard || cycle != revision)
                        {
                            return;
                        }
                        scanning = false;
                        if (!error.isEmpty () || data.size () != size)
                        {
                            found->setText (error.isEmpty () ? txt ("Получен неполный снимок.", "Incomplete snapshot.") : error);
                        }
                        else
                        {
                            previous = refine ? current : QByteArray ();
                            current = std::move (data);
                            base = address;
                            hits = search (address, kind, natural, *filter, current, previous, hits);
                            pass = refine ? pass + 1 : 1;
                            {
                                QSignalBlocker block (page);
                                page->setRange (1, qMax (1, int ((hits.size () + pageRows - 1) / pageRows)));
                                page->setValue (1);
                                page->setSuffix (" / " + QString::number (page->maximum ()));
                            }
                            renderHits ();
                            found->setText (txt ("Снимок %1 · совпадений %2", "Snapshot %1 · %2 matches").arg (pass).arg (hits.size ()));
                        }
                        busy = false;
                        refresh ();
                    });
    }

    /*! \brief Выводит страницу результатов с текущим и предыдущим значением. */
    void renderHits ()
    {
        const int offset = (page->value () - 1) * pageRows;
        const int count = qBound (0, int (hits.size ()) - offset, pageRows);
        results->setRowCount (count);
        const QStringList types = names ();
        for (int i = 0; i < count; ++i)
        {
            const auto& hit = hits.at (offset + i);
            const int size = Values::width (hit.type);
            const auto now = current.sliced (hit.offset, size);
            const QString earlier = previous.isEmpty () ? "—" : display (hit.type, QByteArrayView (previous).sliced (hit.offset, size));
            const quint32 address = base + hit.offset;
            auto labels = elfLabels.value (address);
            if (map.contains (address))
            {
                labels.append (map.value (address));
            }
            cells (results, i, {hexAddress (address), types.at (hit.type), display (hit.type, now), earlier, rawHex (now), labels.join (", ")});
        }
        if (count)
        {
            results->setCurrentCell (0, 0);
        }
        refresh ();
    }
};

Watches::Watches (DebugLink* link, QWidget* parent): QWidget (parent), panel (std::make_unique<Panel> (this, link)) {}

Watches::~Watches () = default;

QWidget*
Watches::searchPage ()
{
    return panel->searchWidget;
}

void
Watches::load (const QJsonObject& options)
{
    Panel& view = *panel;
    ++view.revision;
    view.busy = false;
    view.poll->setChecked (false);
    view.rows.clear ();
    view.table->setRowCount (0);
    view.resetSearch ();
    view.map.clear ();
    view.named.clear ();
    view.input->clear ();
    const QSignalBlocker block (view.delay);
    view.delay->setValue (options["interval"].toInt (500));
    view.mapPath = options["map"].toString ();
    if (view.mapPath.isEmpty () || !view.readMap (view.mapPath))
    {
        view.rebuildSymbols ();
    }
    const auto types = names ();
    for (const auto& value : options["items"].toArray ())
    {
        if (view.rows.size () >= rowLimit)
        {
            break;
        }
        const QJsonObject json = value.toObject ();
        bool ok = false;
        const quint32 address = json["address"].toString ().toUInt (&ok, 0);
        const int index = int (types.indexOf (json["type"].toString ()));
        if (!ok || index < 0 || (!view.ram (address, Type (index)) && !containsBytes (view.link->target, address, Values::width (Type (index)))))
        {
            continue;
        }
        Watch item {json["name"].toString ().left (256), address, Type (index)};
        item.first = json["first"].toString ();
        item.last = json["last"].toString ();
        const int op = json["condition"].toInt ();
        if (op > Any && op <= Delta)
        {
            item.filter = rule (Condition (op), item.first, item.last).value_or (Rule {});
            item.halt = item.filter.op != Any && json["halt"].toBool ();
        }
        const int position = int (view.rows.size ());
        view.rows.append (item);
        view.table->insertRow (position);
        view.drawRow (position);
    }
    if (!view.rows.isEmpty ())
    {
        view.table->setCurrentCell (0, 0);
    }
    view.select ();
}

void
Watches::setElf (const ElfImage& image)
{
    Panel& view = *panel;
    view.variables.clear ();
    for (const auto& symbol : image.symbols)
    {
        if (!symbol.function && !symbol.name.isEmpty ())
        {
            view.variables.append (symbol);
        }
    }
    view.rebuildSymbols ();
}

void
Watches::selectAddress (quint32 address)
{
    Panel& view = *panel;
    QString text = hexAddress (address);
    if (view.elfLabels.value (address).size () == 1)
    {
        for (const auto& symbol : std::as_const (view.variables))
        {
            if (symbol.address == address)
            {
                text = elfTitle (symbol);
                break;
            }
        }
    }
    view.input->setEditText (text);
    view.type->setCurrentIndex (-1);
    view.type->setFocus ();
}

QJsonObject
Watches::save () const
{
    const Panel& view = *panel;
    QJsonArray items;
    for (const auto& item : view.rows)
    {
        items.append (QJsonObject {{"name", item.name},
                                   {"address", hexAddress (item.address)},
                                   {"type", names ().at (item.type)},
                                   {"condition", int (item.filter.op)},
                                   {"first", item.first},
                                   {"last", item.last},
                                   {"halt", item.halt}});
    }
    return {{"interval", view.delay->value ()}, {"map", view.mapPath}, {"items", items}};
}

void
Watches::refresh ()
{
    panel->refresh ();
}

QString
Watches::symbol (quint32 address) const
{
    return Values::symbol (panel->map, address);
}
