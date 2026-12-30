/*!
 * \file window.cpp
 * \brief Построение панелей проекта, вкладок и журнала.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "window.h"
#include "debugpane.h"
#include "core.h"
#include "guide.h"
#include "memorypane.h"
#include "settings.h"

#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QMenu>
#include <QMimeData>
#include <QMessageBox>
#include <QScrollArea>
#include <QShortcut>
#include <QSplitter>
#include <QScrollBar>
#include <QSaveFile>
#include <QDateTime>
#include <QStandardItemModel>

using namespace UiKit;

LoaderWindow::LoaderWindow (const QString& file, bool testing)
    : testMode (testing), preferences (QCoreApplication::applicationDirPath () + "/firmware-loader.ini", QSettings::IniFormat)
{
    ru = testing || preferences.value ("ru", true).toBool ();
    night = !testing && preferences.value ("night", false).toBool ();
    applyTheme ();
    profiles = catalog ();
    setAcceptDrops (true);
    resize (1170, 815);
    setMinimumSize (925, 650);
    createUi ();
    restore ({});
    updateProbes ();
    if (!file.isEmpty ())
    {
        openProject (file);
    }
    record (txt ("Профили загружены", "Profiles loaded") + "   ·   " + QString::number (profiles["targets"].toArray ().size ()) + txt (" МК", " targets"));
    connect (&usbTimer, &QTimer::timeout, this, &LoaderWindow::updateProbes);
    connect (&productionTimer, &QTimer::timeout, this, &LoaderWindow::pollBatch);
    if (!testing)
    {
        usbTimer.start (2200);
        restoreGeometry (preferences.value ("geometry").toByteArray ());
    }
}

void
LoaderWindow::createUi ()
{
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout (body);
    layout->setContentsMargins (0, 0, 0, 0);
    layout->setSpacing (0);
    actions = toolbar ();
    layout->addWidget (actions);
    layout->addWidget (rule ());
    auto* columns = new QSplitter (Qt::Horizontal);
    columns->setChildrenCollapsible (false);
    columns->setHandleWidth (1);
    navigation = sidebar ();
    columns->addWidget (navigation);
    auto* sections = new QSplitter (Qt::Vertical);
    sections->setChildrenCollapsible (false);
    sections->setHandleWidth (1);
    auto* scroll = new QScrollArea;
    scroll->setFrameShape (QFrame::NoFrame);
    scroll->setWidgetResizable (true);
    scroll->setWidget (workspace ());
    scroll->setMinimumHeight (340);
    sections->addWidget (scroll);
    sections->addWidget (journal ());
    sections->setStretchFactor (0, 1);
    sections->setStretchFactor (1, 0);
    sections->setSizes ({570, 152});
    columns->addWidget (sections);
    columns->setStretchFactor (0, 0);
    columns->setStretchFactor (1, 1);
    columns->setSizes ({252, 915});
    layout->addWidget (columns, 1);
    setCentralWidget (body);
}

QWidget*
LoaderWindow::toolbar ()
{
    auto* row = new QWidget;
    auto* layout = new QHBoxLayout (row);
    layout->setContentsMargins (17, 10, 14, 10);
    layout->setSpacing (7);
    auto* brand = label ({});
    brand->setPixmap (qApp->windowIcon ().pixmap (34, 34));
    layout->addWidget (brand);
    layout->addWidget (label ("Firmware Loader", "brand"));
    layout->addWidget (label (FW_VERSION, "muted"));
    layout->addSpacing (28);
    auto* open = button (txt ("Открыть", "Open"), "open", "flat");
    auto* save = button (txt ("Сохранить", "Save"), "save", "flat");
    auto* menu = button ({}, "more", "tool");
    menu->setToolTip (txt ("Действия проекта", "Project actions"));
    layout->addWidget (open);
    layout->addWidget (save);
    layout->addWidget (menu);
    layout->addStretch ();
    auto* language = button (ru ? "EN" : "RU", {}, "flat");
    auto* theme = button ({}, night ? "sun" : "moon", "tool");
    theme->setToolTip (txt ("Сменить тему", "Switch theme"));
    auto* help = button ({}, "help", "tool");
    help->setProperty ("duringDebug", true);
    save->setProperty ("duringDebug", true);
    help->setToolTip (txt ("Справка и драйверы", "Help and drivers"));
    auto* config = button (txt ("Настройки", "Settings"), "settings", "flat");
    for (auto* control : {language, theme, help, config})
    {
        layout->addWidget (control);
    }
    open->setShortcut (QKeySequence::Open);
    save->setShortcut (QKeySequence::Save);
    help->setShortcut (QKeySequence::HelpContents);
    connect (open, &QPushButton::clicked, this, [this] { openProject (); });
    connect (save, &QPushButton::clicked, this, [this] { saveProject (); });
    connect (menu, &QPushButton::clicked, this,
             [this, menu]
             {
                 QMenu options (this);
                 options.addAction (txt ("Новый проект", "New project"), this,
                                    [this]
                                    {
                                        if (leave ())
                                        {
                                            projectPath.clear ();
                                            restore ({});
                                        }
                                    });
                 options.addAction (txt ("Сохранить как…", "Save as…"), this, [this] { saveProject (true); });
                 options.exec (menu->mapToGlobal (menu->rect ().bottomLeft ()));
             });
    connect (theme, &QPushButton::clicked, this,
             [this]
             {
                 if (!memory->canDiscard ())
                 {
                     return;
                 }
                 night = !night;
                 refreshUi ();
             });
    connect (language, &QPushButton::clicked, this,
             [this]
             {
                 if (!memory->canDiscard ())
                 {
                     return;
                 }
                 ru = !ru;
                 refreshUi ();
             });
    connect (help, &QPushButton::clicked, this, [this] { showGuide (this, ru); });
    connect (config, &QPushButton::clicked, this,
             [this]
             {
                 if (memory->canDiscard () && editSettings (this, ru))
                 {
                     profiles = catalog ();
                     refreshUi ();
                 }
             });
    return row;
}

QWidget*
LoaderWindow::sidebar ()
{
    auto* box = new QWidget;
    box->setObjectName ("sidebar");
    box->setMinimumWidth (218);
    auto* layout = new QVBoxLayout (box);
    layout->setContentsMargins (12, 14, 12, 16);
    layout->setSpacing (9);
    auto* head = new QHBoxLayout;
    head->addSpacing (6);
    head->addWidget (label (txt ("ПРОЕКТ", "PROJECT"), "overline"));
    head->addStretch ();
    auto* add = button ({}, "add", "tool");
    auto* folder = button ({}, "folder", "tool");
    add->setToolTip (txt ("Добавить устройство", "Add device"));
    folder->setToolTip (txt ("Создать модуль", "New module"));
    head->addWidget (folder);
    head->addWidget (add);
    layout->addLayout (head);
    projectName = label ({}, "group");
    projectName->setMargin (6);
    projectName->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget (projectName);
    tree = new QTreeWidget;
    tree->setObjectName ("devices");
    tree->setHeaderHidden (true);
    tree->setIndentation (14);
    tree->setIconSize (QSize (19, 19));
    tree->setContextMenuPolicy (Qt::CustomContextMenu);
    tree->setEditTriggers (QAbstractItemView::NoEditTriggers);
    layout->addWidget (tree, 1);
    auto* rename = button (txt ("Переименовать", "Rename"), "edit", "flat");
    auto* remove = button ({}, "clear", "tool");
    remove->setToolTip (txt ("Удалить", "Remove"));
    auto* tools = new QHBoxLayout;
    tools->addWidget (rename);
    tools->addStretch ();
    tools->addWidget (remove);
    layout->addLayout (tools);
    layout->addWidget (rule ());
    usbCount = label ({}, "overline");
    usbCount->setMargin (6);
    layout->addWidget (usbCount);
    ports = new QListWidget;
    ports->setObjectName ("ports");
    ports->setMinimumHeight (76);
    ports->setMaximumHeight (133);
    ports->setToolTip (txt ("Двойной щелчок привязывает адаптер к устройству", "Double-click to assign a probe"));
    layout->addWidget (ports);
    connect (add, &QPushButton::clicked, this, [this] { manage ("add"); });
    connect (folder, &QPushButton::clicked, this, [this] { manage ("folder"); });
    connect (rename, &QPushButton::clicked, this, [this] { manage ("rename"); });
    connect (remove, &QPushButton::clicked, this, [this] { manage ("remove"); });
    connect (tree, &QTreeWidget::itemDoubleClicked, this,
             [this] (QTreeWidgetItem* item)
             {
                 if (item->parent ())
                 {
                     manage ("rename");
                 }
             });
    connect (tree, &QTreeWidget::currentItemChanged, this,
             [this] (QTreeWidgetItem* item)
             {
                 if (item != active)
                 {
                     selectDevice ();
                 }
             });
    connect (tree, &QTreeWidget::customContextMenuRequested, this,
             [this] (const QPoint& pos)
             {
                 auto* item = tree->itemAt (pos);
                 if (!item)
                 {
                     return;
                 }
                 tree->setCurrentItem (item);
                 if (tree->currentItem () != item)
                 {
                     return;
                 }
                 QMenu list (this);
                 list.addAction (txt ("Добавить устройство", "Add device"), this, [this] { manage ("add"); });
                 list.addAction (txt ("Переименовать", "Rename"), this, [this] { manage ("rename"); });
                 if (item->parent ())
                 {
                     list.addAction (txt ("Дублировать", "Duplicate"), this, [this] { manage ("copy"); });
                     auto* move = list.addMenu (txt ("Перенести в модуль", "Move to module"));
                     for (int i = 0; i < tree->topLevelItemCount (); ++i)
                     {
                         auto* group = tree->topLevelItem (i);
                         if (group != item->parent ())
                         {
                             move->addAction (group->text (0), this, [this, i] { manage ("move" + QString::number (i)); });
                         }
                     }
                 }
                 list.addAction (txt ("Удалить", "Remove"), this, [this] { manage ("remove"); });
                 list.exec (tree->viewport ()->mapToGlobal (pos));
             });
    connect (ports, &QListWidget::itemDoubleClicked, this,
             [this] (QListWidgetItem* item)
             {
                 if (!active || !controls->isEnabled ())
                 {
                     return;
                 }
                 const auto device = item->data (Qt::UserRole).toJsonObject ();
                 for (int index = 0; index < probe->count (); ++index)
                 {
                     if (probe->itemData (index).toJsonObject () == device)
                     {
                         probe->setCurrentIndex (index);
                         return;
                     }
                 }
                 record (txt ("Адаптер не подходит к выбранному МК.", "The probe is incompatible with this target."));
             });
    return box;
}

QWidget*
LoaderWindow::workspace ()
{
    auto* box = new QWidget;
    box->setObjectName ("surface");
    box->setMinimumWidth (748);
    auto* layout = new QVBoxLayout (box);
    layout->setContentsMargins (24, 17, 24, 17);
    layout->setSpacing (12);
    auto* header = new QHBoxLayout;
    title = label ({}, "title");
    title->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    status = label ({}, "muted");
    status->setSizePolicy (QSizePolicy::Maximum, QSizePolicy::Preferred);
    status->setMaximumWidth (360);
    scan = button (txt ("Сканировать", "Scan"), "scan");
    focusDebug = button (txt ("Развернуть", "Expand"), "expand", "flat");
    focusDebug->setObjectName ("debugFocus");
    focusDebug->setCheckable (true);
    focusDebug->hide ();
    header->addWidget (title, 1);
    header->addWidget (status);
    header->addSpacing (10);
    header->addWidget (scan);
    header->addWidget (focusDebug);
    layout->addLayout (header);
    controls = new QWidget;
    auto* form = new QGridLayout (controls);
    form->setContentsMargins (0, 0, 0, 0);
    form->setHorizontalSpacing (14);
    form->setVerticalSpacing (9);
    target = new QComboBox;
    target->setObjectName ("target");
    for (const auto& entry : profiles["targets"].toArray ())
    {
        target->addItem (entry.toObject ()["name"].toString (), entry.toObject ()["id"].toString ());
    }
    probe = new QComboBox;
    probe->setObjectName ("probe");
    bus = new QComboBox;
    speed = new QSpinBox;
    speed->setRange (1, 50000);
    speed->setSuffix (txt (" кГц", " kHz"));
    engine = new QComboBox;
    engine->addItem (txt ("Автовыбор", "Automatic"), "auto");
    for (const auto& item : profiles["engines"].toArray ())
    {
        const auto row = item.toObject ();
        const bool present = row["available"].toBool ();
        engine->addItem (row["name"].toString () + (present ? QString () : txt (" · отсутствует", " · missing")), row["id"].toString ());
        engine->setItemData (engine->count () - 1, row["exe"].toString (), Qt::ToolTipRole);
    }
    for (auto* combo : {target, probe, engine})
    {
        combo->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength (10);
    }
    form->addWidget (field (txt ("Микроконтроллер", "Microcontroller"), target), 0, 0);
    form->addWidget (field (txt ("Программатор", "Programmer"), probe), 0, 1, 1, 2);
    form->addWidget (field ("OpenOCD", engine), 1, 0);
    form->addWidget (field (txt ("Интерфейс", "Interface"), bus), 1, 1);
    form->addWidget (field (txt ("Частота", "Clock"), speed), 1, 2);
    form->setColumnStretch (0, 5);
    form->setColumnStretch (1, 3);
    form->setColumnStretch (2, 3);
    available = new QSpinBox;
    available->setSuffix (txt (" стр. eNVM по 128 Б", " eNVM pages × 128 B"));
    available->setSpecialValueText (txt ("Укажите доступные страницы eNVM из Libero", "Set available eNVM pages from Libero"));
    auto* limits = new QHBoxLayout;
    limits->addWidget (available, 2);
    fpPort = new QLineEdit;
    fpPort->setPlaceholderText (txt ("Порт FlashPro · авто", "FlashPro port · auto"));
    fpPort->setToolTip (txt ("Имя порта из FlashPro Express", "Port name from FlashPro Express"));
    limits->addWidget (fpPort, 1);
    form->addLayout (limits, 2, 0, 1, 3);
    fpPort->hide ();
    available->hide ();
    layout->addWidget (controls);
    tabs = new QTabWidget;
    tabs->setObjectName ("modes");
    tabs->addTab (simplePage (), glyph ("run"), txt ("Прошивка", "Firmware"));
    memory = new MemoryPane;
    memory->launch = [this] (QJsonObject job) { start (job); };
    tabs->addTab (memory, glyph ("ram"), txt ("Память · расширенный режим", "Memory · advanced"));
    auto* debugPage = new QWidget;
    debugLayout = new QVBoxLayout (debugPage);
    debugLayout->setContentsMargins (0, 0, 0, 0);
    tabs->addTab (debugPage, glyph ("link"), txt ("Отладка", "Debug"));
    connect (tabs, &QTabWidget::currentChanged, this, [this] { debugView (); });
    connect (focusDebug, &QPushButton::toggled, this, [this] { debugView (); });
    layout->addWidget (tabs, 1);
    connect (scan, &QPushButton::clicked, this,
             [this]
             {
                 const auto adapter = byId (profiles["probes"].toArray (), current ()["probe"].toString ());
                 if (bus->currentData () != "jtag" || adapter["flashPro"].toBool ())
                 {
                     start ({{"action", "scan"}});
                     return;
                 }
                 QMenu options (this);
                 options.addAction (txt ("Проверить МК по профилю", "Scan with target profile"), this, [this] { start ({{"action", "scan"}}); });
                 options.addAction (txt ("Найти узлы JTAG без профиля МК", "Find JTAG TAPs without a target profile"), this,
                                    [this] { start ({{"action", "scan"}, {"target", ""}}); });
                 options.exec (scan->mapToGlobal (scan->rect ().bottomLeft ()));
             });
    connect (probe, &QComboBox::currentIndexChanged, this,
             [this]
             {
                 if (!loading)
                 {
                     if (!memory->canDiscard ())
                     {
                         fillProbes (current ());
                         return;
                     }
                     memory->configure (byId (profiles["targets"].toArray (), current ()["target"].toString ()));
                     fillTransports (bus->currentData ().toString ());
                     updateDevice ();
                 }
             });
    connect (target, &QComboBox::currentIndexChanged, this,
             [this]
             {
                 if (loading || !active)
                 {
                     return;
                 }
                 auto item = current ();
                 if (!memory->canDiscard ())
                 {
                     const QSignalBlocker guard (target);
                     target->setCurrentIndex (target->findData (item["target"].toString ()));
                     return;
                 }
                 const auto profile = byId (profiles["targets"].toArray (), target->currentData ().toString ());
                 item["target"] = target->currentData ().toString ();
                 item.remove ("debug");
                 item["address"] = profile["base"];
                 item.remove ("writableSize");
                 const auto allowed = profile["probes"].toArray ();
                 if (!allowed.contains (item["probe"]))
                 {
                     item.remove ("serial");
                     item.remove ("path");
                     item.remove ("flashProPort");
                     item["probe"] = allowed.at (0);
                 }
                 const auto transports = byId (profiles["probes"].toArray (), item["probe"].toString ())["transports"].toArray ();
                 if (profile["microsemi"].toBool () || !transports.contains (item["transport"]))
                 {
                     item["transport"] = profile["microsemi"].toBool () ? QJsonValue ("jtag") : transports.at (0);
                 }
                 active->setData (0, Qt::UserRole, item);
                 dirty = true;
                 states.remove (item["id"].toString ());
                 selectDevice ();
             });
    connect (bus, &QComboBox::currentIndexChanged, this, &LoaderWindow::updateDevice);
    connect (speed, &QSpinBox::valueChanged, this, &LoaderWindow::updateDevice);
    connect (available, &QSpinBox::valueChanged, this, &LoaderWindow::updateDevice);
    connect (fpPort, &QLineEdit::textChanged, this, &LoaderWindow::updateDevice);
    connect (engine, &QComboBox::currentIndexChanged, this, &LoaderWindow::updateDevice);
    connect (address, &QLineEdit::textChanged, this, &LoaderWindow::updateDevice);
    return box;
}

QWidget*
LoaderWindow::simplePage ()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout (page);
    layout->setContentsMargins (0, 15, 0, 0);
    layout->setSpacing (13);
    auto* drop = new QFrame;
    drop->setObjectName ("drop");
    auto* file = new QHBoxLayout (drop);
    file->setContentsMargins (18, 14, 16, 14);
    file->setSpacing (14);
    auto* icon = label ({});
    icon->setPixmap (glyph ("file", night ? "#55d7c6" : "#007c71").pixmap (30, 30));
    file->addWidget (icon);
    auto* details = new QVBoxLayout;
    details->setSpacing (3);
    fileLabel = label ({}, "group");
    fileInfo = label ({}, "muted");
    for (auto* part : {fileLabel, fileInfo})
    {
        part->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
        details->addWidget (part);
    }
    file->addLayout (details, 1);
    auto* browse = button (txt ("Выбрать файл…", "Browse…"), "open");
    file->addWidget (browse);
    layout->addWidget (drop);
    auto* data = new QHBoxLayout;
    address = new QLineEdit;
    address->setObjectName ("mono");
    data->setSpacing (20);
    data->addWidget (field (txt ("Адрес записи BIN", "BIN start address"), address), 2);
    sizeInfo = label ({}, "mono");
    data->addWidget (field (txt ("Область Flash", "Flash range"), sizeInfo), 3);
    data->addWidget (field (txt ("После записи", "After writing"), label (txt ("Проверка и сброс", "Verify and reset"), "group")), 2);
    layout->addLayout (data);
    layout->addStretch ();
    layout->addWidget (rule ());
    auto* buttons = new QHBoxLayout;
    auto* check = button (txt ("Проверить связь", "Check connection"), "link");
    auto* test = button (txt ("Пробный запуск", "Dry run"), "play");
    test->setToolTip (txt ("Проверка файла и команд без связи с платой", "Validate file and commands offline"));
    flash = button (txt ("Прошить", "Flash"), "run", "primary");
    flash->setObjectName ("primary");
    series = button (txt ("Серия…", "Production…"), "cycle");
    buttons->addWidget (check);
    buttons->addWidget (test);
    buttons->addStretch ();
    buttons->addWidget (series);
    buttons->addWidget (flash);
    layout->addLayout (buttons);
    connect (browse, &QPushButton::clicked, this,
             [this]
             {
                 const auto path = QFileDialog::getOpenFileName (this, txt ("Образ прошивки", "Firmware image"), current ()["file"].toString (),
                                                                 "BIN / Intel HEX (*.bin *.hex)");
                 if (!path.isEmpty ())
                 {
                     updateFile (path);
                 }
             });
    connect (test, &QPushButton::clicked, this, [this] { start ({{"action", "flash"}, {"dryRun", true}}); });
    connect (check, &QPushButton::clicked, this, [this] { start ({{"action", "check"}}); });
    connect (flash, &QPushButton::clicked, this, [this] { start ({{"action", "flash"}}); });
    connect (series, &QPushButton::clicked, this, &LoaderWindow::toggleBatch);
    return page;
}

QWidget*
LoaderWindow::journal ()
{
    auto* box = new QWidget;
    auto* layout = new QVBoxLayout (box);
    layout->setContentsMargins (0, 0, 0, 8);
    layout->setSpacing (3);
    progress = new QProgressBar;
    progress->setRange (0, 1);
    progress->setValue (0);
    progress->setTextVisible (false);
    layout->addWidget (progress);
    auto* tools = new QHBoxLayout;
    tools->setContentsMargins (20, 0, 16, 0);
    auto* symbol = label ({});
    symbol->setPixmap (glyph ("log").pixmap (18, 18));
    tools->addWidget (symbol);
    tools->addWidget (label (txt ("Журнал операций", "Activity log"), "group"));
    tools->addStretch ();
    cancel = button (txt ("Остановить", "Stop"), "stop", "danger");
    cancel->hide ();
    detailed = button (txt ("Подробно", "Verbose"), {}, "flat");
    detailed->setCheckable (true);
    auto* save = button ({}, "save", "tool");
    auto* wipe = button ({}, "clear", "tool");
    save->setToolTip (txt ("Сохранить журнал", "Save log"));
    wipe->setToolTip (txt ("Очистить журнал", "Clear log"));
    for (auto* item : {cancel, detailed, save, wipe})
    {
        tools->addWidget (item);
    }
    layout->addLayout (tools);
    auto* inset = new QHBoxLayout;
    inset->setContentsMargins (17, 0, 10, 0);
    logView = new QPlainTextEdit;
    logView->setObjectName ("log");
    logView->setReadOnly (true);
    logView->setMaximumBlockCount (3000);
    logView->setMinimumHeight (45);
    logView->setPlainText (summary.join ('\n'));
    inset->addWidget (logView);
    layout->addLayout (inset);
    connect (wipe, &QPushButton::clicked, this,
             [this]
             {
                 history.clear ();
                 summary.clear ();
                 logView->clear ();
             });
    connect (detailed, &QPushButton::toggled, this,
             [this] (bool on)
             {
                 logView->setPlainText ((on ? history : summary).join ('\n'));
                 logView->verticalScrollBar ()->setValue (logView->verticalScrollBar ()->maximum ());
             });
    connect (cancel, &QPushButton::clicked, this,
             [this]
             {
                 productionTimer.stop ();
                 batch = {};
                 if (tasks.isEmpty ())
                 {
                     tree->setEnabled (true);
                 }
                 for (const auto& flag : std::as_const (tasks))
                 {
                     flag->store (true);
                 }
                 record (txt ("Запрошена остановка всех операций.", "Stop requested for all operations."));
                 syncState ();
             });
    connect (save, &QPushButton::clicked, this,
             [this]
             {
                 const auto name = QFileDialog::getSaveFileName (this, txt ("Журнал", "Log"), "firmware-loader.log", "Log (*.log)");
                 if (name.isEmpty ())
                 {
                     return;
                 }
                 QSaveFile out (name);
                 const auto data = history.join ('\n').toUtf8 ();
                 if (!out.open (QIODevice::WriteOnly) || out.write (data) != data.size () || !out.commit ())
                 {
                     QMessageBox::warning (this, "Firmware Loader", out.errorString ());
                 }
             });
    return box;
}

void
LoaderWindow::record (const QString& message, bool detail)
{
    const QString text = QTime::currentTime ().toString ("HH:mm:ss") + "   " + message;
    history.append (text);
    if (history.size () > 3000)
    {
        history.removeFirst ();
    }
    if (!detail)
    {
        summary.append (text);
        if (summary.size () > 3000)
        {
            summary.removeFirst ();
        }
    }
    if (!detail || detailed->isChecked ())
    {
        logView->appendPlainText (text);
    }
}

void
LoaderWindow::refreshUi ()
{
    const auto project = snapshot ();
    const QString id = current ()["id"].toString ();
    const bool modified = dirty;
    const int mode = tabs->currentIndex ();
    debug = nullptr;
    active = nullptr;
    auto* previous = takeCentralWidget ();
    previous->hide ();
    previous->deleteLater ();
    applyTheme ();
    createUi ();
    restore (project, id);
    dirty = modified;
    tabs->setCurrentIndex (mode);
    updateProbes ();
    syncState ();
}

void
LoaderWindow::closeEvent (QCloseEvent* event)
{
    if (debugging ())
    {
        event->ignore ();
        record (txt ("Отключите отладчик перед выходом.", "Detach the debugger before exiting."));
        return;
    }
    if (!tasks.isEmpty () || !batch.isEmpty ())
    {
        event->ignore ();
        record (txt ("Дождитесь завершения или остановите операции перед выходом.", "Wait for completion or stop the running operations first."));
        return;
    }
    if (!testMode && !leave ())
    {
        event->ignore ();
        return;
    }
    if (!testMode)
    {
        preferences.setValue ("geometry", saveGeometry ());
        preferences.setValue ("ru", ru);
        preferences.setValue ("night", night);
    }
    event->accept ();
}

void
LoaderWindow::dragEnterEvent (QDragEnterEvent* event)
{
    if (active && tabs->isEnabled () && event->mimeData ()->urls ().size () == 1)
    {
        const auto file = event->mimeData ()->urls ().first ().toLocalFile ();
        const auto suffix = QFileInfo (file).suffix ().toLower ();
        if ((!debugging () && QStringList {"bin", "hex"}.contains (suffix)) || (tabs->isTabEnabled (2) && QStringList {"elf", "axf", "out"}.contains (suffix)))
        {
            event->acceptProposedAction ();
        }
    }
}
void
LoaderWindow::dropEvent (QDropEvent* event)
{
    if (active && tabs->isEnabled () && event->mimeData ()->urls ().size () == 1)
    {
        const auto file = event->mimeData ()->urls ().first ().toLocalFile ();
        const auto suffix = QFileInfo (file).suffix ().toLower ();
        if (tabs->isTabEnabled (2) && QStringList {"elf", "axf", "out"}.contains (suffix))
        {
            tabs->setCurrentIndex (2);
            debug->openElf (file);
        }
        else if (!debugging () && QStringList {"bin", "hex"}.contains (suffix))
        {
            tabs->setCurrentIndex (0);
            updateFile (file);
        }
        else
        {
            return;
        }
        event->acceptProposedAction ();
    }
}
