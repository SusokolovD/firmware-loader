/*!
 * \file elfpane.cpp
 * \brief Поиск символов и сравнение загружаемых сегментов ELF с физической Flash.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "elfpane.h"
#include "desk.h"
#include <QAbstractTableModel>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QMessageBox>
#include <QPointer>
#include <QTableView>
#include <QTextDocument>
#include <QTimer>
#include <algorithm>

using namespace UiKit;

/*!
 * \class SymbolModel
 * \brief Фильтрует индексы вместо создания виджета для каждого символа.
 */
class SymbolModel final: public QAbstractTableModel
{
public:
    /*!
     * \brief Хранит представление символов загруженного файла.
     * \param source Образ, принадлежащий панели.
     * \param parent Владелец модели.
     */
    SymbolModel (const ElfImage& source, QObject* parent): QAbstractTableModel (parent), image (source) {}

    /*!
     * \brief Перестраивает индекс для введённого фильтра.
     * \param text Фрагмент имени или шестнадцатеричного адреса.
     * \param kind Все символы, функции или данные.
     */
    void select (QString text, int kind)
    {
        beginResetModel ();
        rows.clear ();
        text = text.trimmed ();
        const bool address = text.startsWith ("0x", Qt::CaseInsensitive);
        for (int i = 0; i < image.symbols.size (); ++i)
        {
            const auto& item = image.symbols.at (i);
            if (kind && kind != (item.function ? 1 : 2))
            {
                continue;
            }
            if (text.isEmpty () || item.name.contains (text, Qt::CaseInsensitive) ||
                (address && hexAddress (item.address).contains (text, Qt::CaseInsensitive)))
            {
                rows.append (i);
            }
        }
        endResetModel ();
    }

    /*!
     * \brief Находит символ по отображаемому номеру.
     * \param row Строка результата.
     * \return Символ из исходной таблицы.
     */
    const ElfSymbol& entry (int row) const
    {
        return image.symbols.at (rows.at (row));
    }

    /*!
     * \brief Получает размер отфильтрованного списка.
     * \param parent Родительская строка.
     * \return Число записей.
     */
    int rowCount (const QModelIndex& parent = {}) const override
    {
        return parent.isValid () ? 0 : int (rows.size ());
    }

    /*!
     * \brief Определяет ширину таблицы.
     * \param parent Родительская строка.
     * \return Число столбцов.
     */
    int columnCount (const QModelIndex& parent = {}) const override
    {
        return parent.isValid () ? 0 : 4;
    }

    /*!
     * \brief Формирует заголовки таблицы.
     * \param section Номер столбца.
     * \param orientation Сторона таблицы.
     * \param role Роль значения.
     * \return Текст заголовка.
     */
    QVariant headerData (int section, Qt::Orientation orientation, int role) const override
    {
        const QStringList names {txt ("Имя", "Name"), txt ("Адрес", "Address"), txt ("Байт", "Bytes"), txt ("Тип", "Kind")};
        return role == Qt::DisplayRole && orientation == Qt::Horizontal ? QVariant (names.value (section)) : QVariant ();
    }

