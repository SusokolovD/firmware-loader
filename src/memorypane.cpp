/*!
 * \file memorypane.cpp
 * \brief Работа с адресами, страницами и шестнадцатеричными данными.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "memorypane.h"

#include <QDialog>
#include <QFileDialog>
#include <QHeaderView>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSpinBox>
#include <QTableView>
#include <QAbstractTableModel>

using namespace UiKit;

/*!
 * \brief Разбирает длину без восьмеричной интерпретации начального нуля.
 * \param input Введённое число байтов.
 * \return Длина в байтах или ноль при ошибке.
 */
static int
byteCount (const QString& input)
{
    const auto text = input.trimmed ();
    return text.toInt (nullptr, text.startsWith ("0x", Qt::CaseInsensitive) ? 16 : 10);
}

/*!
 * \class HexModel
 * \brief Модель байтов с вычисляемыми представлениями адреса и ASCII.
 */
class HexModel final: public QAbstractTableModel
{
public:
    QByteArray bytes; /*!< Загруженный диапазон данных. */
    quint64 base = 0; /*!< Адрес первой строки. */
    bool editable = false; /*!< Разрешены изменения в буфере. */
    bool dirty = false; /*!< Есть правки, не сохранённые в файл и не записанные в память. */
    bool pendingWrite = false; /*!< Изменения ещё можно отправить на устройство, даже после сохранения BIN. */

    /*!
     * \brief Обновляет данные без создания виджета на каждый байт.
     * \param start Базовый адрес.
     * \param snapshot Содержимое снимка.
     */
    void resetBytes (quint64 start, const QByteArray& snapshot)
    {
        beginResetModel ();
        base = start;
        bytes = snapshot;
        dirty = false;
        pendingWrite = false;
        endResetModel ();
    }
    /*!
     * \brief Вычисляет число строк снимка.
     * \param parent Индекс родителя.
     * \return Количество строк по 16 байт.
     */
    int rowCount (const QModelIndex& parent = {}) const override
    {
        return parent.isValid () ? 0 : int ((bytes.size () + 15) / 16);
    }
    /*!
     * \brief Задаёт количество колонок.
     * \param parent Индекс родителя.
     * \return Адрес, шестнадцать байтов и текст.
     */
    int columnCount (const QModelIndex& parent = {}) const override
    {
        return parent.isValid () ? 0 : 18;
    }
    /*!
     * \brief Подписывает столбцы и смещения.
     * \param col Столбец.
     * \param side Ориентация заголовка.
     * \param role Роль элемента.
     * \return Подпись столбца.
     */
    QVariant headerData (int col, Qt::Orientation side, int role) const override
    {
        if (role != Qt::DisplayRole || side != Qt::Horizontal)
        {
            return {};
        }
        return col == 0 ? txt ("Адрес", "Address") : col == 17 ? "ASCII" : QString::number (col - 1, 16).toUpper ().rightJustified (2, '0');
    }
    /*!
     * \brief Выдаёт данные текущей ячейки.
     * \param index Позиция.
     * \param role Роль.
     * \return Отображаемое значение либо выравнивание.
     */
    QVariant data (const QModelIndex& index, int role) const override
    {
        if (role == Qt::TextAlignmentRole)
        {
            return int (Qt::AlignCenter);
        }
        if (role != Qt::DisplayRole && role != Qt::EditRole)
        {
            return {};
        }
        const int col = index.column ();
        int pos = index.row () * 16;
        if (!col)
        {
            return hexAddress (base + pos);
        }
        if (col == 17)
        {
            QString text;
            for (char byte : QByteArrayView (bytes).sliced (pos).first (qMin<qsizetype> (16, bytes.size () - pos)))
            {
                text += byte >= 32 && byte <= 126 ? QChar::fromLatin1 (byte) : QChar (0xb7);
            }
            return text.leftJustified (16);
        }
        pos += col - 1;
        return pos < bytes.size () ? QString::number (quint8 (bytes[pos]), 16).toUpper ().rightJustified (2, '0') : QString ();
    }
    /*!
     * \brief Разрешает ввод только в ячейках с существующим байтом.
     * \param index Позиция ячейки.
     * \return Флаги взаимодействия.
     */
    Qt::ItemFlags flags (const QModelIndex& index) const override
    {
        auto result = QAbstractTableModel::flags (index);
        const int col = index.column ();
        if (editable && col > 0 && col < 17 && index.row () * 16 + col - 1 < bytes.size ())
        {
            result |= Qt::ItemIsEditable;
        }
        return result;
    }
    /*!
     * \brief Изменяет локальный снимок, не обращаясь к устройству.
     * \param index Адрес ячейки.
     * \param value Новый байт.
     * \param role Роль редактора.
     * \return Признак успешного изменения.
     */
    bool setData (const QModelIndex& index, const QVariant& value, int role) override
    {
        const QString text = value.toString ().trimmed ();
        if (role != Qt::EditRole || !(flags (index) & Qt::ItemIsEditable) || !QRegularExpression ("^[a-fA-F0-9]{1,2}$").match (text).hasMatch ())
        {
            return false;
        }
        const int offset = index.row () * 16 + index.column () - 1;
        const char byte = char (text.toInt (nullptr, 16));
        if (bytes.at (offset) == byte)
        {
            return true;
        }
        bytes[offset] = byte;
        dirty = true;
        pendingWrite = true;
        emit dataChanged (index, this->index (index.row (), 17));
        return true;
    }
};

