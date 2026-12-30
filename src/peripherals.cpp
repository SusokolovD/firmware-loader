/*!
 * \file peripherals.cpp
 * \brief Опрос и отображение регистров периферии.
 * \version 0.10.0
 * \date 2026-12-29
 */

#include "peripherals.h"
#include "desk.h"
#include "fault.h"

#include <QCheckBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QPointer>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QtEndian>

using namespace UiKit;

namespace
{
    /*! \brief Показывает предупреждение простым текстом без обработки разметки.
     * \param parent Окно владельца.
     * \param question Текст подтверждения.
     * \return Подтверждение пользователя. */
    bool confirm (QWidget* parent, const QString& question)
    {
        QMessageBox box (QMessageBox::Warning, txt ("Периферия", "Peripherals"), {}, QMessageBox::Yes | QMessageBox::Cancel, parent);
        box.setTextFormat (Qt::PlainText);
        box.setText (question);
        box.setDefaultButton (QMessageBox::Cancel);
        return box.exec () == QMessageBox::Yes;
    }

    /*! \brief Преобразует байты из памяти Cortex-M в число.
     * \param bytes Значение регистра.
     * \return Число без знакового расширения. */
    quint32 unpack (QByteArray bytes)
    {
        return qFromLittleEndian<quint32> (bytes.leftJustified (4, '\0').constData ());
    }
}

