/*!
 * \file mapeditor.cpp
 * \brief Редактор карты с выборочным заполнением по файлу CFG и данным OpenOCD.
 * \version 0.10.0
 * \date 2026-12-30
 */

#include "mapeditor.h"
#include "core.h"
#include "desk.h"
#include "mapimport.h"

#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QtConcurrentRun>

QJsonObject
withMemoryMap (QJsonObject target, const QJsonObject& map)
{
    for (const QString& name : {"base", "size", "pageSize", "sectors", "ram", "writableSize", "eraseSupported"})
    {
        target.insert (name, map.value (name));
    }
    if (map["microsemi"].toBool () && map["envmSize"].toInt () > 0 && !target.contains ("envmSize"))
    {
        target.insert ("microsemi", true);
        target.insert ("envmSize", map.value ("envmSize"));
        target.insert ("eraseSupported", false);
    }
    return target;
}

/*!
 * \brief Добавляет поле общей характеристики памяти и связанную подпись.
 * \param line Строка параметров.
 * \param label Подпись с клавишей быстрого перехода.
 * \param value Исходное значение.
 * \return Поле ввода.
 */
static QLineEdit*
mapField (QHBoxLayout* line, const QString& label, const QString& value)
{
    auto* entry = new QLineEdit (value);
    auto* caption = UiKit::label (label, "caption");
    caption->setBuddy (entry);
    entry->setObjectName ("mono");
    line->addWidget (caption);
    line->addWidget (entry, 1);
    return entry;
}

/*!
 * \brief Создаёт таблицу с подписанными столбцами и управлением клавиатурой.
 * \param headers Подписи столбцов.
 * \param hint Подсказка о содержании таблицы.
 * \return Таблица областей памяти.
 */