    /*!
     * \brief Показывает адрес исполнения или размещения данных.
     * \param index Ячейка таблицы.
     * \param role Назначение текста.
     * \return Форматированное значение.
     */
    QVariant data (const QModelIndex& index, int role) const override
    {
        if (!index.isValid () || index.row () >= rowCount () || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
        {
            return {};
        }
        const auto& item = entry (index.row ());
        switch (index.column ())
        {
            case 0:
                return role == Qt::ToolTipRole ? Qt::convertFromPlainText (item.name) : item.name;
            case 1:
                return hexAddress (item.address);
            case 2:
                return item.size ? QString::number (item.size) : QString ("—");
            default:
                return item.function ? txt ("Функция", "Function") : txt ("Переменная", "Variable");
        }
    }

private:
    const ElfImage& image; /*!< Снимок файла. */
    QList<int> rows; /*!< Позиции отображаемых записей. */
};

ElfPane::ElfPane (DebugLink* channel, QWidget* parent): QWidget (parent), link (channel)
{
    auto* layout = new QVBoxLayout (this);
    layout->setContentsMargins (0, 10, 0, 0);
    auto* row = new QHBoxLayout;
    browse = button (txt ("Открыть ELF", "Open ELF"), "open");
    remove = button ({}, "close", "tool");
    remove->setToolTip (txt ("Отвязать файл от устройства", "Unlink file from device"));
    name = label ({}, "group");
    name->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Preferred);
    verify = button (txt ("Сверить с платой", "Compare with board"), "compare");
    verify->setObjectName ("elfVerify");
    verify->setToolTip (txt ("Только чтение сегментов Flash, без записи", "Read flash segments only. No writes."));
    row->addWidget (browse);
    row->addWidget (name, 1);
    row->addWidget (remove);
    row->addWidget (verify);
    layout->addLayout (row);
    details = label ({}, "muted");
    details->setWordWrap (true);
    layout->addWidget (details);
    auto* filters = new QHBoxLayout;
    auto* search = new QLineEdit;
    search->setPlaceholderText (txt ("Имя функции, переменной или адрес 0x…", "Function, variable or 0x address…"));
    auto* kind = new QComboBox;
    kind->addItems ({txt ("Все символы", "All symbols"), txt ("Функции", "Functions"), txt ("Переменные", "Variables")});
    filters->addWidget (search, 1);
    filters->addWidget (kind);
    layout->addLayout (filters);
    table = new QTableView;
    table->setObjectName ("elfSymbols");
    model = new SymbolModel (image, table);
    table->setModel (model);
    table->verticalHeader ()->hide ();
    table->verticalHeader ()->setDefaultSectionSize (25);
    table->setSelectionBehavior (QAbstractItemView::SelectRows);
    table->setSelectionMode (QAbstractItemView::SingleSelection);
    table->setShowGrid (false);
    table->setAlternatingRowColors (true);
    table->horizontalHeader ()->setSectionResizeMode (0, QHeaderView::Stretch);
    table->setColumnWidth (1, 155);
    table->setColumnWidth (2, 95);
    table->setColumnWidth (3, 140);
    layout->addWidget (table, 1);
    result = label ({}, "group");
    result->setObjectName ("elfResult");
    result->setWordWrap (true);
    layout->addWidget (result);
    auto* debounce = new QTimer (this);
    debounce->setSingleShot (true);
    connect (search, &QLineEdit::textChanged, this, [debounce] { debounce->start (150); });
    connect (kind, &QComboBox::currentIndexChanged, this, [debounce] { debounce->start (0); });
    connect (debounce, &QTimer::timeout, this, [this, search, kind] { model->select (search->text (), kind->currentIndex ()); });
    connect (browse, &QPushButton::clicked, this,
             [this, search, kind]
             {
                 const auto file = QFileDialog::getOpenFileName (this, browse->text (), settings.value ("path").toString (), "ARM ELF (*.elf *.axf *.out)");
                 if (!file.isEmpty () && open (file))
                 {
                     search->clear ();
                     kind->setCurrentIndex (0);
                 }
             });
    connect (remove, &QPushButton::clicked, this,
             [this]
             {
                 load ({});
                 link->changed ();
             });
    connect (table, &QTableView::doubleClicked, this,
             [this] (const QModelIndex& index)
             {
                 if (!mismatch && index.isValid () && navigate)
                 {
                     const auto& item = model->entry (index.row ());
                     if (item.function && !link->halted)
                     {
                         result->setText (txt ("Для перехода к инструкции остановите ядро.", "Halt the core to view instructions."));
                         return;
                     }
                     navigate (item);
                 }
             });
    connect (verify, &QPushButton::clicked, this,
             [this]
             {
                 if (checking)
                 {
                     finish (txt ("Сверка отменена", "Comparison cancelled"), mismatch ? "!" : "?");
                     return;
                 }
                 checking = true;
                 badge (mismatch ? "!" : "…");
                 ++generation;
                 segment = 0;
                 offset = 0;
                 checked = 0;
                 refresh ();
                 next ();
             });
}