Peripherals::Peripherals (DebugLink* connection, QWidget* parent): QWidget (parent), link (connection)
{
    auto* layout = new QVBoxLayout (this);
    layout->setContentsMargins (0, 0, 0, 0);
    auto* head = new QHBoxLayout;
    caption = label ({});
    caption->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    open = button (txt ("Открыть SVD", "Open SVD"), "open");
    reset = button (txt ("Из каталога", "Use default"), "cycle");
    poll = button (txt ("Обновить", "Refresh"), "read", "primary");
    automatic = new QCheckBox (txt ("Каждые 2 с", "Every 2 s"));
    head->addWidget (caption, 1);
    head->addWidget (open);
    head->addWidget (reset);
    head->addWidget (automatic);
    head->addWidget (poll);
    layout->addLayout (head);

    auto* tools = new QHBoxLayout;
    search = new QLineEdit;
    search->setPlaceholderText (txt ("Блок, регистр, поле или адрес", "Block, register, field or address"));
    search->setClearButtonEnabled (true);
    hse = new QSpinBox;
    hse->setRange (0, 50000000);
    hse->setSingleStep (1000000);
    hse->setPrefix ("HSE  ");
    hse->setSuffix (txt (" Гц", " Hz"));
    hse->setSpecialValueText (txt ("HSE неизвестна", "HSE unknown"));
    hse->setToolTip (
        txt ("Укажите частоту источника HSE на плате для расчёта частот и скорости UART.", "Set the board HSE frequency to calculate clocks and UART rates."));
    watch = button (txt ("В опрос", "Watch"), "add");
    read = button (txt ("Прочитать", "Read"), "read");
    write = button (txt ("Изменить поле", "Edit field"), "edit");
    tools->addWidget (search, 1);
    tools->addWidget (hse);
    tools->addWidget (watch);
    tools->addWidget (read);
    tools->addWidget (write);
    layout->addLayout (tools);
    clocks = label ({});
    clocks->setWordWrap (true);
    layout->addWidget (clocks);
    auto* split = new QSplitter (Qt::Horizontal);
    tree = new QTreeWidget;
    tree->setUniformRowHeights (true);
    tree->setHeaderLabels (
        {txt ("Регистр / поле", "Register / field"), txt ("Значение", "Value"), txt ("Адрес / биты", "Address / bits"), txt ("Доступ", "Access")});
    tree->setColumnWidth (0, 190);
    tree->setColumnWidth (1, 145);
    tree->setColumnWidth (2, 110);
    tree->setAlternatingRowColors (true);
    split->addWidget (tree);
    pins = new QTreeWidget;
    pins->setHeaderLabels ({txt ("Вывод", "Pin"), txt ("Режим", "Mode"), "IN", "OUT", txt ("Подтяжка", "Pull")});
    pins->header ()->setSectionResizeMode (QHeaderView::ResizeToContents);
    pins->setRootIsDecorated (false);
    pins->setAlternatingRowColors (true);
    split->addWidget (pins);
    split->setSizes ({600, 300});
    layout->addWidget (split, 1);
    bits = label ({});
    bits->setTextFormat (Qt::RichText);
    bits->setWordWrap (true);
    bits->setToolTip (txt ("Выделены разряды, изменившиеся после предыдущего чтения.", "Highlighted bits changed since the previous read."));
    layout->addWidget (bits);
    summary = label ({});
    summary->setWordWrap (true);
    layout->addWidget (summary);
    status = label ({});
    status->setWordWrap (true);
    layout->addWidget (status);

    connect (open, &QPushButton::clicked, this,
             [this]
             {
                 editing = true;
                 const auto path = QFileDialog::getOpenFileName (this, txt ("Описание периферии", "Peripheral description"), custom, "CMSIS-SVD (*.svd *.xml)");
                 editing = false;
                 if (!path.isEmpty () && profile (path))
                 {
                     custom = path;
                     if (link->changed)
                     {
                         link->changed ();
                     }
                 }
                 controls ();
             });
    connect (reset, &QPushButton::clicked, this,
             [this]
             {
                 if (profile (link->target.value ("svd").toString ()))
                 {
                     custom.clear ();
                     controls ();
                     if (link->changed)
                     {
                         link->changed ();
                     }
                 }
             });
    connect (poll, &QPushButton::clicked, this, [this] { capture (); });
    connect (read, &QPushButton::clicked, this, &Peripherals::single);
    connect (write, &QPushButton::clicked, this, &Peripherals::edit);
    connect (watch, &QPushButton::clicked, this, &Peripherals::select);
    connect (hse, &QSpinBox::valueChanged, this,
             [this]
             {
                 render ();
                 if (link->changed)
                 {
                     link->changed ();
                 }
             });
    connect (tree, &QTreeWidget::currentItemChanged, this, &Peripherals::controls);
    connect (tree, &QTreeWidget::itemExpanded, this,
             [this] (QTreeWidgetItem* item)
             {
                 if (!item->parent () || item->parent ()->parent () || item->childCount ())
                 {
                     return;
                 }
                 const int i = item->data (0, Qt::UserRole).toInt ();
                 for (const auto& f : device.regs.at (i).fields)
                 {
                     const auto range = f.bits == 1 ? QString ("[%1]").arg (f.shift) : QString ("[%1:%2]").arg (f.shift + f.bits - 1).arg (f.shift);
                     auto* row = new QTreeWidgetItem (item, {f.name, "—", range, f.writable && device.regs.at (i).writable ? "RW" : "R"});
                     row->setToolTip (0, f.description.toHtmlEscaped ());
                     row->setData (0, Qt::UserRole, i);
                 }
                 render ();
             });
    connect (search, &QLineEdit::textChanged, this,
             [this] (const QString& text)
             {
                 for (int i = 0; i < tree->topLevelItemCount (); ++i)
                 {
                     auto* group = tree->topLevelItem (i);
                     bool visible = false;
                     for (int j = 0; j < group->childCount (); ++j)
                     {
                         auto* item = group->child (j);
                         const auto& reg = device.regs.at (item->data (0, Qt::UserRole).toInt ());
                         bool found = reg.key ().contains (text, Qt::CaseInsensitive) || item->text (2).contains (text, Qt::CaseInsensitive);
                         for (const auto& f : reg.fields)
                         {
                             found |= f.name.contains (text, Qt::CaseInsensitive);
                         }
                         item->setHidden (!found);
                         visible |= found;
                     }
                     group->setHidden (!visible);
                     if (!text.isEmpty () && visible)
                     {
                         group->setExpanded (true);
                     }
                 }
                 tree->setCurrentItem (nullptr);
             });
    auto* timer = new QTimer (this);
    connect (timer, &QTimer::timeout, this,
             [this]
             {
                 if (isVisible () && automatic->isChecked () && poll->isEnabled ())
                 {
                     capture ();
                 }
             });
    timer->start (2000);
    controls ();
}

