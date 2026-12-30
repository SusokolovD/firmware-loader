/*!
 * \file cpupane.cpp
 * \brief Регистры, дизассемблер, стек и диагностика исключений Cortex-M3/M4.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "cpupane.h"
#include "desk.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QSplitter>
#include <QTableWidget>
#include <QTextBrowser>
#include <QtEndian>

using namespace UiKit;

/*!
 * \brief Создаёт компактную колонку отладчика.
 * \param split Общий разделитель ширины.
 * \param title Название группы.
 * \return Компоновка колонки.
 */
static QVBoxLayout*
column (QSplitter* split, const QString& title)
{
    auto* widget = new QWidget (split);
    auto* layout = new QVBoxLayout (widget);
    layout->setContentsMargins (5, 0, 5, 0);
    layout->setSpacing (6);
    layout->addWidget (label (title, "group"));
    return layout;
}

/*!
 * \brief Создаёт таблицу с моноширинным начертанием данных.
 * \param layout Родительская колонка.
 * \param headings Названия столбцов.
 * \return Таблица без встроенного редактирования.
 */
static QTableWidget*
grid (QVBoxLayout* layout, const QStringList& headings)
{
    auto* table = new QTableWidget (0, headings.size ());
    table->setObjectName ("hex");
    table->setHorizontalHeaderLabels (headings);
    table->setSelectionBehavior (QAbstractItemView::SelectRows);
    table->setSelectionMode (QAbstractItemView::SingleSelection);
    table->setEditTriggers (QAbstractItemView::NoEditTriggers);
    table->setShowGrid (false);
    table->setAlternatingRowColors (true);
    table->verticalHeader ()->hide ();
    table->verticalHeader ()->setDefaultSectionSize (24);
    table->horizontalHeader ()->setSectionResizeMode (QHeaderView::ResizeToContents);
    table->horizontalHeader ()->setStretchLastSection (true);
    table->setHorizontalScrollMode (QAbstractItemView::ScrollPerPixel);
    layout->addWidget (table, 1);
    return table;
}

/*!
 * \brief Добавляет строку с подсветкой текущей инструкции или изменённого регистра.
 * \param table Таблица назначения.
 * \param cells Текст ячеек.
 * \param accent Признак выделения.
 */
static void
appendRow (QTableWidget* table, const QStringList& cells, bool accent = false)
{
    const auto row = table->rowCount ();
    table->insertRow (row);
    for (int i = 0; i < cells.size (); ++i)
    {
        auto* item = new QTableWidgetItem (cells.at (i));
        item->setToolTip (Qt::convertFromPlainText (cells.at (i)));
        if (accent)
        {
            item->setBackground (QColor (night ? "#163934" : "#e2f5f0"));
            item->setForeground (QColor (night ? "#51d5c1" : "#007567"));
        }
        table->setItem (row, i, item);
    }
}