MemoryPane::MemoryPane (QWidget* parent): QWidget (parent)
{
    auto* layout = new QVBoxLayout (this);
    layout->setContentsMargins (0, 12, 0, 0);
    layout->setSpacing (8);
    auto* top = new QHBoxLayout;
    address->setObjectName ("mono");
    length->setObjectName ("mono");
    bank->setObjectName ("memoryBank");
    top->addWidget (field (txt ("Область", "Region"), bank), 3);
    top->addWidget (field (txt ("Начальный адрес", "Start address"), address), 2);
    top->addWidget (field (txt ("Байт", "Bytes"), length), 1);
    pages = button (txt ("Страницы…", "Pages…"), "ram");
    top->addWidget (pages, 0, Qt::AlignBottom);
    auto* read = button (txt ("Прочитать", "Read"), "read", "primary");
    top->addWidget (read, 0, Qt::AlignBottom);
    layout->addLayout (top);
    range = label ({}, "muted");
    range->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget (range);
    view = new QTableView;
    view->setObjectName ("hex");
    model = new HexModel;
    model->setParent (view);
    view->setModel (model);
    view->setMinimumHeight (114);
    view->verticalHeader ()->hide ();
    view->verticalHeader ()->setDefaultSectionSize (24);
    view->horizontalHeader ()->setMinimumSectionSize (26);
    view->horizontalHeader ()->setSectionResizeMode (QHeaderView::Stretch);
    for (int col : {0, 17})
    {
        view->horizontalHeader ()->setSectionResizeMode (col, QHeaderView::Fixed);
        view->setColumnWidth (col, col ? 144 : 104);
    }
    view->setShowGrid (false);
    view->setAlternatingRowColors (true);
    view->setHorizontalScrollMode (QAbstractItemView::ScrollPerPixel);
    view->setToolTip (txt ("Двойной щелчок меняет байт в буфере. Запись на плату выполняется отдельно.",
                           "Double-click to edit a buffered byte. Writing the buffer is a separate action."));
    layout->addWidget (view, 1);
    auto* bottom = new QHBoxLayout;
    save = button (txt ("Сохранить BIN", "Save BIN"), "save");
    auto* compare = button (txt ("Сравнить", "Compare"), "compare");
    erase = button (txt ("Стереть…", "Erase…"), "erase", "danger");
    write = button (txt ("Записать BIN…", "Write BIN…"), "run");
    apply = button (txt ("Записать буфер", "Write buffer"), "edit");
    bottom->addWidget (save);
    bottom->addWidget (compare);
    bottom->addStretch ();
    bottom->addWidget (erase);
    bottom->addWidget (apply);
    bottom->addWidget (write);
    layout->addLayout (bottom);
    connect (pages, &QPushButton::clicked, this, &MemoryPane::selectPages);
    connect (save, &QPushButton::clicked, this, &MemoryPane::saveDump);
    connect (bank, &QComboBox::currentIndexChanged, this,
             [this]
             {
                 if (canDiscard ())
                 {
                     selectBank ();
                 }
                 else
                 {
                     const QSignalBlocker guard (bank);
                     bank->setCurrentIndex (lastBank);
                 }
             });
    connect (address, &QLineEdit::textChanged, this, &MemoryPane::updateRange);
    connect (length, &QLineEdit::textChanged, this, &MemoryPane::updateRange);
    connect (model, &HexModel::dataChanged, this, &MemoryPane::updateRange);
    connect (read, &QPushButton::clicked, this, [this] { operate ("read"); });
    connect (compare, &QPushButton::clicked, this, [this] { operate ("compare"); });
    connect (erase, &QPushButton::clicked, this, [this] { operate ("erase"); });
    connect (write, &QPushButton::clicked, this, [this] { operate ("write"); });
    connect (apply, &QPushButton::clicked, this, [this] { operate ("write", true); });
}