void
Peripherals::load (const QJsonObject& options)
{
    const QSignalBlocker guard (hse);
    hse->setValue (options.value ("hseHz").toInt ());
    custom = options.value ("svd").toString ();
    const auto path = custom.isEmpty () ? link->target.value ("svd").toString () : custom;
    if (!profile (path))
    {
        device = {};
        watched.clear ();
        rebuild ();
    }
    else if (!device.builtin && options.value ("sha256") == digest)
    {
        QSet<QString> entries;
        const auto requested = options.value ("watch").toArray ();
        for (const auto& entry : requested)
        {
            if (entries.size () < 64)
            {
                entries.insert (entry.toString ());
            }
        }
        for (const auto& reg : std::as_const (device.regs))
        {
            if (watched.size () < 64 && reg.readable && !reg.risky && entries.contains (reg.key ()))
            {
                watched.insert (reg.key ());
            }
        }
        render ();
    }
    refresh ();
}

QJsonObject
Peripherals::save () const
{
    auto keys = watched.values ();
    keys.sort ();
    return {{"svd", custom}, {"hseHz", hse->value ()}, {"sha256", digest}, {"watch", QJsonArray::fromStringList (keys)}};
}

bool
Peripherals::profile (const QString& path)
{
    auto replacement = Svd::stm32f4 (link->target.value ("id").toString ());
    QString hash;
    if (!path.isEmpty ())
    {
        const QString local = QDir::fromNativeSeparators (path);
        QFile file (local);
        if (local.startsWith ("//") || !QDir::isAbsolutePath (local) || !QFileInfo (file).isFile () || !file.open (QIODevice::ReadOnly) ||
            file.size () > 16 * 1024 * 1024)
        {
            status->setText (txt ("Нужен доступный файл CMSIS-SVD до 16 МиБ. ", "Choose a readable CMSIS-SVD file up to 16 MiB. ") + path);
            return false;
        }
        const QByteArray xml = file.read (16 * 1024 * 1024 + 1);
        QString error;
        replacement = Svd::parse (xml, error);
        if (!error.isEmpty ())
        {
            status->setText (txt ("Ошибка описания SVD. ", "SVD error. ") + error);
            return false;
        }
        hash = QCryptographicHash::hash (xml, QCryptographicHash::Sha256).toHex ();
    }
    digest = hash;
    device = replacement;
    watched.clear ();
    automatic->setChecked (false);
    status->setText (device.regs.isEmpty () ? txt ("Откройте описание CMSIS-SVD для выбранного МК.", "Open a CMSIS-SVD file for this MCU.")
                     : device.builtin
                         ? txt ("Для расчёта от HSE задайте частоту генератора платы.", "For HSE-based clocks set the board oscillator frequency.")
                         : txt ("Выберите регистры для опроса. Пропущено или ограничено %1.", "Select registers for polling. Skipped or restricted: %1.")
                               .arg (device.skipped));
    caption->setToolTip (path.toHtmlEscaped ());
    rebuild ();
    return true;
}

void
Peripherals::rebuild ()
{
    const QSignalBlocker searchGuard (search);
    search->clear ();
    const QSignalBlocker guard (tree);
    tree->clear ();
    rows.clear ();
    values.clear ();
    changes.clear ();
    caption->setText (device.name);
    hse->setVisible (device.builtin);
    clocks->setVisible (device.builtin);
    pins->setVisible (device.builtin);
    summary->setVisible (device.builtin);
    watch->setVisible (!device.builtin);
    QMap<QString, QTreeWidgetItem*> groups;
    for (const auto& reg : std::as_const (device.regs))
    {
        if (!groups.contains (reg.group))
        {
            groups[reg.group] = new QTreeWidgetItem (tree, QStringList {reg.group});
        }
        auto* item = new QTreeWidgetItem (groups.value (reg.group), {reg.name, "—", hexAddress (reg.address)});
        item->setToolTip (0, reg.description.toHtmlEscaped ());
        item->setData (0, Qt::UserRole, rows.size ());
        if (!reg.fields.isEmpty ())
        {
            item->setChildIndicatorPolicy (QTreeWidgetItem::ShowIndicator);
        }
        rows.append (item);
    }
    if (!groups.isEmpty ())
    {
        tree->topLevelItem (0)->setExpanded (true);
    }
    render ();
}