static QTableWidget*
mapTable (const QStringList& headers, const QString& hint)
{
    auto* table = new QTableWidget (0, headers.size ());
    table->setHorizontalHeaderLabels (headers);
    table->horizontalHeader ()->setSectionResizeMode (QHeaderView::Stretch);
    table->verticalHeader ()->setVisible (false);
    table->verticalHeader ()->setDefaultSectionSize (36);
    table->setSelectionMode (QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors (true);
    table->setEditTriggers (QAbstractItemView::DoubleClicked | QAbstractItemView::SelectedClicked | QAbstractItemView::EditKeyPressed |
                            QAbstractItemView::AnyKeyPressed);
    table->setAccessibleDescription (hint);
    table->setToolTip (hint);
    table->setMinimumHeight (108);
    return table;
}

/*!
 * \brief Создаёт ячейки таблицы и защищает расчётные значения от правки.
 * \param table Таблица для добавления строки.
 * \param fields Исходные текстовые значения.
 * \param readOnly Индексы вычисляемых столбцов.
 * \param row Номер вставляемой строки либо минус один для добавления в конец.
 */
static void
appendRegion (QTableWidget* table, const QStringList& fields, const QList<int>& readOnly, int row = -1)
{
    const QSignalBlocker guard (table);
    if (row < 0)
    {
        row = table->rowCount ();
    }
    table->insertRow (row);
    for (int col = 0; col < fields.size (); ++col)
    {
        auto* item = new QTableWidgetItem (fields.at (col));
        if (readOnly.contains (col))
        {
            item->setFlags (item->flags () & ~Qt::ItemIsEditable);
            item->setForeground (table->palette ().color (QPalette::PlaceholderText));
        }
        table->setItem (row, col, item);
    }
}

/*!
 * \brief Сжимает последовательные секторы одинакового размера в одну строку.
 * \param flash Таблица секторов Flash.
 * \param target Исходный профиль.
 */
static void
fillFlash (QTableWidget* flash, const QJsonObject& target)
{
    const auto sizes = target["sectors"].toArray ();
    const auto page = target["pageSize"].toInt ();
    if (sizes.isEmpty () && page > 0)
    {
        const auto size = target["size"].toInt ();
        appendRegion (flash, {"", size > 0 && size % page == 0 ? QString::number (size / page) : QString (), QString::number (page), ""}, {0, 3});
    }
    for (qsizetype first = 0; first < sizes.size ();)
    {
        qsizetype next = first + 1;
        while (next < sizes.size () && sizes.at (first) == sizes.at (next))
        {
            ++next;
        }
        appendRegion (flash, {"", QString::number (next - first), QString::number (sizes.at (first).toInt ()), ""}, {0, 3});
        first = next;
    }
}

/*!
 * \brief Заполняет таблицу банков ОЗУ из профиля.
 * \param ram Таблица банков.
 * \param banks Области с адресом, размером и шагом постраничного просмотра.
 */
static void
fillRam (QTableWidget* ram, const QJsonArray& banks)
{
    for (const auto& value : banks)
    {
        const auto bank = value.toObject ();
        appendRegion (
            ram,
            {bank["name"].toString (), bank["base"].toString (), QString::number (bank["size"].toInt ()), QString::number (bank["pageSize"].toInt (256)), ""},
            {4});
    }
}

/*!
 * \brief Вычисляет границы групп Flash и формирует компактную геометрию.
 * \param flash Таблица групп.
 * \param map Карта с общим адресом и размером Flash.
 * \param total Сумма размеров всех групп или минус один при ошибке ввода.
 * \param ru Выбор русского языка.
 * \return Описание ошибки или пустая строка.
 */
static QString
readFlash (QTableWidget* flash, QJsonObject& map, qint64& total, bool ru)
{
    const QSignalBlocker guard (flash);
    bool ok = false;
    const qint64 base = map.value ("base").toString ().toUInt (&ok, 0);
    QJsonArray sectors;
    total = 0;
    int pages = 0;
    QString error;
    for (int row = 0; row < flash->rowCount (); ++row)
    {
        const int count = flash->item (row, 1)->text ().toInt ();
        const int bytes = flash->item (row, 2)->text ().toInt ();
        const bool valid = count > 0 && bytes > 0 && count <= 65536 - pages;
        const qint64 start = base + total;
        flash->item (row, 0)->setText (ok && total >= 0 && start <= 0xffffffffLL ? UiKit::hexAddress (start) : "—");
        flash->item (row, 3)->setText (valid ? QString::number (qint64 (count) * bytes) : "—");
        if (!valid || !error.isEmpty ())
        {
            if (error.isEmpty ())
            {
                error = QString (ru ? "Группа %1. Нужны положительные целые числа. Всего доступно до 65 536 страниц."
                                    : "Group %1. Use positive integers and at most 65,536 pages in total.")
                            .arg (row + 1);
            }
            total = -1;
            continue;
        }
        pages += count;
        total += qint64 (count) * bytes;
        if (flash->rowCount () == 1)
        {
            map["pageSize"] = bytes;
        }
        else
        {
            for (int index = 0; index < count; ++index)
            {
                sectors.append (bytes);
            }
        }
    }
    if (!sectors.isEmpty ())
    {
        map["sectors"] = sectors;
    }
    if (error.isEmpty () && total > 0 && total != map.value ("size").toInt ())
    {
        return ru ? "Сумма размеров групп не совпадает с объёмом Flash." : "Group sizes do not add up to the Flash size.";
    }
    return error;
}

/*!
 * \brief Вычисляет число страниц каждого банка ОЗУ с учётом неполной последней страницы.
 * \param ram Таблица банков.
 * \return Массив банков для валидации.
 */
static QJsonArray
readRam (QTableWidget* ram)
{
    const QSignalBlocker guard (ram);
    QJsonArray banks;
    for (int row = 0; row < ram->rowCount (); ++row)
    {
        const int size = ram->item (row, 2)->text ().toInt ();
        const int step = ram->item (row, 3)->text ().toInt ();
        ram->item (row, 4)->setText (size > 0 && step > 0 ? QString::number (1 + (size - 1) / step) : "—");
        banks.append (QJsonObject {
            {"name", ram->item (row, 0)->text ().trimmed ()}, {"base", ram->item (row, 1)->text ().trimmed ()}, {"size", size}, {"pageSize", step}});
    }
    return banks;
}

/*!
 * \class MapRead
 * \brief Удерживает диалог до завершения чтения, включая отмену по Esc.
 */
class MapRead final: public QDialog
{
public:
    /*!
     * \brief Показывает ход чтения и журнал OpenOCD.
     * \param parent Окно редактора.
     * \param ru Выбор русского языка.
     */
    explicit MapRead (QWidget* parent, bool ru): QDialog (parent)
    {
        setWindowTitle (ru ? "Чтение карты с платы" : "Read board geometry");
        resize (620, 280);
        auto* layout = new QVBoxLayout (this);
        auto* progress = new QProgressBar;
        progress->setRange (0, 0);
        layout->addWidget (progress);
        details = new QPlainTextEdit;
        details->setReadOnly (true);
        details->setMaximumBlockCount (160);
        layout->addWidget (details);
        cancel = UiKit::button (ru ? "Отмена" : "Cancel");
        layout->addWidget (cancel, 0, Qt::AlignRight);
        connect (cancel, &QPushButton::clicked, this, &MapRead::reject);
        stopping = ru ? "Останавливаю…" : "Canceling…";
    }

    /*!
     * \brief Выполняет чтение в рабочем потоке.
     * \param request Настройки соединения.
     * \param target Профиль без требования готовой карты.
     * \return Данные платы, причина ошибки или пустой объект при отмене.
     */
    QJsonObject collect (QJsonObject request, QJsonObject target)
    {
        QFutureWatcher<QJsonObject> watcher;
        connect (&watcher, &QFutureWatcher<QJsonObject>::finished, this, &QDialog::accept);
        const auto log = [this] (const QString& line)
        { QMetaObject::invokeMethod (this, [this, line] { details->appendPlainText (line); }, Qt::QueuedConnection); };
        watcher.setFuture (QtConcurrent::run ([this, request, target, log] { return readBoardMap (request, target, log, canceled); }));
        if (exec () != QDialog::Accepted)
        {
            canceled.store (true);
        }
        watcher.waitForFinished ();
        if (canceled.load ())
        {
            return {};
        }
        const auto result = watcher.result ();
        if (!result.value ("error").toString ().isEmpty ())
        {
            QMessageBox error (QMessageBox::Warning, windowTitle (), {}, QMessageBox::Ok, parentWidget ());
            error.setTextFormat (Qt::PlainText);
            error.setText (result["error"].toString ());
            error.setDetailedText (details->toPlainText ());
            error.exec ();
            return {};
        }
        return result;
    }

    /*! \brief Запрашивает отмену без разрушения владельца рабочего потока. */
    void reject () override
    {
        canceled.store (true);
        cancel->setEnabled (false);
        cancel->setText (stopping);
    }

private:
    std::atomic_bool canceled = false; /*!< Признак отмены для OpenOCD. */
    QPushButton* cancel; /*!< Запрос остановки. */
    QPlainTextEdit* details; /*!< Последние сообщения OpenOCD. */
    QString stopping; /*!< Подпись при отмене. */
};

/*!
 * \brief Запрашивает параметры соединения без выполнения CFG до подтверждения.
 * \param parent Диалог карты.
 * \param target Профиль из редактора или каталога.
 * \param profiles Установленные сборки и программаторы.
 * \param source Название источника для просмотра.
 * \param ru Выбор русского языка.
 * \return Параметры запроса либо пустой объект при отмене.
 */
static QJsonObject
boardRequest (QWidget* parent, const QJsonObject& target, const QJsonObject& profiles, QString& source, bool ru)
{
    QDialog dialog (parent);
    dialog.setWindowTitle (ru ? "Считать карту памяти с платы" : "Read memory map from board");
    dialog.resize (560, 410);
    const auto id = target["id"].toString ().trimmed ();
    const auto cfg = target["targetCfg"].toString ().trimmed ();
    const auto allowed = target["probes"].toArray ();
    if (id.isEmpty () || cfg.isEmpty () || allowed.isEmpty ())
    {
        QMessageBox::information (parent, dialog.windowTitle (),
                                  ru ? "Задайте ID микроконтроллера, targetCfg и подходящие программаторы в профиле. Карта памяти пока не требуется."
                                     : "Specify the MCU ID, targetCfg and supported probes in the profile. A memory map is not yet required.");
        return {};
    }
    auto* layout = new QVBoxLayout (&dialog);
    auto* title = UiKit::label (id + "  ·  " + cfg, "group");
    title->setWordWrap (true);
    layout->addWidget (title);
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy (QFormLayout::AllNonFixedFieldsGrow);
    form->setSpacing (10);
    layout->addLayout (form);
    auto* model = new QComboBox;
    auto* engine = new QComboBox;
    auto* bus = new QComboBox;
    auto* adapter = new QComboBox;
    adapter->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
    adapter->setMinimumContentsLength (10);
    auto* rescan = UiKit::button ({}, "cycle");
    rescan->setToolTip (ru ? "Обновить список USB" : "Refresh USB list");
    auto* instances = new QHBoxLayout;
    instances->addWidget (adapter, 1);
    instances->addWidget (rescan);
    auto* port = new QLineEdit;
    port->setPlaceholderText (ru ? "Авто" : "Auto");
    auto* speed = new QSpinBox;
    speed->setRange (1, 50000);
    speed->setSuffix (ru ? " кГц" : " kHz");
    speed->setValue (1000);
    form->addRow (ru ? "Программатор" : "Probe", model);
    form->addRow (ru ? "Серийный номер / USB" : "Serial / USB", instances);
    form->addRow (ru ? "Порт FlashPro" : "FlashPro port", port);
    form->addRow (ru ? "Интерфейс" : "Transport", bus);
    form->addRow (ru ? "Частота" : "Clock", speed);
    form->addRow ("OpenOCD", engine);
    auto* info = UiKit::label (
        ru ? "OpenOCD выполнит выбранные CFG. Используйте только доверенные файлы. Программа не запрашивает сброс, остановку ядра, запись или стирание."
           : "OpenOCD executes the selected CFG files. Use trusted configurations only. The application does not request reset, halt, write or erase.",
        "muted");
    info->setWordWrap (true);
    layout->addWidget (info);
    auto* status = UiKit::label ({}, "warning");
    status->setWordWrap (true);
    layout->addWidget (status);
    auto* actions = new QHBoxLayout;
    layout->addLayout (actions);
    auto* back = UiKit::button (ru ? "Отмена" : "Cancel");
    auto* read = UiKit::button (ru ? "Считать" : "Read", "read", "primary");
    actions->addStretch ();
    actions->addWidget (back);
    actions->addWidget (read);
    engine->addItem (ru ? "Автовыбор" : "Automatic", "auto");
    for (const auto& entry : profiles["engines"].toArray ())
    {
        const auto row = entry.toObject ();
        if (row["available"].toBool () && (!target["microsemi"].toBool () || row["microsemi"].toBool ()))
        {
            engine->addItem (row["name"].toString (row["id"].toString ()), row["id"].toString ());
            engine->setItemData (engine->count () - 1, row["exe"].toString (), Qt::ToolTipRole);
        }
    }
    for (const auto& entry : profiles["probes"].toArray ())
    {
        const auto row = entry.toObject ();
        if (allowed.contains (row["id"]))
        {
            model->addItem (row["name"].toString (row["id"].toString ()), row);
        }
    }
    const auto check = [&]
    {
        const auto selected = adapter->currentData ().toJsonObject ();
        const bool multiple = adapter->currentIndex () == 0 && adapter->count () > 2;
        const bool ambiguous = selected["ambiguous"].toBool ();
        const bool unavailable = adapter->count () < 2;
        const QString message = model->count () == 0   ? (ru ? "Сохраните профиль программатора в каталоге." : "Save the probe profile in the catalog first.")
                                : engine->count () < 2 ? (ru ? "Добавьте совместимую сборку OpenOCD." : "Add a compatible OpenOCD build.")
                                : unavailable          ? (ru ? "Подключите программатор и обновите список USB." : "Connect the probe and refresh USB.")
                                : multiple             ? (ru ? "Выберите конкретный экземпляр." : "Select one probe.")
                                : ambiguous            ? (ru ? "Нельзя однозначно определить экземпляр. Оставьте подключённым один программатор этого типа."
                                                             : "Cannot identify a unique probe. Connect only one probe of this type.")
                                : bus->count ()        ? QString ()
                                                       : (ru ? "Нет совместимого интерфейса." : "No compatible transport.");
        status->setText (message);
        read->setEnabled (message.isEmpty ());
        adapter->setToolTip (selected["path"].toString ());
    };
    const auto refresh = [&]
    {
        const QSignalBlocker guard (adapter);
        const auto row = model->currentData ().toJsonObject ();
        const auto transport = bus->currentText ();
        form->setRowVisible (port, row["flashPro"].toBool ());
        bus->clear ();
        for (const auto& value : row["transports"].toArray ())
        {
            if (value == "jtag" || (value == "swd" && !target["microsemi"].toBool () && !row["flashPro"].toBool ()))
            {
                bus->addItem (value.toString ().toUpper (), value.toString ());
            }
        }
        bus->setCurrentText (transport);
        adapter->clear ();
        adapter->addItem (ru ? "Авто" : "Auto", QJsonObject {});
        if (!row.isEmpty ())
        {
            for (const auto& entry : discoverProbes ({row}))
            {
                const auto probe = entry.toObject ();
                const auto serial = probe["serial"].toString ();
                const auto path = probe["path"].toString ();
                const int usb = path.indexOf ("USB(");
                adapter->addItem (serial.isEmpty () ? (usb >= 0 ? path.mid (usb) : path.right (42)) : serial, probe);
                adapter->setItemData (adapter->count () - 1, path, Qt::ToolTipRole);
            }
        }
        if (adapter->count () == 2)
        {
            adapter->setCurrentIndex (1);
        }
        check ();
    };
    QObject::connect (model, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect (adapter, &QComboBox::currentIndexChanged, &dialog, check);
    QObject::connect (rescan, &QPushButton::clicked, &dialog, refresh);
    QObject::connect (back, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect (read, &QPushButton::clicked, &dialog, &QDialog::accept);
    refresh ();
    if (dialog.exec () != QDialog::Accepted || !read->isEnabled ())
    {
        return {};
    }
    const auto probe = model->currentData ().toJsonObject ();
    const auto instance = adapter->currentData ().toJsonObject ();
    source = id + "  ·  " + model->currentText () + "  ·  " + adapter->currentText () + "  ·  " + bus->currentText () + "  ·  " + speed->text () + "  ·  " +
             engine->currentText ();
    return {{"ru", ru},
            {"probe", probe.value ("id")},
            {"transport", bus->currentData ().toString ()},
            {"engine", engine->currentData ().toString ()},
            {"serial", instance.value ("serial")},
            {"path", instance.value ("path")},
            {"speed", speed->value ()},
            {"flashProPort", port->text ().trimmed ()}};
}

/*!
 * \brief Уплотняет вывод одинаковых соседних секторов в окне предварительного просмотра.
 * \param map Текущие или обнаруженные данные.
 * \param ru Выбор русского языка.
 * \return Разбивка на группы либо пояснение о неизвестном шаге.
 */
static QString
geometrySummary (const QJsonObject& map, bool ru)
{
    const auto sectors = map.value ("sectors").toArray ();
    const int page = map.value ("pageSize").toInt ();
    const int size = map.value ("size").toInt ();
    if (sectors.isEmpty ())
    {
        if (page <= 0)
        {
            return {};
        }
        const auto count = size > 0 && size % page == 0 ? QString::number (size / page) : QString ("?");
        return count + " × " + QString::number (page) + (ru ? " Б" : " B");
    }
    QStringList text;
    for (qsizetype first = 0; first < sectors.size ();)
    {
        qsizetype next = first + 1;
        while (next < sectors.size () && sectors.at (first) == sectors.at (next))
        {
            ++next;
        }
        text << QString::number (next - first) + " × " + QString::number (sectors.at (first).toInt ()) + (ru ? " Б" : " B");
        first = next;
    }
    return text.join ("  +  ");
}

/*!
 * \brief Форматирует банки с размерами и шагом для сверки перед заменой.
 * \param ram Банки ОЗУ.
 * \param ru Выбор русского языка.
 * \return Одна строка на каждый банк.
 */
static QString
bankSummary (const QJsonArray& ram, bool ru)
{
    QStringList lines;
    for (const auto& entry : ram)
    {
        const auto bank = entry.toObject ();
        lines << QString ("%1  %2\n%3 %4  ·  %5 %6")
                     .arg (bank["name"].toString (), bank["base"].toString ())
                     .arg (bank["size"].toInt ())
                     .arg (ru ? "Б" : "B", ru ? "шаг" : "step")
                     .arg (bank["pageSize"].toInt (256));
    }
    return lines.join ('\n');
}

/*!
 * \brief Предлагает перенести только подтверждённые поля, сохранив пользовательские ограничения.
 * \param parent Окно редактора.
 * \param target Исходный профиль.
 * \param current Содержимое редактора до переноса.
 * \param imported Результат чтения.
 * \param source Путь к конфигурации либо параметры подключения.
 * \param ru Выбор русского языка.
 * \return Только выбранные для переноса значения.
 */
static QJsonObject
previewMap (QWidget* parent, const QJsonObject& target, const QJsonObject& current, const QJsonObject& imported, const QString& source, bool ru)
{
    QDialog dialog (parent);
    dialog.setWindowTitle (ru ? "Предварительный просмотр карты" : "Memory map preview");
    dialog.resize (760, 465);
    auto* layout = new QVBoxLayout (&dialog);
    auto* origin = UiKit::label (source, "group");
    origin->setWordWrap (true);
    origin->setTextInteractionFlags (Qt::TextSelectableByMouse);
    layout->addWidget (origin);
    const auto error = imported.value ("error").toString ();
    if (!error.isEmpty ())
    {
        QMessageBox box (QMessageBox::Warning, dialog.windowTitle (), {}, QMessageBox::Ok, parent);
        box.setTextFormat (Qt::PlainText);
        box.setText (error);
        box.setInformativeText (source);
        box.exec ();
        return {};
    }
    const auto help = ru ? "Выберите данные для переноса в редактор. Остальные поля сохранятся."
                         : "Select values to copy into the editor. Other fields will be preserved.";
    layout->addWidget (UiKit::label (help, "muted"));
    auto* view = mapTable ({ru ? "Заменить" : "Replace", ru ? "В редакторе" : "In editor", ru ? "Получено" : "Detected"}, help);
    view->setObjectName ("mapPreview");
    view->horizontalHeader ()->setSectionResizeMode (0, QHeaderView::ResizeToContents);
    view->setEditTriggers (QAbstractItemView::NoEditTriggers);
    layout->addWidget (view, 1);
    QStringList notes;
    if (!imported.value ("note").toString ().isEmpty ())
    {
        notes.append (imported.value ("note").toString ());
    }
    const bool envm = target.contains ("envmSize");
    const bool special = imported["microsemi"].toBool () && imported["envmSize"].toInt () > 0;
    const auto id = target["id"].toString ().trimmed ().toUpper ();
    const bool a2f = id.startsWith ("A2F") || id.startsWith ("M2S") || target["microsemi"].toBool ();
    const bool validEnvm = imported["base"].toString ().toUInt (nullptr, 0) == 0x60000000 && imported["pageSize"].toInt () == 128 &&
                           imported["size"].toInt () > 0 && imported["size"].toInt () % 128 == 0;
    const auto field = [&] (const QString& name, const QString& oldText, const QString& found, bool allowed, bool checked)
    {
        const int row = view->rowCount ();
        appendRegion (view, {name, oldText.isEmpty () ? "—" : oldText, found.isEmpty () ? (ru ? "Нет данных" : "No data") : found}, {});
        auto* item = view->item (row, 0);
        item->setCheckState (allowed && checked ? Qt::Checked : Qt::Unchecked);
        if (!allowed)
        {
            item->setFlags (Qt::NoItemFlags);
        }
        for (int i = 1; i < 3; ++i)
        {
            view->item (row, i)->setToolTip (view->item (row, i)->text ().left (2000).toHtmlEscaped ());
        }
        return item;
    };
    const auto bytes = [ru] (const QJsonObject& map)
    {
        const auto size = map.value ("size").toInt ();
        return size > 0 ? QString::number (size) + (ru ? " Б" : " B") + "  ·  " + UiKit::amount (size) : QString ();
    };
    const auto enabled = [] (const QTableWidgetItem* item) { return item && item->checkState () == Qt::Checked; };
    QTableWidgetItem* base = nullptr;
    QTableWidgetItem* size = nullptr;
    QTableWidgetItem* sectors = nullptr;
    QTableWidgetItem* convert = nullptr;
    if (special && !envm)
    {
        const bool compatible = a2f && validEnvm && imported["size"].toInt () <= imported["envmSize"].toInt ();
        convert = field ("eNVM", current["base"].toString () + "  " + bytes (current),
                         "0x60000000\n" + bytes (imported) + "\n" + geometrySummary (imported, ru), compatible, compatible);
        notes << (compatible ? (ru ? "Профиль Microsemi. Стирание отключено, начальный предел записи равен нулю. Проверьте проект Libero."
                                   : "Microsemi profile. Erase is disabled and the initial writable limit is zero. Check the Libero project.")
                             : (ru ? "Данные eNVM не соответствуют профилю МК." : "eNVM data is incompatible with this MCU profile."));
    }
    else
    {
        const bool regular = !envm && !a2f;
        const bool capacity = regular || (envm && validEnvm && imported["size"].toInt () <= target["envmSize"].toInt ());
        base = field (ru ? "Начало ПЗУ" : "Flash base", current["base"].toString (), imported["base"].toString (),
                      regular && !imported["base"].toString ().isEmpty (), true);
        size = field (ru ? "Объём ПЗУ" : "Flash size", bytes (current), bytes (imported), capacity && imported["size"].toInt () > 0, true);
        const auto geometry = geometrySummary (imported, ru);
        sectors = field (ru ? "Секторы" : "Sectors", geometrySummary (current, ru), geometry, regular && !geometry.isEmpty (), true);
        if (!regular)
        {
            notes << (ru ? "Адрес, шаг, разрешение стирания и предел записи eNVM не заменяются."
                         : "The eNVM address, page size, erase policy and writable limit are preserved.");
        }
    }
    const auto banks = imported["ram"].toArray ();
    const auto previous = current["ram"].toArray ();
    auto* ram = field (ru ? "Банки ОЗУ" : "RAM banks", bankSummary (previous, ru), bankSummary (banks, ru), !banks.isEmpty (), previous.isEmpty ());
    if (!banks.isEmpty () && !previous.isEmpty ())
    {
        notes << (ru ? "Для замены всех существующих банков установите флажок «Банки ОЗУ»." : "Select RAM banks to replace all existing banks.");
    }
    auto* note = UiKit::label (notes.join ('\n'), "muted");
    note->setWordWrap (true);
    layout->addWidget (note);
    auto* actions = new QHBoxLayout;
    layout->addLayout (actions);
    auto* cancel = UiKit::button (ru ? "Отмена" : "Cancel");
    auto* copy = UiKit::button (ru ? "Перенести в редактор" : "Copy to editor", "copy", "primary");
    actions->addStretch ();
    actions->addWidget (cancel);
    actions->addWidget (copy);
    const auto update = [&] { copy->setEnabled (enabled (base) || enabled (size) || enabled (sectors) || enabled (ram) || enabled (convert)); };
    QObject::connect (view, &QTableWidget::cellChanged, &dialog, update);
    QObject::connect (view->horizontalHeader (), &QHeaderView::sectionResized, view, &QTableWidget::resizeRowsToContents);
    QObject::connect (cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect (copy, &QPushButton::clicked, &dialog, &QDialog::accept);
    view->resizeRowsToContents ();
    update ();
    if (dialog.exec () != QDialog::Accepted)
    {
        return {};
    }
    QJsonObject result;
    if (enabled (convert))
    {
        result = {{"base", "0x60000000"}, {"size", imported.value ("size")}, {"pageSize", 128}, {"envmSize", imported.value ("envmSize")}, {"microsemi", true},
                  {"writableSize", 0},    {"eraseSupported", false}};
    }
    if (enabled (base))
    {
        result["base"] = imported["base"];
    }
    if (enabled (size))
    {
        result["size"] = imported["size"];
    }
    if (enabled (sectors))
    {
        result["sectors"] = imported.value ("sectors");
        result["pageSize"] = imported.value ("pageSize");
    }
    if (enabled (ram))
    {
        result["ram"] = banks;
    }
    return result;
}

QJsonObject
editMemoryMap (QWidget* parent, const QJsonObject& target, bool ru, const QStringList& scriptDirs)
{
    QDialog dialog (parent);
    const auto name = target["name"].toString ().trimmed ();
    dialog.setWindowTitle ((ru ? "Карта памяти — " : "Memory map — ") + (name.isEmpty () ? target["id"].toString () : name));
    dialog.resize (832, 676);
    auto* layout = new QVBoxLayout (&dialog);
    layout->setContentsMargins (20, 16, 20, 16);
    layout->setSpacing (9);
    const bool envm = target.contains ("envmSize");
    const auto profiles = catalog ();
    const auto file = QDir::fromNativeSeparators (target["targetCfg"].toString ().trimmed ());
    auto* importRow = new QHBoxLayout;
    layout->addLayout (importRow);
    importRow->addWidget (UiKit::label (ru ? "Автозаполнение" : "Fill from", "group"));
    auto* sources = new QComboBox;
    sources->setObjectName ("mapSources");
    sources->setAccessibleName (ru ? "Конфигурация микроконтроллера" : "MCU configuration");
    sources->setMinimumContentsLength (10);
    sources->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
    sources->setPlaceholderText (ru ? "Выберите файл CFG…" : "Choose a CFG file…");
    importRow->addWidget (sources, 1);
    auto* browse = UiKit::button ({}, "open");
    browse->setToolTip (ru ? "Выбрать другой файл CFG" : "Select another CFG file");
    auto* fromCfg = UiKit::button (ru ? "Из CFG" : "From CFG", "read");
    fromCfg->setObjectName ("mapFromCfg");
    fromCfg->setToolTip (ru ? "Разобрать объявления без исполнения скрипта." : "Parse declarations without running the script.");
    auto* fromBoard = UiKit::button (ru ? "С платы…" : "From board…", "usb");
    fromBoard->setObjectName ("mapFromBoard");
    for (auto* control : {browse, fromCfg, fromBoard})
    {
        importRow->addWidget (control);
    }
    const auto addSource = [&] (const QString& name, const QString& path)
    {
        const auto info = QFileInfo (path);
        const auto absolute = info.canonicalFilePath ();
        if (absolute.isEmpty () || !info.isFile () || sources->findData (absolute) >= 0)
        {
            return;
        }
        sources->addItem (name.isEmpty () ? info.fileName () : name + " · " + info.fileName (), absolute);
        sources->setItemData (sources->count () - 1, QDir::toNativeSeparators (absolute), Qt::ToolTipRole);
    };
    if (!file.isEmpty () && !file.startsWith ("//") && QDir::isAbsolutePath (file))
    {
        addSource ({}, file);
    }
    else if (!file.isEmpty () && QDir::isRelativePath (file))
    {
        for (const auto& entry : profiles["engines"].toArray ())
        {
            const auto engine = entry.toObject ();
            const auto dir = engine["scripts"].toString ();
            if (!dir.isEmpty ())
            {
                addSource (engine["name"].toString (), QDir (dir).absoluteFilePath (file));
            }
        }
        for (const auto& dir : scriptDirs)
        {
            addSource ({}, QDir (dir).absoluteFilePath (file));
        }
    }
    if (sources->count ())
    {
        sources->setCurrentIndex (0);
    }
    const auto updateSource = [&]
    {
        sources->setToolTip (sources->currentData (Qt::ToolTipRole).toString ());
        fromCfg->setEnabled (sources->currentIndex () >= 0);
    };
    QObject::connect (sources, &QComboBox::currentIndexChanged, &dialog, updateSource);
    updateSource ();
    layout->addWidget (UiKit::rule ());
    const QString flashHint = envm ? (ru ? "Страница eNVM — 128 байт. При лимите 0 укажите доступный объём в параметрах устройства."
                                         : "eNVM pages are 128 bytes. For a zero limit, specify the writable size in device settings.")
                                   : (ru ? "Укажите аппаратные секторы по порядку адресов. Одна строка объединяет соседние секторы одного размера."
                                         : "Enter physical erase sectors in address order. Group consecutive sectors of equal size in one row.");
    const QString ramHint = ru ? "Страница ОЗУ задаёт шаг просмотра. Последняя страница может быть короче. Для изменения ячейки нажмите F2."
                               : "RAM pages control the viewing step. The last page may be shorter. Press F2 to edit a cell.";
    const QString unit = envm ? (ru ? "Байт на страницу" : "Bytes per page") : (ru ? "Байт на сектор" : "Bytes per sector");
    auto* flash = mapTable ({ru ? "Начало" : "Start", ru ? "Количество" : "Count", unit, ru ? "Всего байт" : "Total bytes"}, flashHint);
    auto* ram = mapTable ({ru ? "Банк" : "Bank", ru ? "Начало" : "Start", ru ? "Размер, байт" : "Size, bytes", ru ? "Байт на страницу" : "Bytes per page",
                           ru ? "Страниц" : "Pages"},
                          ramHint);
    flash->setObjectName ("flashGroups");
    ram->setObjectName ("ramBanks");
    if (envm)
    {
        appendRegion (flash, {"", "", "128", ""}, {0, 1, 2, 3});
    }
    else
    {
        fillFlash (flash, target);
    }
    fillRam (ram, target["ram"].toArray ());
    auto* headings = new QHBoxLayout;
    layout->addLayout (headings);
    auto* title = UiKit::label (envm ? "e&NVM" : (ru ? "&ПЗУ · Flash" : "&Flash"), "group");
    title->setBuddy (flash);
    flash->setAccessibleName (title->text ().remove ('&'));
    headings->addWidget (title);
    auto* sum = UiKit::label ({}, "accent");
    headings->addWidget (sum);
    headings->addStretch ();
    auto* adjust = UiKit::button (ru ? "Размер по сумме" : "Use total");
    auto* addGroup = UiKit::button (ru ? "Группа" : "Group", "add");
    addGroup->setToolTip (ru ? "Вставить группу после выбранной строки." : "Insert a group after the current row.");
    auto* dropGroup = UiKit::button (ru ? "Удалить" : "Remove");
    for (auto* control : {adjust, addGroup, dropGroup})
    {
        headings->addWidget (control);
        control->setVisible (!envm);
    }
    dropGroup->setAccessibleName (ru ? "Удалить группу секторов" : "Remove sector group");
    auto* fields = new QHBoxLayout;
    layout->addLayout (fields);
    auto* base = mapField (fields, ru ? "&Адрес" : "&Base", envm ? "0x60000000" : target["base"].toString ());
    auto* size = mapField (fields, ru ? "&Размер, байт" : "&Size, bytes", QString::number (target["size"].toInt ()));
    QLineEdit* writable = nullptr;
    if (envm || target.contains ("writableSize"))
    {
        writable = mapField (fields, ru ? "&Запись, байт" : "&Writable, bytes", QString::number (target["writableSize"].toInt ()));
    }
    if (envm)
    {
        base->setReadOnly (true);
        flash->setEditTriggers (QAbstractItemView::NoEditTriggers);
    }
    auto* flashTip = UiKit::label (flashHint, "muted");
    flashTip->setWordWrap (true);
    layout->addWidget (flashTip);
    layout->addWidget (flash, 1);
    auto* banks = new QHBoxLayout;
    layout->addLayout (banks);
    auto* bankTitle = UiKit::label (ru ? "&ОЗУ · RAM" : "&RAM", "group");
    bankTitle->setBuddy (ram);
    ram->setAccessibleName (bankTitle->text ().remove ('&'));
    banks->addWidget (bankTitle);
    banks->addStretch ();
    auto* addBank = UiKit::button (ru ? "Банк" : "Bank", "add");
    auto* dropBank = UiKit::button (ru ? "Удалить" : "Remove");
    dropBank->setAccessibleName (ru ? "Удалить банк ОЗУ" : "Remove RAM bank");
    banks->addWidget (addBank);
    banks->addWidget (dropBank);
    auto* ramTip = UiKit::label (ramHint, "muted");
    ramTip->setWordWrap (true);
    layout->addWidget (ramTip);
    layout->addWidget (ram, 1);
    auto* bottom = new QHBoxLayout;
    layout->addLayout (bottom);
    auto* message = UiKit::label ({}, "warning");
    message->setWordWrap (true);
    bottom->addWidget (message, 1);
    auto* cancel = UiKit::button (ru ? "Отмена" : "Cancel");
    auto* apply = UiKit::button (ru ? "Применить" : "Apply", {}, "primary");
    bottom->addWidget (cancel);
    bottom->addWidget (apply);
    for (auto* action : dialog.findChildren<QPushButton*> ())
    {
        action->setAutoDefault (false);
    }
    QJsonObject result;
    qint64 total = 0;
    const auto update = [&]
    {
        result = {{"base", base->text ().trimmed ()}, {"size", size->text ().toInt ()}, {"ram", readRam (ram)}};
        if (target.contains ("eraseSupported") || envm)
        {
            result["eraseSupported"] = !envm && target["eraseSupported"].toBool ();
        }
        if (writable)
        {
            bool valid = false;
            const int limit = writable->text ().toInt (&valid);
            result["writableSize"] = valid ? limit : -1;
        }
        if (envm)
        {
            const QSignalBlocker guard (flash);
            flash->item (0, 1)->setText (QString::number (size->text ().toInt () / 128));
        }
        QString error = readFlash (flash, result, total, ru);
        if (error.isEmpty ())
        {
            error = validateMemoryMap (withMemoryMap (target, result), ru);
        }
        sum->setText (total > 0 ? UiKit::amount (total) : (ru ? "Без разбивки" : "No geometry"));
        adjust->setEnabled (total > 0 && total <= 0x7fffffff && total != size->text ().toInt ());
        message->setText (error);
    };
    const auto suggest = [&] (const QJsonObject& data, const QString& source)
    {
        if (data.isEmpty ())
        {
            return;
        }
        update ();
        const auto changes = previewMap (&dialog, target, result, data, source, ru);
        if (changes.isEmpty ())
        {
            return;
        }
        if (changes.contains ("envmSize"))
        {
            auto draft = withMemoryMap (target, changes);
            if (!changes.contains ("ram"))
            {
                draft["ram"] = result.value ("ram");
            }
            auto confirmed = editMemoryMap (&dialog, draft, ru, scriptDirs);
            if (!confirmed.isEmpty ())
            {
                confirmed["microsemi"] = true;
                confirmed["envmSize"] = changes.value ("envmSize");
                result = confirmed;
                dialog.accept ();
            }
            return;
        }
        {
            const QSignalBlocker pauseBase (base);
            const QSignalBlocker pauseSize (size);
            if (changes.contains ("base"))
            {
                base->setText (changes["base"].toString ());
            }
            if (changes.contains ("size"))
            {
                size->setText (QString::number (changes["size"].toInt ()));
            }
            if (!envm && (changes.contains ("pageSize") || changes.contains ("sectors")))
            {
                flash->setRowCount (0);
                auto geometry = changes;
                geometry["size"] = size->text ().toInt ();
                fillFlash (flash, geometry);
            }
            if (changes.contains ("ram"))
            {
                ram->setRowCount (0);
                fillRam (ram, changes["ram"].toArray ());
            }
        }
        update ();
    };
    const auto loadCfg = [&]
    {
        const auto path = sources->currentData ().toString ();
        if (!path.isEmpty ())
        {
            suggest (mapFromCfg (path, target["id"].toString (), ru), QDir::toNativeSeparators (path));
        }
    };
    QObject::connect (fromCfg, &QPushButton::clicked, &dialog, loadCfg);
    QObject::connect (browse, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          const auto start = sources->currentIndex () < 0 ? scriptDirs.value (0) : sources->currentData ().toString ();
                          const auto path =
                              QFileDialog::getOpenFileName (&dialog, ru ? "Прочитать карту из CFG" : "Read map from CFG", start, "OpenOCD (*.cfg)");
                          if (!path.isEmpty ())
                          {
                              addSource ({}, path);
                              sources->setCurrentIndex (sources->findData (QFileInfo (path).canonicalFilePath ()));
                              loadCfg ();
                          }
                      });
    QObject::connect (fromBoard, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          QString source;
                          const auto request = boardRequest (&dialog, target, profiles, source, ru);
                          if (!request.isEmpty ())
                          {
                              MapRead progress (&dialog, ru);
                              const auto map = progress.collect (request, target);
                              suggest (map, source);
                          }
                      });
    for (auto* field : {base, size, writable})
    {
        if (field)
        {
            QObject::connect (field, &QLineEdit::textChanged, &dialog, update);
        }
    }
    for (auto* table : {flash, ram})
    {
        auto* remove = table == flash ? dropGroup : dropBank;
        remove->setEnabled (table->currentRow () >= 0);
        QObject::connect (table, &QTableWidget::currentCellChanged, &dialog, [remove] (int row) { remove->setEnabled (row >= 0); });
        QObject::connect (table, &QTableWidget::cellChanged, &dialog, update);
        QObject::connect (remove, &QPushButton::clicked, &dialog,
                          [&, table]
                          {
                              table->removeRow (table->currentRow ());
                              update ();
                          });
    }
    QObject::connect (adjust, &QPushButton::clicked, &dialog, [&] { size->setText (QString::number (total)); });
    QObject::connect (addGroup, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          const int index = flash->currentRow () < 0 ? flash->rowCount () : flash->currentRow () + 1;
                          appendRegion (flash, {"", "1", "", ""}, {0, 3}, index);
                          flash->setCurrentCell (index, 2);
                          flash->setFocus ();
                          flash->editItem (flash->currentItem ());
                          update ();
                      });
    QObject::connect (addBank, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          const int index = ram->rowCount ();
                          appendRegion (ram, {QString ("RAM%1").arg (index + 1), "", "", "256", ""}, {4});
                          ram->setCurrentCell (index, 1);
                          ram->setFocus ();
                          ram->editItem (ram->currentItem ());
                          update ();
                      });
    QObject::connect (cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect (apply, &QPushButton::clicked, &dialog,
                      [&]
                      {
                          update ();
                          if (!message->text ().isEmpty ())
                          {
                              QMessageBox::warning (&dialog, dialog.windowTitle (), message->text ());
                              return;
                          }
                          dialog.accept ();
                      });
    update ();
    return dialog.exec () == QDialog::Accepted ? result : QJsonObject ();
}