CpuPane::CpuPane (DebugLink* channel, QWidget* parent): QWidget (parent), link (channel)
{
    auto* root = new QVBoxLayout (this);
    root->setContentsMargins (0, 6, 0, 0);
    auto* header = new QHBoxLayout;
    status = label ({}, "muted");
    status->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    header->addWidget (status, 1);
    reload = button (txt ("Обновить", "Refresh"), "cycle");
    header->addWidget (reload);
    connect (reload, &QPushButton::clicked, this, &CpuPane::refresh);
    root->addLayout (header);

    auto* split = new QSplitter;
    tools = split;
    split->setChildrenCollapsible (false);
    root->addWidget (split, 1);
    auto* code = column (split, txt ("Код · Thumb", "Code · Thumb"));
    auto* navigation = new QHBoxLayout;
    address = new QLineEdit;
    address->setObjectName ("mono");
    address->setPlaceholderText ("0x08000000");
    address->setMaxLength (10);
    auto* jump = button (txt ("Перейти", "Go"));
    auto* pc = button ("PC");
    navigation->addWidget (address, 1);
    navigation->addWidget (jump);
    navigation->addWidget (pc);
    code->addLayout (navigation);
    codeTable = grid (code, {txt ("Адрес", "Address"), txt ("Код", "Opcode"), txt ("Инструкция", "Instruction"), txt ("Символ", "Symbol")});
    codeStatus = label ({}, "muted");
    codeStatus->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    code->addWidget (codeStatus);
    connect (pc, &QPushButton::clicked, this, [this] { showCode (registers.value ("pc")); });
    connect (address, &QLineEdit::returnPressed, jump, &QPushButton::click);
    connect (jump, &QPushButton::clicked, this,
             [this]
             {
                 const QString text = address->text ().trimmed ();
                 if (!QRegularExpression (R"(\A(?:0[xX])?[a-fA-F0-9]{1,8}\z)").match (text).hasMatch ())
                 {
                     codeStatus->setText (txt ("Введите адрес в HEX.", "Enter a hexadecimal address."));
                     return;
                 }
                 showCode (text.toUInt (nullptr, 16));
             });
    connect (codeTable, &QTableWidget::cellDoubleClicked, this,
             [this] (int row, int)
             {
                 if (current (generation) && link->breakpoint)
                 {
                     link->breakpoint (codeTable->item (row, 0)->data (Qt::UserRole).toUInt ());
                 }
             });

    auto* regs = column (split, txt ("Регистры", "Registers"));
    auto* edit = button (txt ("Изменить…", "Edit…"), "edit");
    regs->addWidget (edit);
    registerTable = grid (regs, {txt ("Имя", "Name"), "HEX"});
    connect (edit, &QPushButton::clicked, this, [this] { editRegister (registerTable->currentRow ()); });
    connect (registerTable, &QTableWidget::cellDoubleClicked, this, &CpuPane::editRegister);
    regs->addWidget (label (txt ("Цветом — изменения", "Changes highlighted"), "muted"));

    auto* words = column (split, txt ("Стек", "Stack"));
    auto* filters = new QHBoxLayout;
    stackSource = new QComboBox;
    stackSource->addItems ({"SP", "MSP", "PSP"});
    returnsOnly = new QCheckBox (txt ("Возвраты", "Returns"));
    returnsOnly->setToolTip (
        txt ("Нечётные значения, указывающие во Flash. Возможны ложные совпадения.", "Odd values pointing into flash. False positives are possible."));
    filters->addWidget (stackSource);
    filters->addWidget (returnsOnly);
    filters->addStretch ();
    words->addLayout (filters);
    stackTable = grid (words, {txt ("Адрес", "Address"), txt ("Слово", "Word"), txt ("Возврат? · символ", "Return? · symbol")});
    stackStatus = label ({}, "muted");
    stackStatus->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    words->addWidget (stackStatus);
    connect (stackSource, &QComboBox::currentIndexChanged, this, &CpuPane::readStack);
    connect (returnsOnly, &QCheckBox::toggled, this, &CpuPane::showStack);
    connect (stackTable, &QTableWidget::cellDoubleClicked, this,
             [this] (int row, int)
             {
                 const auto candidate = stackTable->item (row, 1)->data (Qt::UserRole);
                 if (candidate.isValid ())
                 {
                     showCode (candidate.toUInt ());
                 }
             });
    split->setSizes ({410, 180, 315});

    diagnosis = new QWidget (this);
    auto* pane = new QVBoxLayout (diagnosis);
    pane->setContentsMargins (0, 6, 0, 0);
    auto* actions = new QHBoxLayout;
    actions->addWidget (label (txt ("Исключения Cortex-M", "Cortex-M exceptions"), "group"));
    actions->addStretch ();
    copy = button (txt ("Копировать отчёт", "Copy report"), "copy");
    analyze = button (txt ("Обновить", "Refresh"), "cycle");
    actions->addWidget (copy);
    actions->addWidget (analyze);
    pane->addLayout (actions);
    output = new QTextBrowser;
    output->setObjectName ("faultReport");
    output->setOpenLinks (false);
    output->document ()->setDocumentMargin (14);
    pane->addWidget (output);
    connect (copy, &QPushButton::clicked, this, [this] { QApplication::clipboard ()->setText (output->toPlainText ()); });
    connect (analyze, &QPushButton::clicked, this, &CpuPane::refresh);
    refresh ();
}

QWidget*
CpuPane::diagnosisPage ()
{
    return diagnosis;
}

bool
CpuPane::current (quint64 ticket) const
{
    return ticket == generation && link->online && link->halted;
}

QString
CpuPane::symbol (quint32 location) const
{
    return link->symbol ? link->symbol (location & ~1u) : QString ();
}