int
Peripherals::index () const
{
    const auto* item = tree->currentItem ();
    return item && item->parent () ? item->data (0, Qt::UserRole).toInt () : -1;
}

const Svd::Field*
Peripherals::field () const
{
    auto* item = tree->currentItem ();
    if (!item || !item->parent () || !item->parent ()->parent ())
    {
        return nullptr;
    }
    return &device.regs.at (index ()).fields.at (item->parent ()->indexOfChild (item));
}

QJsonObject
Peripherals::snapshot () const
{
    return Svd::decode (device, values, hse->value (), watched);
}

void
Peripherals::render ()
{
    const auto decoded = snapshot ();
    const auto highlight = QBrush (QColor (night ? "#ffc365" : "#b84d09"));
    for (int i = 0; i < rows.size (); ++i)
    {
        const auto& reg = device.regs.at (i);
        const auto word = values.value (reg.address);
        const auto changed = changes.value (reg.address);
        auto* item = rows.at (i);
        const bool present = values.contains (reg.address);
        const auto access = !reg.readable ? "—" : reg.risky ? "R !" : reg.writable ? "RW" : "R";
        item->setText (3, (watched.contains (reg.key ()) ? QString ("✓ ") : QString ()) + access + QString::number (reg.bits));
        item->setText (1, present                                                                                        ? hexAddress (word)
                          : reg.gate && values.contains (reg.gate) && !(values.value (reg.gate) & (1u << reg.enableBit)) ? "OFF"
                                                                                                                         : "—");
        item->setForeground (1, changed ? highlight : QBrush ());
        for (int j = 0; j < item->childCount (); ++j)
        {
            const auto& f = reg.fields.at (j);
            auto* child = item->child (j);
            const auto value = f.get (word);
            child->setText (1, present ? (QString::number (value) + "  " + f.choices.value (value)).trimmed () : "—");
            child->setForeground (1, f.get (changed) ? highlight : QBrush ());
        }
    }
    if (device.builtin)
    {
        QStringList rates;
        for (const auto& bus : {"SYSCLK", "AHB", "APB1", "APB2"})
        {
            const auto hz = decoded.value (QString ("Clock.") + bus);
            rates << QString (bus) + "  " + (hz.isDouble () ? QString::number (hz.toDouble () / 1e6, 'g', 8) + txt (" МГц", " MHz") : "—");
        }
        clocks->setText (rates.join ("     "));
        QStringList serial;
        for (const auto& port : {"USART1", "USART2", "USART3", "UART4", "UART5", "USART6"})
        {
            const auto baud = decoded.value (QString (port) + ".Baud");
            if (decoded.value (QString (port) + ".CR1.UE").toInt ())
            {
                serial << QString (port) + "  " + (baud.isDouble () ? QString::number (baud.toInteger ()) : "—");
            }
        }
        const auto irqs = decoded.value ("IRQ.Active").toString ("—");
        const auto vector = decoded.value ("SCB.ICSR.VECTACTIVE").toInt (-1);
        const auto fault = vector < 0 ? QString () : Cortex::faultName (quint32 (vector));
        summary->setText ("UART  ·  " + (serial.isEmpty () ? "—" : serial.join ("    ") + txt (" бод", " baud")) + "\n" +
                          txt ("Активные IRQ  ·  ", "Active IRQs  ·  ") + (irqs.isEmpty () ? txt ("нет", "none") : irqs) + "    VECTACTIVE  " +
                          (vector < 0 ? QString ("—") : QString::number (vector)) + (fault.isEmpty () ? QString () : " " + fault));
        int row = 0;
        for (const auto& reg : std::as_const (device.regs))
        {
            if (reg.name != "MODER" || !decoded.contains (reg.key ()))
            {
                continue;
            }
            for (const auto& f : reg.fields)
            {
                const auto key = reg.group + ".";
                auto* item = row < pins->topLevelItemCount () ? pins->topLevelItem (row) : new QTreeWidgetItem (pins);
                ++row;
                const auto mode = decoded.value (reg.key () + "." + f.name).toInt ();
                const auto pull = decoded.value (key + "PUPDR." + f.name).toInt (-1);
                const auto alternate = decoded.value (key + (f.shift < 16 ? "AFRL." : "AFRH.") + f.name);
                item->setText (0, f.name);
                item->setText (1, mode == 2 && alternate.isDouble () ? QString ("AF%1").arg (alternate.toInt ())
                                  : mode == 3                        ? txt ("Аналог.", "Analog")
                                                                     : f.choices.value (mode));
                for (int column : {2, 3})
                {
                    const auto value = decoded.value (key + (column == 2 ? "IDR." : "ODR.") + f.name);
                    const bool high = value.toInt () != 0;
                    const bool shown = value.isDouble () && mode != 3 && (column == 2 || mode == 1);
                    item->setText (column, shown ? (high ? "● 1" : "○ 0") : "—");
                    item->setForeground (column, shown && high ? QBrush (QColor (night ? "#71dea8" : "#057454")) : QBrush ());
                }
                item->setText (4, pull == 1 ? "↑" : pull == 2 ? "↓" : pull == 0 ? txt ("Нет", "None") : pull == 3 ? "?" : "—");
            }
        }
        while (pins->topLevelItemCount () > row)
        {
            delete pins->takeTopLevelItem (row);
        }
    }
    controls ();
}