void
MemoryPane::configure (const QJsonObject& target)
{
    profile = target;
    {
        const QSignalBlocker guard (bank);
        bank->clear ();
        bank->addItem (QString (target["microsemi"].toBool () ? "eNVM" : "Flash") + "   ·   " + amount (target["size"].toInt ()), "flash");
        for (const auto& entry : target["ram"].toArray ())
        {
            const auto part = entry.toObject ();
            bank->addItem (part["name"].toString () + "   ·   " + amount (part["size"].toInt ()), "ram");
        }
        bank->addItem (txt ("Весь диапазон · чтение", "Address space · read"), "raw");
    }
    selectBank ();
}

void
MemoryPane::selectBank ()
{
    lastBank = bank->currentIndex ();
    const QString region = bank->currentData ().toString ();
    const bool flash = region == "flash";
    const auto part = flash ? profile : profile["ram"].toArray ().at (bank->currentIndex () - 1).toObject ();
    starts.clear ();
    quint64 cursor = part["base"].toString ().toUInt (nullptr, 0);
    starts.append (cursor);
    const int size = part["size"].toInt ();
    const int page = part["pageSize"].toInt ();
    if (!part["sectors"].toArray ().isEmpty ())
    {
        for (const auto& item : part["sectors"].toArray ())
        {
            cursor += item.toInt ();
            starts.append (cursor);
        }
    }
    else if (page > 0 && size > 0 && size / page <= 65536)
    {
        const auto end = cursor + size;
        while (cursor < end)
        {
            cursor = qMin (end, cursor + page);
            starts.append (cursor);
        }
    }
    pages->setEnabled (starts.size () > 1);
    erase->setVisible (flash);
    erase->setEnabled (starts.size () > 1 && profile["eraseSupported"].toBool (true));
    erase->setToolTip (erase->isEnabled () ? txt ("Только полные страницы", "Whole pages only")
                                           : txt ("Драйвер не поддерживает стирание", "Erase unsupported"));
    model->editable = region != "raw";
    model->resetBytes (0, {});
    write->setVisible (model->editable);
    apply->setVisible (model->editable);
    address->setText (hexAddress (starts.first ()));
    length->setText (QString::number (qMin (256, size > 0 ? size : 256)));
    updateRange ();
}