void
CpuPane::refresh ()
{
    const quint64 ticket = ++generation;
    const bool ready = current (ticket) && link->registers;
    tools->setEnabled (false);
    analyze->setEnabled (link->online && link->read);
    reload->setEnabled (ready);
    copy->setEnabled (false);
    codeTable->setRowCount (0);
    registerTable->setRowCount (0);
    stackTable->setRowCount (0);
    registers.clear ();
    stack.clear ();
    codeStatus->clear ();
    stackStatus->clear ();
    address->clear ();
    if (!link->online)
    {
        previous.clear ();
    }
    status->setText (ready          ? txt ("Чтение регистров…", "Reading registers…")
                     : link->online ? txt ("Остановите ядро для чтения регистров.", "Halt the core to inspect its registers.")
                                    : txt ("Подключитесь к контроллеру и остановите ядро.", "Connect to the target and halt the core."));
    output->setPlainText (status->text ());
    if (!ready)
    {
        if (link->online && !link->halted && link->read)
        {
            sampleFault ();
        }
        return;
    }
    link->registers (
        [this, guard = QPointer<CpuPane> (this), ticket] (const DebugLink::Registers& values, const QString& error)
        {
            if (!guard || !current (ticket))
            {
                return;
            }
            if (!error.isEmpty () || !values.contains ("pc"))
            {
                status->setText (error.isEmpty () ? txt ("Нет значения PC.", "PC unavailable.") : error);
                output->setPlainText (status->text ());
                return;
            }
            registers = values;
            tools->setEnabled (true);
            showRegisters (values);
            showCode (values.value ("pc"));
            readStack ();
            diagnose ();
        });
}

void
CpuPane::showRegisters (const DebugLink::Registers& values)
{
    QStringList names;
    for (int i = 0; i <= 12; ++i)
    {
        names << "r" + QString::number (i);
    }
    names << "sp" << "lr" << "pc" << "xpsr" << "msp" << "psp";
    for (const QString& name : names)
    {
        const quint32 number = values.value (name);
        const bool changed = previous.contains (name) && values.contains (name) && number != previous.value (name);
        appendRow (registerTable, {name.toUpper (), values.contains (name) ? hexAddress (number) : QString ("—")}, changed);
        if (values.contains (name))
        {
            auto* item = registerTable->item (registerTable->rowCount () - 1, 1);
            QString details = QString::number (number) + "  ·  " + QString::number (qint32 (number));
            if (changed)
            {
                details += txt ("\nБыло ", "\nPrevious ") + hexAddress (previous.value (name));
            }
            item->setToolTip (details);
        }
    }
    previous = values;
    registerTable->setCurrentCell (0, 0);
    QString description = "PC " + hexAddress (values.value ("pc")) + "  " + symbol (values.value ("pc"));
    if (values.contains ("lr"))
    {
        const auto lr = values.value ("lr");
        description += "    LR " + hexAddress (lr);
        if (Cortex::possibleReturn (link->target, lr))
        {
            description += "  " + symbol (lr);
        }
    }
    status->setText (description);
    status->setToolTip (Qt::convertFromPlainText (description));
}