void
Peripherals::controls ()
{
    const bool ready = !busy && !editing;
    const bool online = link->online && link->read && ready;
    const bool canPoll = device.builtin || !watched.isEmpty ();
    const auto* reg = index () >= 0 ? &device.regs.at (index ()) : nullptr;
    const bool enabled = reg && (!reg->gate || (values.value (reg->gate) & (1u << reg->enableBit)));
    open->setEnabled (ready);
    reset->setEnabled (ready && !custom.isEmpty ());
    poll->setEnabled (online && canPoll);
    automatic->setEnabled (canPoll && link->online);
    hse->setEnabled (ready);
    watch->setEnabled (ready && reg && reg->readable && !reg->risky);
    if (!device.builtin)
    {
        const bool included = reg && watched.contains (reg->key ());
        const auto text = included ? txt ("Убрать", "Unwatch") : txt ("В опрос", "Watch");
        if (watch->text () != text)
        {
            watch->setText (text);
            watch->setIcon (glyph (included ? "close" : "add"));
        }
        watch->setToolTip (included ? txt ("Убрать регистр из опроса", "Remove register from polling")
                                    : txt ("Добавить регистр в опрос", "Include register in polling"));
    }
    read->setEnabled (online && enabled && reg->readable);
    write->setEnabled (online && link->write && link->halted && enabled && reg->writable && field () && field ()->writable && values.contains (reg->address));
    write->setToolTip (txt ("Остановите ядро, прочитайте регистр и выберите доступное поле.", "Halt the core, read the register and select a writable field."));
    QString binary;
    if (reg && values.contains (reg->address))
    {
        for (int i = reg->bits - 1; i >= 0; --i)
        {
            const bool changed = changes.value (reg->address) & (1u << i);
            const auto digit = QString::number ((values.value (reg->address) >> i) & 1);
            binary += changed ? "<b style='background-color:#ffc365;color:#352000'>" + digit + "</b>" : digit;
            if (i % 4 == 0)
            {
                binary += " ";
            }
        }
    }
    bits->setText (binary.isEmpty () ? QString () : "<code>" + reg->key ().toHtmlEscaped () + "&nbsp;&nbsp;" + binary + "</code>");
    bits->setVisible (!binary.isEmpty ());
}

void
Peripherals::refresh ()
{
    if (!link->online && wasOnline)
    {
        ++generation;
        automatic->setChecked (false);
        values.clear ();
        changes.clear ();
        render ();
        if (busy)
        {
            finish (txt ("Соединение закрыто", "Disconnected"));
        }
    }
    wasOnline = link->online;
    controls ();
}

void
Peripherals::capture (Result done)
{
    if (busy || editing || !link->online || !link->read)
    {
        if (done)
        {
            done ({}, txt ("Периферия занята или недоступна", "Peripheral access unavailable or busy"));
        }
        return;
    }
    if (!device.builtin && watched.isEmpty ())
    {
        if (done)
        {
            done ({}, {});
        }
        return;
    }
    callback = std::move (done);
    pending.clear ();
    cursor = 0;
    busy = true;
    controls ();
    next ();
}