bool
MemoryPane::containsRange (quint64 start, qint64 count) const
{
    const quint64 limit = 0x100000000ULL;
    if (count <= 0 || start >= limit || quint64 (count) > limit - start)
    {
        return false;
    }
    const QString region = bank->currentData ().toString ();
    if (region == "raw")
    {
        return true;
    }
    const auto part = region == "flash" ? profile : profile["ram"].toArray ().at (bank->currentIndex () - 1).toObject ();
    bool ok = false;
    const quint64 base = part["base"].toString ().toUInt (&ok, 0);
    const int size = part["size"].toInt ();
    return ok && size > 0 && base + size <= limit && start >= base && start + count <= base + size;
}

void
MemoryPane::updateRange ()
{
    bool ok = false;
    const quint64 start = address->text ().trimmed ().toUInt (&ok, 16);
    const int count = byteCount (length->text ());
    const bool valid = ok && containsRange (start, count);
    QString text = valid ? hexAddress (start) + "  –  " + hexAddress (start + count - 1) + "     ·     " + amount (count)
                         : txt ("Проверьте диапазон выбранной области", "Check the selected memory range");
    if (!model->bytes.isEmpty ())
    {
        text += txt ("     ·     Буфер с ", "     ·     Buffer at ") + hexAddress (model->base);
        if (model->dirty)
        {
            text += txt ("   (изменён)", "   (edited)");
        }
        else if (model->pendingWrite)
        {
            text += txt ("   (сохранён в BIN)", "   (saved to BIN)");
        }
    }
    else
    {
        text += txt ("     ·     Данные ещё не прочитаны", "     ·     No data read yet");
    }
    range->setText (text);
    range->setToolTip (text);
    save->setEnabled (!model->bytes.isEmpty ());
    apply->setEnabled (model->pendingWrite && valid && start == model->base && count == model->bytes.size ());
}

void
MemoryPane::markWritten ()
{
    model->dirty = false;
    model->pendingWrite = false;
    updateRange ();
}

void
MemoryPane::display (const QJsonObject& result)
{
    bool ok = false;
    const quint64 start = result["address"].toString ().toUInt (&ok, 16);
    const auto data = QByteArray::fromBase64 (result["data"].toString ().toLatin1 (), QByteArray::AbortOnBase64DecodingErrors);
    if (!ok || !result["ok"].toBool (true) || !containsRange (start, data.size ()) || result["bytes"].toInteger (data.size ()) != data.size ())
    {
        return;
    }
    model->resetBytes (start, data);
    view->scrollToTop ();
    updateRange ();
}

void
MemoryPane::selectPages ()
{
    if (starts.size () < 2)
    {
        return;
    }
    QDialog dialog (this);
    dialog.setWindowTitle (txt ("Выбор страниц", "Select pages"));
    auto* layout = new QVBoxLayout (&dialog);
    auto* first = new QSpinBox;
    auto* last = new QSpinBox;
    const int maximum = int (starts.size () - 2);
    first->setRange (0, maximum);
    last->setRange (0, maximum);
    const auto indexOf = [this, maximum] (quint64 addr)
    { return qBound (0, int (std::upper_bound (starts.begin (), starts.end (), addr) - starts.begin ()) - 1, maximum); };
    const auto start = address->text ().toUInt (nullptr, 16);
    first->setValue (indexOf (start));
    last->setValue (indexOf (quint64 (start) + qMax (1, byteCount (length->text ())) - 1));
    layout->addWidget (label (bank->currentText () + "    ·    0 – " + QString::number (maximum), "group"));
    auto* columns = new QHBoxLayout;
    columns->addWidget (field (txt ("Первая", "First"), first));
    columns->addWidget (field (txt ("Последняя", "Last"), last));
    layout->addLayout (columns);
    auto* info = label ({}, "mono");
    layout->addWidget (info);
    auto* accept = button (txt ("Выбрать диапазон", "Use range"), "check", "primary");
    layout->addWidget (accept);
    const auto update = [&]
    {
        last->setMinimum (first->value ());
        const quint64 begin = starts[first->value ()];
        const quint64 stop = starts[last->value () + 1];
        info->setText (hexAddress (begin) + " – " + hexAddress (stop - 1) + "    " + amount (stop - begin));
    };
    connect (first, &QSpinBox::valueChanged, &dialog, update);
    connect (last, &QSpinBox::valueChanged, &dialog, update);
    connect (accept, &QPushButton::clicked, &dialog, &QDialog::accept);
    update ();
    dialog.setMinimumWidth (385);
    if (dialog.exec ())
    {
        address->setText (hexAddress (starts[first->value ()]));
        length->setText (QString::number (starts[last->value () + 1] - starts[first->value ()]));
    }
}