void
CpuPane::editRegister (int row)
{
    if (row < 0 || !current (generation) || !link->setRegister)
    {
        return;
    }
    const QString name = registerTable->item (row, 0)->text ();
    const QString key = name.toLower ();
    if (!registers.contains (key))
    {
        return;
    }
    const auto ticket = generation;
    const QString old = hexAddress (registers.value (key));
    bool ok = false;
    const QString input = QInputDialog::getText (this, txt ("Изменить регистр", "Edit register"), name + " · HEX", QLineEdit::Normal, old, &ok).trimmed ();
    if (!ok || !current (ticket))
    {
        return;
    }
    const quint32 number = input.toUInt (&ok, 16);
    if (!ok || !QRegularExpression (R"(\A(?:0[xX])?[0-9a-fA-F]{1,8}\z)").match (input).hasMatch () || (key.endsWith ("sp") && (number & 3)) ||
        (key == "pc" && (number & 1)))
    {
        QMessageBox::warning (
            this, name,
            txt ("Введите 32-битное HEX-значение. PC выровнен на 2 байта, SP на 4.", "Enter a 32-bit hex value. PC must be aligned to 2 bytes, SP to 4."));
        return;
    }
    if (number == registers.value (key))
    {
        return;
    }
    const QString prompt = name + "   " + old + " → " + hexAddress (number) +
                           txt ("\nИзменение повлияет на выполнение программы. Записать регистр?", "\nThe change affects execution. Write the register?");
    if (QMessageBox::question (this, name, prompt, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes || !current (ticket))
    {
        return;
    }
    tools->setEnabled (false);
    link->setRegister (key, number,
                       [this, guard = QPointer<CpuPane> (this), ticket] (const QString& error)
                       {
                           if (guard && current (ticket))
                           {
                               if (!error.isEmpty ())
                               {
                                   QMessageBox::warning (this, txt ("Регистры", "Registers"), error);
                               }
                               refresh ();
                           }
                       });
}

void
CpuPane::showCode (quint32 start)
{
    const auto ticket = generation;
    if (!current (ticket) || !link->disassemble)
    {
        return;
    }
    const auto request = ++codeRequest;
    start &= ~1u;
    address->setText (hexAddress (start));
    codeTable->setRowCount (0);
    const int count = int (qMin<quint64> (40, Cortex::available (link->target, start) / 4));
    if (!count)
    {
        codeStatus->setText (txt ("Нет кода в границах профиля.", "Outside the profile code range."));
        return;
    }
    codeStatus->setText (txt ("Чтение кода…", "Reading code…"));
    link->disassemble (start, count,
                       [this, guard = QPointer<CpuPane> (this), ticket, request, start, count] (const QString& text, const QString& error)
                       {
                           if (!guard || !current (ticket) || request != codeRequest)
                           {
                               return;
                           }
                           if (error.isEmpty ())
                           {
                               for (const auto& inst : Cortex::instructions (text))
                               {
                                   if (inst.address < start || quint64 (inst.address) >= quint64 (start) + count * 4)
                                   {
                                       continue;
                                   }
                                   const bool pc = inst.address == (registers.value ("pc") & ~1u);
                                   appendRow (codeTable, {hexAddress (inst.address), inst.opcode, inst.text, symbol (inst.address)}, pc);
                                   codeTable->item (codeTable->rowCount () - 1, 0)->setData (Qt::UserRole, inst.address);
                               }
                           }
                           QString message = txt ("Двойной щелчок — точка останова.", "Double-click to toggle a breakpoint.");
                           if (!codeTable->rowCount ())
                           {
                               message = error.isEmpty () ? txt ("Нет инструкций в ответе OpenOCD.", "No instructions in OpenOCD response.") : error;
                           }
                           codeStatus->setText (message);
                           codeStatus->setToolTip (Qt::convertFromPlainText (codeTable->rowCount () ? message : message + "\n" + text));
                       });
}

void
CpuPane::readStack ()
{
    const auto ticket = generation;
    if (!current (ticket) || !link->read)
    {
        return;
    }
    const auto request = ++stackRequest;
    stack.clear ();
    stackTable->setRowCount (0);
    const QString source = stackSource->currentText ().toLower ();
    stackBase = registers.value (source);
    const int length = int (qMin<quint64> (256, Cortex::available (link->target, stackBase, true))) & ~3;
    if (!registers.contains (source) || !length || (stackBase & 3))
    {
        stackStatus->setText (txt ("Нет слов в границах ОЗУ.", "No words in profile RAM."));
        return;
    }
    stackStatus->setText (txt ("Чтение стека…", "Reading stack…"));
    link->read (stackBase, length, 32,
                [this, guard = QPointer<CpuPane> (this), ticket, request, length] (const QByteArray& data, const QString& error)
                {
                    if (!guard || !current (ticket) || request != stackRequest)
                    {
                        return;
                    }
                    if (!error.isEmpty () || data.size () != length)
                    {
                        stackStatus->setText (error.isEmpty () ? txt ("Неполный стек.", "Incomplete stack.") : error);
                        stackStatus->setToolTip (Qt::convertFromPlainText (stackStatus->text ()));
                        return;
                    }
                    stack = data;
                    showStack ();
                });
}

void
CpuPane::showStack ()
{
    stackTable->setRowCount (0);
    if (stack.isEmpty ())
    {
        return;
    }
    int candidates = 0;
    for (int offset = 0; offset < stack.size (); offset += 4)
    {
        const quint32 word = qFromLittleEndian<quint32> (stack.constData () + offset);
        const bool possible = Cortex::possibleReturn (link->target, word);
        if (!possible && returnsOnly->isChecked ())
        {
            continue;
        }
        const auto destination = word & ~1u;
        const auto hint = possible ? (hexAddress (destination) + "  " + symbol (destination)) : QString ();
        appendRow (stackTable, {hexAddress (stackBase + offset), hexAddress (word), hint}, possible);
        if (possible)
        {
            ++candidates;
            stackTable->item (stackTable->rowCount () - 1, 1)->setData (Qt::UserRole, destination);
        }
    }
    stackStatus->setText (txt ("Возможных возвратов", "Possible returns") + "  " + QString::number (candidates) + " / " + QString::number (stack.size () / 4));
    stackStatus->setToolTip (returnsOnly->toolTip () + txt ("\nДвойной щелчок открывает код.", "\nDouble-click to view code."));
}

void
CpuPane::sampleFault ()
{
    if (link->exception)
    {
        link->exception ({});
    }
    output->setPlainText (txt ("Чтение CPUID и ICSR…", "Reading CPUID and ICSR…"));
    link->read (0xe000ed00, 8, 32,
                [this, guard = QPointer<CpuPane> (this), ticket = generation] (const QByteArray& data, const QString& error)
                {
                    if (!guard || ticket != generation || !link->online || link->halted)
                    {
                        return;
                    }
                    if (!error.isEmpty () || data.size () != 8)
                    {
                        output->setPlainText (txt ("Не удалось прочитать CPUID и ICSR.\n", "Could not read CPUID and ICSR.\n") + error);
                        return;
                    }
                    const auto id = qFromLittleEndian<quint32> (data.constData ());
                    const auto part = (id >> 4) & 0xfff;
                    if ((id >> 24) != 0x41 || (part != 0xc23 && part != 0xc24))
                    {
                        output->setPlainText (txt ("Снимок без остановки доступен для Cortex-M3 и M4.", "Running snapshots support Cortex-M3 and M4."));
                        return;
                    }
                    const auto icsr = qFromLittleEndian<quint32> (data.constData () + 4);
                    if (link->exception)
                    {
                        link->exception (Cortex::faultName (icsr & 0x1ffu));
                    }
                    diagnose (icsr);
                });
}

void
CpuPane::diagnose (quint32 icsr)
{
    const auto ticket = generation;
    if (!link->read)
    {
        output->setPlainText (txt ("Чтение SCB недоступно.", "SCB read unavailable."));
        return;
    }
    output->setPlainText (txt ("Чтение SCB…", "Reading SCB…"));
    link->read (0xe000ed24, 24, 32,
                [this, guard = QPointer<CpuPane> (this), ticket, icsr, halted = link->halted] (const QByteArray& scb, const QString& error)
                {
                    if (!guard || ticket != generation || !link->online || halted != link->halted)
                    {
                        return;
                    }
                    if (!error.isEmpty ())
                    {
                        output->setPlainText (txt ("Не удалось прочитать SCB.\n", "Could not read SCB.\n") + error);
                        return;
                    }
                    if (!halted)
                    {
                        report (Cortex::liveFault (icsr, scb, ru));
                        return;
                    }
                    const auto initial = Cortex::analyze (link->target, registers, scb, {}, ru);
                    if (!initial.frameSize)
                    {
                        report (initial);
                        return;
                    }
                    link->read (initial.address, initial.frameSize, 32,
                                [this, guard, ticket, scb, initial] (const QByteArray& data, const QString& problem)
                                {
                                    if (!guard || !current (ticket))
                                    {
                                        return;
                                    }
                                    if (!problem.isEmpty () || data.size () != initial.frameSize)
                                    {
                                        auto partial = initial;
                                        partial.notes << txt ("Не удалось прочитать полный кадр. ", "Could not read the entire frame. ") + problem;
                                        report (partial);
                                        return;
                                    }
                                    inspect (Cortex::analyze (link->target, registers, scb, data, ru));
                                });
                });
}

void
CpuPane::inspect (const Cortex::Fault& fault)
{
    if (!fault.inspect || !link->read)
    {
        report (fault);
        return;
    }
    const auto ticket = generation;
    link->read (fault.pc, 4, 16,
                [this, guard = QPointer<CpuPane> (this), ticket, fault] (const QByteArray& bytes, const QString& error)
                {
                    if (!guard || !current (ticket))
                    {
                        return;
                    }
                    const auto instruction = error.isEmpty () ? Cortex::faultInstruction (fault.pc, bytes, ru)
                                                              : txt ("Инструкция недоступна. ", "Instruction unavailable. ") + error;
                    quint32 lr = 0;
                    for (const auto& reg : fault.saved)
                    {
                        if (reg.first == "LR")
                        {
                            lr = reg.second;
                        }
                    }
                    /* Перед адресом возврата проверяем только четыре байта в пределах Flash. */
                    const auto caller = (lr & ~1u) - 4;
                    if (lr < 5 || !Cortex::possibleReturn (link->target, lr - 4) || Cortex::available (link->target, caller) < 4)
                    {
                        report (fault, instruction);
                        return;
                    }
                    link->read (caller, 4, 16,
                                [this, guard, ticket, caller, instruction, fault] (const QByteArray& code, const QString& problem)
                                {
                                    if (!guard || !current (ticket))
                                    {
                                        return;
                                    }
                                    auto info = fault;
                                    const auto call = Cortex::directCall (caller, code, fault.pc);
                                    if (problem.isEmpty () && !call.isEmpty ())
                                    {
                                        info.notes << txt ("По сохранённому LR найден прямой вызов  ", "Direct call matching the stacked LR  ") + call + "  " +
                                                          symbol (caller);
                                    }
                                    report (info, instruction);
                                });
                });
}

void
CpuPane::report (const Cortex::Fault& fault, const QString& instruction)
{
    const QString accent = night ? "#51d5c1" : "#007567";
    const QString muted = night ? "#9db0c4" : "#607389";
    QString html = "<h2 style='margin-top:0'>" + fault.title.toHtmlEscaped () + "</h2>";
    const auto heading = [&] (const QString& caption)
    { html += "<p style='margin-top:14px;margin-bottom:4px;color:" + accent + "'><b>" + caption.toHtmlEscaped () + "</b></p>"; };
    const auto text = [&] (const QString& line) { html += "<p style='margin-top:3px;margin-bottom:3px'>" + line.toHtmlEscaped () + "</p>"; };
    const auto row = [&] (const QString& name, const QString& detail, const QString& hint = {})
    {
        html += "<tr><td style='color:" + muted + "'>" + name.toHtmlEscaped () + "</td><td><code>" + detail.toHtmlEscaped () + "</code></td><td>" +
                hint.toHtmlEscaped () + "</td></tr>";
    };
    text (link->target["id"].toString () + "   ·   " + (link->halted ? link->reason : txt ("Снимок без остановки ядра", "Snapshot without halting")));
    if (!fault.causes.isEmpty ())
    {
        heading (txt ("Возможные причины", "Possible causes"));
        for (const auto& cause : fault.causes)
        {
            text (cause);
        }
    }
    heading (link->halted ? txt ("Кадр исключения и достоверность", "Exception frame and confidence") : txt ("О снимке", "About this snapshot"));
    for (const auto& note : fault.notes)
    {
        text (note);
    }
    if (!instruction.isEmpty ())
    {
        heading (txt ("Инструкция по сохранённому PC", "Instruction at stacked PC"));
        html += "<code>" + instruction.toHtmlEscaped ().replace (' ', "&nbsp;") + "</code>";
    }
    if (!fault.saved.isEmpty ())
    {
        heading (txt ("До исключения", "Before the exception"));
        html += "<table cellspacing='3' cellpadding='1'>";
        for (const auto& item : fault.saved)
        {
            const auto& name = item.first;
            QString hint;
            if (name == "PC" || (name == "LR" && Cortex::possibleReturn (link->target, item.second)))
            {
                hint = symbol (item.second);
            }
            else if (name == "SP")
            {
                hint = txt ("расчёт с учётом выравнивания", "computed with alignment padding");
            }
            row (name, hexAddress (item.second), hint);
        }
        html += "</table>";
    }
    if (!registers.isEmpty ())
    {
        heading (txt ("Текущее состояние", "Current state"));
        html += "<table cellspacing='3' cellpadding='1'>";
        for (const QString& name : {"pc", "lr", "xpsr", "sp", "msp", "psp"})
        {
            if (registers.contains (name))
            {
                row (name.toUpper (), hexAddress (registers.value (name)), name == "pc" ? symbol (registers.value (name)) : QString ());
            }
        }
        html += "</table>";
    }
    if (!fault.status.isEmpty ())
    {
        heading (txt ("Регистры SCB", "SCB registers"));
        html += "<table cellspacing='3' cellpadding='1'>";
        int index = 0;
        for (const auto& item : fault.status)
        {
            row (item.first, item.second, hexAddress (0xe000ed24u + index * 4));
            ++index;
        }
        html += "</table>";
    }
    output->setHtml (html);
    copy->setEnabled (true);
}