void
Peripherals::next ()
{
    const auto& regs = device.regs;
    while (cursor < regs.size () && !Svd::pollable (regs.at (cursor), device.builtin, watched, pending))
    {
        ++cursor;
    }
    if (cursor >= regs.size ())
    {
        finish ({}, true);
        return;
    }
    const auto& first = regs.at (cursor++);
    const int stride = first.bits / 8;
    int count = stride;
    /* Не объединяем через пробелы, соседние блоки или регистры с побочным эффектом. */
    while (cursor < regs.size () && count < 64)
    {
        const auto& reg = regs.at (cursor);
        if (reg.group != first.group || reg.bits != first.bits || reg.address != first.address + count ||
            !Svd::pollable (reg, device.builtin, watched, pending))
        {
            break;
        }
        ++cursor;
        count += stride;
    }
    link->read (first.address, count, first.bits,
                [this, guard = QPointer<Peripherals> (this), token = generation, address = first.address, count, stride] (QByteArray data, QString error)
                {
                    if (!guard || token != generation)
                    {
                        return;
                    }
                    if (!error.isEmpty () || data.size () != count || !link->online)
                    {
                        finish (hexAddress (address) + "  " + (error.isEmpty () ? txt ("Неполный ответ", "Incomplete reply") : error));
                        return;
                    }
                    for (int i = 0; i < count; i += stride)
                    {
                        pending.insert (address + i, unpack (data.mid (i, stride)));
                    }
                    next ();
                });
}

void
Peripherals::finish (const QString& error, bool complete)
{
    auto done = std::exchange (callback, {});
    busy = false;
    if (!error.isEmpty ())
    {
        automatic->setChecked (false);
        status->setText (error);
        if (link->log)
        {
            link->log (error);
        }
    }
    else
    {
        changes.clear ();
        for (auto it = pending.cbegin (); it != pending.cend (); ++it)
        {
            changes.insert (it.key (), it.value () ^ values.value (it.key (), it.value ()));
        }
        if (complete)
        {
            values.clear ();
        }
        values.insert (pending);
        /* Одиночное чтение RCC может обнаружить отключение тактирования после предыдущего полного снимка. */
        if (device.builtin && !complete)
        {
            for (const auto& reg : std::as_const (device.regs))
            {
                if (reg.gate && !Svd::pollable (reg, true, {}, values))
                {
                    values.remove (reg.address);
                }
            }
        }
        status->setText (txt ("Прочитано регистров • %1", "Registers read • %1").arg (pending.size ()));
    }
    pending.clear ();
    render ();
    if (done)
    {
        done (error.isEmpty () ? snapshot () : QJsonObject (), error);
    }
}

void
Peripherals::single ()
{
    if (!read->isEnabled ())
    {
        return;
    }
    const auto reg = device.regs.at (index ());
    if (reg.risky)
    {
        editing = true;
        const bool accepted = confirm (
            this, reg.key () + "  " + hexAddress (reg.address) + "\n" +
                      txt ("Чтение может сбросить флаги или извлечь данные из FIFO. Продолжить?", "Reading can clear flags or pop FIFO data. Continue?"));
        editing = false;
        controls ();
        if (!accepted || !link->online)
        {
            return;
        }
    }
    busy = true;
    controls ();
    link->read (reg.address, reg.bits / 8, reg.bits,
                [this, guard = QPointer<Peripherals> (this), token = generation, reg] (QByteArray data, QString error)
                {
                    if (!guard || token != generation)
                    {
                        return;
                    }
                    if (error.isEmpty () && data.size () == reg.bits / 8)
                    {
                        pending.insert (reg.address, unpack (data));
                        finish ({});
                    }
                    else
                    {
                        finish (error.isEmpty () ? txt ("Неполный ответ", "Incomplete reply") : error);
                    }
                });
}