QString
ElfPane::readFile (const QString& path, const QString& hash)
{
    const auto local = QDir::fromNativeSeparators (path);
    const QFileInfo info (local);
    if (!QDir::isAbsolutePath (local) || local.startsWith ("//") || !QStringList {"elf", "axf", "out"}.contains (info.suffix ().toLower ()) || !info.isFile ())
    {
        return txt ("Выберите локальный файл ELF, AXF или OUT.", "Select a local ELF, AXF or OUT file.");
    }
    const qint64 limit = 64 * 1024 * 1024;
    QFile file (local);
    if (info.size () > limit || !file.open (QIODevice::ReadOnly))
    {
        return info.size () > limit ? txt ("Размер ELF больше 64 МиБ", "ELF is larger than 64 MiB") : file.errorString ();
    }
    const auto bytes = file.read (limit + 1);
    if (file.error () != QFileDevice::NoError || bytes.size () != info.size ())
    {
        return txt ("Файл изменился во время чтения", "File changed during read");
    }
    const auto digest = QString::fromLatin1 (QCryptographicHash::hash (bytes, QCryptographicHash::Sha256).toHex ());
    if (!hash.isEmpty () && digest != hash)
    {
        return txt ("Файл ELF изменился. Откройте его заново.", "ELF changed. Reopen it to update symbols.");
    }
    auto parsed = parseElf (bytes, link->target, ru);
    if (!parsed.error.isEmpty ())
    {
        return parsed.error;
    }
    image = std::move (parsed);
    settings = {{"path", local}, {"sha256", digest}};
    return {};
}

bool
ElfPane::open (const QString& path)
{
    if (checking)
    {
        return false;
    }
    const auto error = readFile (path, {});
    if (!error.isEmpty ())
    {
        QMessageBox::warning (this, "ELF", error);
        return false;
    }
    display ();
    link->changed ();
    return true;
}

void
ElfPane::load (const QJsonObject& options)
{
    settings = options;
    image = {};
    const auto digest = options["sha256"].toString ();
    const QString error = options.isEmpty ()  ? QString ()
                          : digest.isEmpty () ? txt ("Откройте ELF заново.", "Reopen the ELF file.")
                                              : readFile (options["path"].toString (), digest);
    display ();
    if (!error.isEmpty ())
    {
        result->setText (error);
        badge ("!");
    }
}

QJsonObject
ElfPane::save () const
{
    return settings;
}

QString
ElfPane::symbol (quint32 address) const
{
    return mismatch ? QString () : image.symbol (address);
}

void
ElfPane::display ()
{
    ++generation;
    mismatch = false;
    checking = false;
    total = 0;
    for (const auto& range : std::as_const (image.segments))
    {
        total += range.bytes.size ();
    }
    const auto path = settings.value ("path").toString ();
    name->setText (path.isEmpty () ? txt ("Файл не выбран", "No file selected") : QFileInfo (path).fileName ());
    name->setToolTip (Qt::convertFromPlainText (path));
    const auto count = std::count_if (image.symbols.cbegin (), image.symbols.cend (), [] (const ElfSymbol& entry) { return entry.function; });
    details->setText (settings.isEmpty () ? txt ("Выберите ELF от той же сборки, что и прошивка. Файл используется только для отладки.",
                                                 "Choose the ELF from the same firmware build. The file is used for debugging only.")
                                          : txt ("Функции %1    ·    Переменные %2    ·    Flash %3    ·    За границами Flash %4",
                                                 "Functions %1    ·    Variables %2    ·    Flash %3    ·    Outside flash %4")
                                                .arg (count)
                                                .arg (image.symbols.size () - count)
                                                .arg (amount (total))
                                                .arg (image.skipped));
    model->select ({}, 0);
    badge (settings.isEmpty () ? "" : "?");
    result->setText (settings.isEmpty () ? txt ("Привязка хранится в проекте для этой платы.", "The reference is saved for this board in the project.")
                     : total ? txt ("Образ не проверен. Двойной щелчок открывает код или наблюдение.", "Image not checked. Double-click for code or watch.")
                             : txt ("Нет сегментов в пределах Flash выбранного МК.", "No segments in the selected MCU flash."));
    symbolsChanged (image);
    refresh ();
}

