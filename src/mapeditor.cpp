/*!
 * \file mapeditor.cpp
 * \brief Редактирование карты памяти без обращения к контроллеру.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "mapeditor.h"
#include "core.h"
#include "desk.h"

#include <QDialog>
#include <QHeaderView>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QTableWidget>

QJsonObject
withMemoryMap (QJsonObject target, const QJsonObject& map)
{
    for (const QString& name : {"base", "size", "pageSize", "sectors", "ram", "writableSize", "eraseSupported"})
    {
        target.insert (name, map.value (name));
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
        appendRegion (flash, {"", QString::number (target["size"].toInt () / page), QString::number (page), ""}, {0, 3});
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

QJsonObject
editMemoryMap (QWidget* parent, const QJsonObject& target, bool ru)
{
    QDialog dialog (parent);
    dialog.setWindowTitle ((ru ? "Карта памяти — " : "Memory map — ") + target["name"].toString (target["id"].toString ()));
    dialog.resize (808, 630);
    auto* layout = new QVBoxLayout (&dialog);
    layout->setContentsMargins (20, 16, 20, 16);
    layout->setSpacing (9);
    const bool envm = target.contains ("envmSize");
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