void
Peripherals::select ()
{
    if (!watch->isEnabled ())
    {
        return;
    }
    const auto& reg = device.regs.at (index ());
    if (!watched.remove (reg.key ()))
    {
        if (watched.size () >= 64)
        {
            status->setText (txt ("Для опроса можно выбрать до 64 регистров.", "Select up to 64 registers for polling."));
            return;
        }
        editing = true;
        const bool accepted = confirm (this, reg.key () + "  " + hexAddress (reg.address) + "\n" +
                                                 txt ("Проверьте по документации, что чтение не имеет побочных эффектов. Включить в опрос и сравнение?",
                                                      "Verify in the reference manual that reads have no side effects. Include in polling and comparison?"));
        editing = false;
        if (!accepted)
        {
            controls ();
            return;
        }
        watched.insert (reg.key ());
    }
    render ();
    if (link->changed)
    {
        link->changed ();
    }
}

void
Peripherals::edit ()
{
    if (!write->isEnabled () || !field () || !link->write)
    {
        return;
    }
    const auto reg = device.regs.at (index ());
    const auto f = *field ();
    const auto before = values.value (reg.address);
    const auto token = generation;
    if (reg.address < 0x40000000 || reg.address >= 0x60000000 || !reg.writable || reg.risky || !f.writable)
    {
        return;
    }
    editing = true;
    bool accepted = false;
    const auto name = reg.key () + "." + f.name;
    const auto text = QInputDialog::getText (this, name, txt ("Значение поля, 0…%1 или 0x…", "Field value, 0…%1 or 0x…").arg (f.mask ()), QLineEdit::Normal,
                                             QString::number (f.get (before)), &accepted);
    bool ok = false;
    const auto value = text.trimmed ().toUInt (&ok, text.trimmed ().startsWith ("0x", Qt::CaseInsensitive) ? 16 : 10);
    if (!accepted || !ok || value > f.mask () || value == f.get (before))
    {
        if (accepted && (!ok || value > f.mask ()))
        {
            status->setText (txt ("Значение не помещается в поле.", "Value does not fit the field."));
        }
        editing = false;
        controls ();
        return;
    }
    const auto after = (before & ~(f.mask () << f.shift)) | (value << f.shift);
    const bool commit = confirm (this, name + "   " + hexAddress (reg.address) + "\n" + hexAddress (before) + "  →  " + hexAddress (after) + "\n" +
                                           txt ("Записать регистр? Изменение может нарушить работу платы и связь с отладчиком.",
                                                "Write this register? The change may disrupt the board and debugger connection."));
    editing = false;
    controls ();
    if (!commit || token != generation || !link->online || !link->halted)
    {
        return;
    }
    busy = true;
    controls ();
    const QPointer<Peripherals> guard (this);
    link->read (reg.address, reg.bits / 8, reg.bits,
                [this, guard, token, reg, before, after, f] (QByteArray data, QString error)
                {
                    if (!guard || token != generation)
                    {
                        return;
                    }
                    if (!error.isEmpty () || !link->online || !link->halted || data.size () != reg.bits / 8 || unpack (data) != before)
                    {
                        finish (error.isEmpty () ? txt ("Состояние изменилось. Повторите чтение.", "State changed. Read the register again.") : error);
                        return;
                    }
                    QByteArray bytes (4, '\0');
                    qToLittleEndian<quint32> (after, bytes.data ());
                    link->write (reg.address, bytes.left (reg.bits / 8), reg.bits,
                                 [this, guard, token, reg, after, f] (QString result)
                                 {
                                     if (!guard || token != generation)
                                     {
                                         return;
                                     }
                                     if (!result.isEmpty ())
                                     {
                                         finish (result);
                                         return;
                                     }
                                     link->read (reg.address, reg.bits / 8, reg.bits,
                                                 [this, guard, token, reg, after, f] (QByteArray actual, QString problem)
                                                 {
                                                     if (!guard || token != generation)
                                                     {
                                                         return;
                                                     }
                                                     if (!problem.isEmpty () || actual.size () != reg.bits / 8 || f.get (unpack (actual)) != f.get (after))
                                                     {
                                                         values.remove (reg.address);
                                                         finish (problem.isEmpty () ? txt ("Не удалось подтвердить запись поля", "Field verification failed")
                                                                                    : problem);
                                                         return;
                                                     }
                                                     pending.insert (reg.address, unpack (actual));
                                                     finish ({});
                                                     status->setText (txt ("Поле записано и проверено", "Field written and verified"));
                                                 });
                                 });
                });
}