void
ElfPane::refresh ()
{
    if (!link->online && connected)
    {
        ++generation;
        checking = false;
        if (!settings.isEmpty ())
        {
            badge (mismatch ? "!" : "?");
            result->setText (txt ("Проверяйте совпадение при каждом подключении.", "Verify the image on each connection."));
        }
    }
    connected = link->online;
    browse->setEnabled (!checking);
    remove->setVisible (!settings.isEmpty ());
    remove->setEnabled (!checking);
    verify->setEnabled (connected && total > 0);
    verify->setText (checking ? txt ("Отмена", "Cancel") : txt ("Сверить с платой", "Compare with board"));
}

void
ElfPane::finish (const QString& message, const QString& mark)
{
    ++generation;
    checking = false;
    refresh ();
    badge (mismatch ? "!" : mark);
    result->setText (message);
    link->log ("ELF · " + message);
}

void
ElfPane::next ()
{
    if (!checking || !link->online)
    {
        return;
    }
    if (segment >= image.segments.size ())
    {
        if (mismatch && !image.skipped)
        {
            mismatch = false;
            symbolsChanged (image);
        }
        finish (image.skipped ? txt ("Частичная проверка. Совпало %1 байт, вне Flash есть непроверенные данные.",
                                     "Partial check. %1 matching bytes, data outside flash was not checked.")
                                    .arg (checked)
                              : txt ("Совпадают все загружаемые данные ELF в Flash · %1 байт", "All ELF load data in flash matches · %1 bytes").arg (checked),
                image.skipped ? "?" : "OK");
        return;
    }
    const auto& range = image.segments.at (segment);
    const int size = qMin (16384, int (range.bytes.size ()) - offset);
    const quint32 address = range.address + offset;
    const int width = !(address % 4) && !(size % 4) ? 32 : 8;
    result->setText (txt ("Сверка Flash · ", "Checking flash · ") + QString::number (100 * checked / total) + "%    " + hexAddress (address));
    link->read (address, size, width,
                [this, guard = QPointer<ElfPane> (this), ticket = generation, address, size] (QByteArray data, QString error)
                {
                    if (!guard || ticket != generation)
                    {
                        return;
                    }
                    if (!error.isEmpty () || data.size () != size)
                    {
                        finish (txt ("Проверка прервана · ", "Verification interrupted · ") + hexAddress (address) + "  " + error, "?");
                        return;
                    }
                    const auto& bytes = image.segments.at (segment).bytes;
                    const auto first = std::mismatch (data.cbegin (), data.cend (), bytes.cbegin () + offset);
                    if (first.first != data.cend ())
                    {
                        mismatch = true;
                        symbolsChanged ({});
                        const auto location = address + quint32 (first.first - data.cbegin ());
                        finish (txt ("Расхождение по адресу %1. ELF 0x%2, плата 0x%3. Символы ELF отключены.",
                                     "Mismatch at %1. ELF 0x%2, board 0x%3. ELF symbols disabled.")
                                    .arg (hexAddress (location))
                                    .arg (quint8 (*first.second), 2, 16, QChar ('0'))
                                    .arg (quint8 (*first.first), 2, 16, QChar ('0')),
                                "!");
                        return;
                    }
                    checked += size;
                    offset += size;
                    if (offset >= bytes.size ())
                    {
                        offset = 0;
                        ++segment;
                    }
                    QTimer::singleShot (0, this,
                                        [this, ticket]
                                        {
                                            if (ticket == generation)
                                            {
                                                next ();
                                            }
                                        });
                });
}
