/*!
 * \file debugpane.cpp
 * \brief Интерактивная отладка, точки останова и сравнение с эталоном.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "debugpane.h"
#include "cpupane.h"
#include "elfpane.h"
#include "peripherals.h"
#include "watches.h"
#include <QCryptographicHash>
#include <QHeaderView>
#include <QMessageBox>
#include <QTabBar>
#include <QTimer>
#include <QtEndian>

using namespace UiKit;

DebugPane::DebugPane (QJsonObject target, QJsonObject options, QWidget* parent): QWidget (parent)
{
    auto* layout = new QVBoxLayout (this);
    layout->setContentsMargins (0, 10, 0, 0);
    layout->setSpacing (6);
    auto* row = new QHBoxLayout;
    row->setSpacing (4);
    attach = button (txt ("Подключить", "Attach"), {}, "primary");
    attach->setObjectName ("debugAttach");
    attach->setToolTip (txt ("Подключиться без сброса и остановки ядра", "Attach without resetting or halting"));
    pause = button (txt ("Пауза", "Halt"), "pause", "flat");
    resume = button (txt ("Пуск", "Run"), "play", "flat");
    step = button (txt ("Шаг", "Step"), "step", "flat");
    reset = button (txt ("Сброс", "Reset"), "cycle", "flat");
    for (auto* control : {attach, pause, resume, step, reset})
    {
        row->addWidget (control);
    }
    status = label ({}, "accent");
    status->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    status->setAlignment (Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget (status, 1);
    layout->addLayout (row);
    pages = new QTabWidget;
    pages->setObjectName ("debugTools");
    pages->tabBar ()->setObjectName ("debugBar");
    pages->setUsesScrollButtons (true);
    pages->setMinimumHeight (270);
    layout->addWidget (pages, 1);
    auto& link = session.link;
    link.target = target;
    link.log = [this] (QString line)
    {
        if (journal)
        {
            journal (line);
        }
    };
    link.changed = [this]
    {
        if (modified)
        {
            modified ();
        }
    };
    link.pause = [this] { control ("halt"); };
    link.breakpoint = [this] (quint32 address) { point (address, 0, true); };
    link.watchpoint = [this] (quint32 address, int width) { point (address, width, false); };
    watch = new Watches (&link);
    watch->load (options["watches"].toObject ());
    elf = new ElfPane (&link);
    link.symbol = [this] (quint32 address)
    {
        const auto symbol = elf->symbol (address);
        return symbol.isEmpty () ? watch->symbol (address) : symbol;
    };
    cpu = new CpuPane (&link);
    peripheral = new Peripherals (&link);
    peripheral->load (options["peripherals"].toObject ());
    referenceData = options["reference"].toObject ();
    for (const auto& key : options["ignored"].toArray ())
    {
        ignore.insert (key.toString ());
    }
    pages->addTab (cpu, txt ("Ядро", "Core"));
    pages->addTab (cpu->diagnosisPage (), txt ("Диагностика", "Faults"));
    pages->addTab (peripheral, txt ("Периферия", "Peripherals"));
    pages->addTab (watch, txt ("Наблюдение", "Watch"));
    pages->addTab (watch->searchPage (), txt ("Поиск ОЗУ", "RAM search"));
    pages->addTab (pointsPage (), txt ("Точки", "Breakpoints"));
    pages->addTab (comparePage (), txt ("Сравнение", "Compare"));
    const auto index = pages->addTab (elf, "ELF");
    link.exception = [this] (const QString& name)
    {
        exception = name;
        updateControls ();
    };
    connect (pages, &QTabWidget::currentChanged, this,
             [this] (int page)
             {
                 if (page == 1 && session.link.online && !session.link.halted && !closing)
                 {
                     cpu->refresh ();
                 }
             });
    elf->badge = [this, index] (const QString& mark) { pages->setTabText (index, mark.isEmpty () ? "ELF" : "ELF " + mark); };
    elf->symbolsChanged = [this] (const ElfImage& image)
    {
        watch->setElf (image);
        for (int i = 0; i < points->rowCount (); ++i)
        {
            points->item (i, 2)->setText (session.link.symbol (points->item (i, 0)->data (Qt::UserRole).toUInt ()));
        }
        cpu->refresh ();
    };
    elf->navigate = [this] (const ElfSymbol& entry)
    {
        if (entry.function)
        {
            pages->setCurrentWidget (cpu);
            cpu->showCode (entry.address);
        }
        else
        {
            pages->setCurrentWidget (watch);
            watch->selectAddress (entry.address);
        }
    };
    elf->load (options["elf"].toObject ());
    session.changed = [this] { refresh (); };
    session.finished = [this] (QString error)
    {
        points->setRowCount (0);
        measured = {};
        render ();
        fault->setChecked (false);
        if (!other.busy ())
        {
            sampling = false;
        }
        closing = false;
        pending = false;
        refresh ();
        session.link.log (error.isEmpty () ? txt ("Отладчик отключён", "Debugger detached") : error);
        if (state)
        {
            state ();
        }
    };
    connect (attach, &QPushButton::clicked, this,
             [this]
             {
                 if (session.busy ())
                 {
                     const bool armed = fault->isChecked () || points->rowCount ();
                     if (session.link.online && (armed || session.link.halted))
                     {
                         const auto message = session.link.halted ? txt ("Ядро останется остановленным. Отключиться?", "The core will remain halted. Detach?")
                                                                  : txt ("Для снятия точек потребуется краткая остановка ядра. Отключиться?",
                                                                         "Removing breakpoints briefly halts the core. Detach?");
                         if (QMessageBox::question (this, "OpenOCD", message, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes ||
                             !session.busy ())
                         {
                             return;
                         }
                     }
                     closing = true;
                     other.stop ();
                     session.stop ();
                 }
                 else if (device)
                 {
                     auto profile = device ();
                     profile["ru"] = ru;
                     session.start (profile);
                 }
                 updateControls ();
                 if (state)
                 {
                     state ();
                 }
             });
    connect (pause, &QPushButton::clicked, this, [this] { control ("halt"); });
    connect (resume, &QPushButton::clicked, this, [this] { control ("resume"); });
    connect (step, &QPushButton::clicked, this, [this] { control ("step"); });
    connect (reset, &QPushButton::clicked, this,
             [this]
             {
                 if (QMessageBox::question (this, "OpenOCD", txt ("Сбросить МК и остановить ядро?", "Reset and halt the MCU?"),
                                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
                 {
                     control ("reset halt");
                 }
             });
    refresh ();
}

bool
DebugPane::busy () const
{
    return session.busy () || other.busy ();
}

void
DebugPane::openElf (const QString& path)
{
    pages->setCurrentWidget (elf);
    elf->open (path);
}

QJsonObject
DebugPane::save () const
{
    return {{"watches", watch->save ()},
            {"elf", elf->save ()},
            {"peripherals", peripheral->save ()},
            {"reference", referenceData},
            {"ignored", QJsonArray::fromStringList (ignore.values ())}};
}

void
DebugPane::updateControls ()
{
    const bool online = session.link.online;
    const bool available = online && !closing && !pending && !sampling;
    const bool stopped = available && session.link.halted;
    attach->setText (online ? txt ("Отключить", "Detach") : session.busy () ? txt ("Отмена", "Cancel") : txt ("Подключить", "Attach"));
    attach->setEnabled (!closing && !pending && (session.busy () || !other.busy ()));
    pause->setEnabled (available && !stopped);
    resume->setEnabled (stopped);
    step->setEnabled (stopped);
    reset->setEnabled (available);
    pointActions->setEnabled (stopped);
    fault->setEnabled (stopped);
    baseline->setEnabled (available);
    compare->setEnabled (available && !referenceData.isEmpty ());
    sourceBox->setEnabled (!sampling);
    flash->setEnabled (!sampling);
    status->setText (closing                 ? txt ("Отключение…", "Detaching…")
                     : !session.busy ()      ? txt ("Подключение без сброса", "Attach without reset")
                     : !online               ? txt ("Подключение…", "Attaching…")
                     : session.link.halted   ? txt ("Пауза", "Halted") + " · " + session.link.reason
                     : !exception.isEmpty () ? exception + txt (" · снимок", " · snapshot")
                                             : txt ("Выполняется", "Running"));
    pages->setTabText (1, txt ("Диагностика", "Faults") + (exception.isEmpty () ? QString () : " !"));
    status->setToolTip (status->text ());
}

void
DebugPane::refresh ()
{
    exception.clear ();
    updateControls ();
    elf->refresh ();
    cpu->refresh ();
    watch->refresh ();
    peripheral->refresh ();
}

void
DebugPane::report (QString error)
{
    pending = false;
    updateControls ();
    if (!error.isEmpty ())
    {
        session.link.log (error);
        status->setText (txt ("Ошибка · см. журнал", "Error · see log"));
        status->setToolTip (error);
    }
}

void
DebugPane::control (QString operation)
{
    if (!pending && session.link.online)
    {
        pending = true;
        updateControls ();
        session.control (operation, [this] (QString error) { report (error); });
    }
}

QWidget*
DebugPane::pointsPage ()
{
    auto* box = new QWidget;
    auto* layout = new QVBoxLayout (box);
    layout->setContentsMargins (0, 8, 0, 0);
    pointActions = new QWidget;
    auto* row = new QHBoxLayout (pointActions);
    row->setContentsMargins (0, 0, 0, 0);
    auto* address = new QLineEdit;
    address->setPlaceholderText ("0x08000000");
    auto* kind = new QComboBox;
    kind->addItem (txt ("Исполнение", "Execute"), 0);
    for (int size : {1, 2, 4})
    {
        kind->addItem (txt ("Запись · ", "Write · ") + QString::number (size * 8) + " bit", size);
    }
    auto* add = button (txt ("Добавить", "Add"), "add");
    auto* remove = button (txt ("Снять", "Remove"), "clear");
    row->addWidget (address, 1);
    row->addWidget (kind);
    row->addWidget (add);
    row->addWidget (remove);
    layout->addWidget (pointActions);
    points = new QTableWidget (0, 3);
    points->setHorizontalHeaderLabels ({txt ("Адрес", "Address"), txt ("Условие", "Condition"), txt ("Символ", "Symbol")});
    points->horizontalHeader ()->setSectionResizeMode (QHeaderView::Stretch);
    points->setSelectionBehavior (QAbstractItemView::SelectRows);
    points->setSelectionMode (QAbstractItemView::SingleSelection);
    points->setEditTriggers (QAbstractItemView::NoEditTriggers);
    points->verticalHeader ()->hide ();
    layout->addWidget (points);
    fault = button (txt ("Перехват HardFault", "Catch HardFault"), "link");
    fault->setCheckable (true);
    auto* line = new QHBoxLayout;
    line->addWidget (fault);
    line->addWidget (label (txt ("Для изменения точек остановите ядро.", "Halt the core to edit breakpoints."), "muted"));
    line->addStretch ();
    layout->addLayout (line);
    connect (add, &QPushButton::clicked, this,
             [this, address, kind]
             {
                 bool ok = false;
                 const auto location = address->text ().trimmed ().toUInt (&ok, 16);
                 if (!ok)
                 {
                     address->setFocus ();
                     address->selectAll ();
                     report (txt ("Укажите шестнадцатеричный адрес", "Enter a hexadecimal address"));
                     return;
                 }
                 point (location, kind->currentData ().toInt (), false);
             });
    connect (remove, &QPushButton::clicked, this,
             [this]
             {
                 const auto row = points->currentRow ();
                 if (row >= 0)
                 {
                     point (points->item (row, 0)->data (Qt::UserRole).toUInt (), points->item (row, 1)->data (Qt::UserRole).toInt (), true);
                 }
             });
    connect (fault, &QPushButton::clicked, this,
             [this] (bool enable)
             {
                 pending = true;
                 updateControls ();
                 session.catchFault (enable,
                                     [this, enable] (QString text, QString error)
                                     {
                                         fault->setChecked (error.isEmpty () ? enable : !enable);
                                         if (!text.isEmpty ())
                                         {
                                             session.link.log (text);
                                         }
                                         report (error);
                                     });
             });
    return box;
}

void
DebugPane::point (quint32 address, int width, bool toggle)
{
    if (!session.link.halted || pending)
    {
        session.link.log (txt ("Сначала остановите ядро", "Halt the core first"));
        return;
    }
    int found = -1;
    for (int i = 0; i < points->rowCount (); ++i)
    {
        if (points->item (i, 0)->data (Qt::UserRole).toUInt () == address)
        {
            if (points->item (i, 1)->data (Qt::UserRole).toInt () != width || !toggle)
            {
                session.link.log (txt ("По адресу уже есть точка", "A point already exists at this address"));
                return;
            }
            found = i;
        }
    }
    pending = true;
    updateControls ();
    session.point (address, width, found < 0,
                   [this, address, width, found] (QString error)
                   {
                       if (error.isEmpty ())
                       {
                           if (found >= 0)
                           {
                               points->removeRow (found);
                           }
                           else
                           {
                               const int index = points->rowCount ();
                               points->insertRow (index);
                               points->setItem (index, 0, new QTableWidgetItem (hexAddress (address)));
                               points->item (index, 0)->setData (Qt::UserRole, address);
                               const auto kind = width ? txt ("Запись · ", "Write · ") + QString::number (width * 8) + " bit" : txt ("Исполнение", "Execute");
                               points->setItem (index, 1, new QTableWidgetItem (kind));
                               points->item (index, 1)->setData (Qt::UserRole, width);
                               points->setItem (index, 2, new QTableWidgetItem (session.link.symbol (address)));
                               points->selectRow (index);
                           }
                           session.link.log ((found < 0 ? txt ("Точка установлена · ", "Point set · ") : txt ("Точка снята · ", "Point removed · ")) +
                                             hexAddress (address));
                       }
                       report (error);
                   });
}

QWidget*
DebugPane::comparePage ()
{
    auto* panel = new QWidget;
    auto* layout = new QVBoxLayout (panel);
    layout->setContentsMargins (0, 8, 0, 0);
    auto* row = new QHBoxLayout;
    sourceBox = new QComboBox;
    sourceBox->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
    sourceBox->setMinimumContentsLength (10);
    sourceBox->addItem (txt ("Эта плата", "This board"));
    baseline = button (txt ("Снять эталон", "Set reference"), "read");
    baseline->setObjectName ("debugReference");
    flash = new QCheckBox ("SHA-256 Flash");
    compare = button (txt ("Сравнить", "Compare"), "compare");
    compare->setObjectName ("debugCompare");
    row->addWidget (sourceBox, 1);
    row->addWidget (flash);
    row->addWidget (baseline);
    row->addWidget (compare);
    layout->addLayout (row);
    comparison = new QTableWidget (0, 3);
    comparison->setObjectName ("debugDiff");
    comparison->horizontalHeader ()->setSectionResizeMode (QHeaderView::Stretch);
    comparison->setHorizontalHeaderLabels ({txt ("Учитывать параметр", "Include parameter"), txt ("Эталон", "Reference"), txt ("Эта плата", "This board")});
    comparison->verticalHeader ()->hide ();
    comparison->setEditTriggers (QAbstractItemView::NoEditTriggers);
    layout->addWidget (comparison);
    auto* bottom = new QHBoxLayout;
    result = label ({}, "muted");
    result->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    differences = new QCheckBox (txt ("Только различия", "Differences only"));
    bottom->addWidget (result, 1);
    bottom->addWidget (differences);
    layout->addLayout (bottom);
    connect (pages, &QTabWidget::currentChanged, this,
             [this, panel]
             {
                 if (pages->currentWidget () != panel || !boards || !device || sampling)
                 {
                     return;
                 }
                 sourceBox->clear ();
                 sourceBox->addItem (txt ("Эта плата", "This board"));
                 const auto current = device ();
                 for (const auto& entry : boards ())
                 {
                     const auto board = entry.toObject ();
                     if (board["id"] != current["id"] && board["target"] == current["target"])
                     {
                         sourceBox->addItem (board["name"].toString () + " · " + board["probe"].toString (), board);
                     }
                 }
             });
    connect (differences, &QCheckBox::toggled, this, [this] { render (); });
    connect (comparison, &QTableWidget::itemChanged, this,
             [this] (QTableWidgetItem* item)
             {
                 if (item->column () != 0)
                 {
                     return;
                 }
                 if (item->checkState () == Qt::Checked)
                 {
                     ignore.remove (item->text ());
                 }
                 else
                 {
                     ignore.insert (item->text ());
                 }
                 session.link.changed ();
                 QTimer::singleShot (0, this, [this] { render (); });
             });
    connect (baseline, &QPushButton::clicked, this, [this] { capture (true); });
    connect (compare, &QPushButton::clicked, this, [this] { capture (false); });
    other.link.target = session.link.target;
    other.link.log = session.link.log;
    other.changed = [this]
    {
        if (!peer && !closing)
        {
            peer = new Peripherals (&other.link, this);
            peer->hide ();
            peer->load (peripheral->save ());
            measure (&other, peer, true);
        }
    };
    other.finished = [this] (QString error)
    {
        if (peer)
        {
            peer->deleteLater ();
            peer = nullptr;
        }
        sampling = false;
        if (!error.isEmpty ())
        {
            render ();
        }
        report (error);
        if (state)
        {
            state ();
        }
    };
    flash->setChecked (referenceData.contains ("Flash.SHA256"));
    render ();
    return panel;
}

void
DebugPane::capture (bool reference)
{
    if (sampling || !session.link.online)
    {
        return;
    }
    if (reference && !referenceData.isEmpty () &&
        QMessageBox::question (this, baseline->text (), txt ("Заменить эталон в проекте?", "Replace the project reference?"),
                               QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
    {
        return;
    }
    if (!session.link.online)
    {
        return;
    }
    measured = {};
    render ();
    sampling = true;
    updateControls ();
    result->setText (txt ("Чтение параметров…", "Reading parameters…"));
    if (reference && sourceBox->currentIndex () > 0)
    {
        auto profile = sourceBox->currentData ().toJsonObject ();
        profile["ru"] = ru;
        other.start (profile);
        return;
    }
    measure (&session, peripheral, reference);
}

void
DebugPane::measure (DebugSession* source, Peripherals* model, bool reference)
{
    const auto finish = [this, source, reference] (QJsonObject values, QString error)
    {
        if (source == &other)
        {
            other.stop ();
        }
        else
        {
            sampling = false;
        }
        if (error.isEmpty ())
        {
            if (reference)
            {
                referenceData = values;
                measured = {};
                session.link.changed ();
            }
            else
            {
                measured = values;
            }
        }
        render ();
        if (!error.isEmpty ())
        {
            result->setText (reference ? txt ("Эталон не обновлён", "Reference unchanged") : txt ("Сравнение не выполнено", "Comparison failed"));
        }
        report (error);
    };
    model->capture (
        [this, source, finish] (QJsonObject fields, const QString& problem)
        {
            if (!problem.isEmpty ())
            {
                finish ({}, problem);
                return;
            }
            source->link.read (0xe000ed28, 8, 32,
                               [this, source, fields, finish] (QByteArray data, QString error) mutable
                               {
                                   if (data.size () != 8)
                                   {
                                       finish ({}, error.isEmpty () ? "SCB read failed" : error);
                                       return;
                                   }
                                   fields["SCB.CFSR"] = hexAddress (qFromLittleEndian<quint32> (data.constData ()));
                                   fields["SCB.HFSR"] = hexAddress (qFromLittleEndian<quint32> (data.constData () + 4));
                                   if (!flash->isChecked ())
                                   {
                                       finish (fields, {});
                                       return;
                                   }
                                   const auto base = source->link.target["base"].toString ().toUInt (nullptr, 0);
                                   const auto size = source->link.target["size"].toInt ();
                                   source->link.read (base, size, 32,
                                                      [fields, finish, size] (QByteArray bytes, QString problem) mutable
                                                      {
                                                          if (bytes.size () != size || !problem.isEmpty ())
                                                          {
                                                              finish ({}, problem.isEmpty () ? "Flash read failed" : problem);
                                                              return;
                                                          }
                                                          fields["Flash.SHA256"] =
                                                              QString::fromLatin1 (QCryptographicHash::hash (bytes, QCryptographicHash::Sha256).toHex ());
                                                          finish (fields, {});
                                                      });
                               });
        });
}

void
DebugPane::render ()
{
    const QSignalBlocker guard (comparison);
    QStringList keys = referenceData.keys () + measured.keys ();
    keys.removeDuplicates ();
    keys.sort ();
    comparison->setRowCount (0);
    int count = 0;
    for (const auto& key : keys)
    {
        const bool include = !ignore.contains (key);
        const bool changed = include && !measured.isEmpty () && referenceData.value (key) != measured.value (key);
        count += changed;
        if (!changed && differences->isChecked ())
        {
            continue;
        }
        const int row = comparison->rowCount ();
        comparison->insertRow (row);
        comparison->setItem (row, 0, new QTableWidgetItem (key));
        comparison->item (row, 0)->setCheckState (include ? Qt::Checked : Qt::Unchecked);
        for (int column : {1, 2})
        {
            const auto value = (column == 1 ? referenceData : measured).value (key);
            auto* cell = new QTableWidgetItem (value.isUndefined () ? QString ("—") : value.toVariant ().toString ());
            if (changed)
            {
                cell->setForeground (QColor (night ? "#ffc38a" : "#b44815"));
            }
            cell->setToolTip (cell->text ());
            comparison->setItem (row, column, cell);
        }
    }
    result->setText (referenceData.isEmpty () ? txt ("Выберите плату и снимите эталон.", "Choose a reference board.")
                     : measured.isEmpty ()    ? txt ("Эталон в проекте · ", "Reference in project · ") + QString::number (referenceData.size ())
                                              : txt ("Различий · ", "Differences · ") + QString::number (count));
}