void
MemoryPane::saveDump ()
{
    const QString file = QFileDialog::getSaveFileName (this, txt ("Сохранить буфер", "Save buffer"), hexAddress (model->base) + ".bin", "BIN (*.bin)");
    if (file.isEmpty ())
    {
        return;
    }
    QSaveFile out (file);
    if (!out.open (QIODevice::WriteOnly) || out.write (model->bytes) != model->bytes.size () || !out.commit ())
    {
        QMessageBox::warning (this, "BIN", out.errorString ());
        return;
    }
    model->dirty = false;
    updateRange ();
}

bool
MemoryPane::canDiscard ()
{
    return !model->dirty || QMessageBox::question (this, "Firmware Loader",
                                                   txt ("Закрыть буфер с изменёнными байтами? Сохранить его в файл можно кнопкой «Сохранить BIN».",
                                                        "Close the edited buffer? Use Save BIN to keep a copy first."),
                                                   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

void
MemoryPane::operate (const QString& action, bool buffer)
{
    const QString input = address->text ().trimmed ();
    if (!QRegularExpression ("^(0[xX])?[0-9a-fA-F]{1,8}$").match (input).hasMatch ())
    {
        QMessageBox::warning (this, "Firmware Loader", txt ("Укажите адрес в HEX.", "Enter a hexadecimal address."));
        return;
    }
    const quint64 start = input.toUInt (nullptr, 16);
    qint64 count = byteCount (length->text ());
    QJsonObject job {{"action", action}, {"region", bank->currentData ().toString ()}, {"address", hexAddress (start)}};
    if (!buffer && (action == "compare" || action == "write"))
    {
        const auto file = QFileDialog::getOpenFileName (this, txt ("Выберите файл BIN", "Select BIN file"), {}, "BIN (*.bin)");
        if (file.isEmpty ())
        {
            return;
        }
        job["file"] = file;
        count = QFileInfo (file).size ();
    }
    if (!containsRange (start, count) || (buffer && (start != model->base || count != model->bytes.size ())))
    {
        QMessageBox::warning (this, "Firmware Loader",
                              txt ("Проверьте адрес и длину. Весь диапазон должен находиться в выбранной области памяти.",
                                   "Check the address and length. The entire range must fit in the selected memory region."));
        return;
    }
    if (action == "read" && model->dirty &&
        QMessageBox::question (this, "Firmware Loader", txt ("Заменить изменённый буфер?", "Replace edited buffer?"), QMessageBox::Yes | QMessageBox::No,
                               QMessageBox::No) != QMessageBox::Yes)
    {
        return;
    }
    job["length"] = count;
    if (buffer)
    {
        scratch = std::make_unique<QTemporaryDir> ();
        QFile file (scratch->filePath ("edited.bin"));
        if (!scratch->isValid () || !file.open (QIODevice::WriteOnly) || file.write (model->bytes) != model->bytes.size () || !file.flush ())
        {
            QMessageBox::warning (this, "BIN", txt ("Не удалось сохранить буфер.", "Unable to save the buffer."));
            return;
        }
        file.close ();
        job["file"] = file.fileName ();
        job["buffer"] = true;
    }
    else if (job.contains ("file"))
    {
        length->setText (QString::number (count));
    }
    launch (job);
}
