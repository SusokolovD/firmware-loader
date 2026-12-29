/*!
 * \file memory.cpp
 * \brief Проверка диапазонов, сохранение смежных данных Flash и контрольное чтение.
 * \version 0.9.0
 * \date 2026-12-29
 */
#include "memory.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSaveFile>

static constexpr int limit = 16 * 1024 * 1024; /*!< Максимальный размер одной передачи. */
static constexpr quint64 addressLimit = 0x100000000ULL; /*!< Верхняя исключающая граница адресов Cortex-M. */

/*!
 * \brief Приводит адрес к единому виду для Tcl и диагностики.
 * \param value Числовое значение адреса.
 * \return Строка из восьми шестнадцатеричных цифр с префиксом.
 */
static QString
hexAddress (quint64 value)
{
    return QString ("0x%1").arg (value, 8, 16, QChar ('0'));
}

/*!
 * \brief Принимает только шестнадцатеричную запись 32-битного адреса.
 * \param value Поле запроса или профиля.
 * \return Адрес или значение за пределами адресного пространства.
 */
static quint64
parseAddress (const QJsonValue& value)
{
    static const QRegularExpression format (R"(\A0[xX][0-9a-fA-F]{1,8}\z)");
    const QString text = value.toString ();
    return format.match (text).hasMatch () ? text.toUInt (nullptr, 16) : addressLimit;
}

/*!
 * \brief Проверяет принадлежность диапазона одному банку.
 * \param bank Описание банка в профиле.
 * \param start Первый адрес операции.
 * \param end Адрес за последним байтом.
 * \return Истина, если весь диапазон содержится в банке.
 */
static bool
containsRange (const QJsonObject& bank, quint64 start, quint64 end)
{
    const quint64 base = parseAddress (bank["base"]);
    const int size = bank["size"].toInt ();
    return size > 0 && base + size <= addressLimit && start >= base && end <= base + size;
}

int
writableEnvm (const QJsonObject& job)
{
    const int bytes = job["writableSize"].toInt ();
    const int page = job["pageSize"].toInt ();
    return page == 128 && bytes > 0 && bytes <= job["size"].toInt () && bytes % page == 0 ? bytes : 0;
}

/*!
 * \brief Находит полные сектора, перекрывающие пользовательский диапазон.
 * \param op Запрос, в который помещаются границы и номера секторов.
 * \param job Профиль целевого контроллера.
 * \return Сообщение об ошибке или пустая строка.
 */
static QString
sectors (MemoryOperation& op, const QJsonObject& job)
{
    const quint64 base = parseAddress (job["base"]);
    const quint64 end = op.address + op.length;
    int first = -1;
    int last = -1;
    quint64 stop = 0;
    if (op.envm)
    {
        const int page = job["pageSize"].toInt ();
        if (op.action == "erase" || end > base + writableEnvm (job))
        {
            return op.ru ? "Проверьте размер прикладной области eNVM. Отдельное стирание eNVM недоступно."
                         : "Check the writable eNVM range. Separate eNVM erase is unavailable.";
        }
        first = int ((op.address - base) / page);
        last = int ((end - base - 1) / page);
        op.start = base + first * page;
        stop = base + quint64 (last + 1) * page;
    }
    else
    {
        const QJsonArray sizes = job["sectors"].toArray ();
        const quint64 bankEnd = base + job["size"].toInt ();
        quint64 cursor = base;
        for (int i = 0; i < sizes.size (); ++i)
        {
            const int bytes = sizes.at (i).toInt ();
            if (bytes <= 0 || cursor + bytes > bankEnd)
            {
                return op.ru ? "Ошибка размеров секторов Flash." : "Invalid flash sector sizes.";
            }
            if (cursor <= op.address && op.address < cursor + bytes)
            {
                op.start = cursor;
                first = i;
            }
            if (cursor < end && end <= cursor + bytes)
            {
                stop = cursor + bytes;
                last = i;
            }
            cursor += bytes;
        }
        if (first < 0 || last < first || cursor != bankEnd || !job["eraseSupported"].toBool (true))
        {
            return op.ru ? "В профиле нет полной карты секторов или стирание запрещено." : "Missing sector map or erase disabled by the profile.";
        }
    }
    if (op.action == "erase" && (op.start != op.address || stop != end))
    {
        return op.ru ? "Стирать можно только целые сектора Flash." : "Erase must cover complete flash sectors.";
    }
    if (stop - op.start > limit)
    {
        return op.ru ? "Объём затронутых секторов больше 16 МиБ." : "Affected sectors exceed 16 MiB.";
    }
    op.count = int (stop - op.start);
    op.details["firstSector"] = first;
    op.details["lastSector"] = last;
    op.details["sectorBase"] = hexAddress (op.start);
    op.details["sectorBytes"] = op.count;
    return {};
}

/*!
 * \brief Загружает ровно запрошенное число байтов, обнаруживает усечение и избыток.
 * \param path Имя исходного файла или результата чтения памяти.
 * \param count Ожидаемая длина файла.
 * \return Прочитанные байты либо пустой массив при ошибке.
 */
static QByteArray
readExact (const QString& path, int count)
{
    QFile file (path);
    if (!file.open (QIODevice::ReadOnly) || file.size () != count)
    {
        return {};
    }
    const QByteArray data = file.read (count + 1);
    return data.size () == count && file.error () == QFileDevice::NoError ? data : QByteArray ();
}

QString
MemoryOperation::prepare (const QJsonObject& job)
{
    ru = job["ru"].toBool ();
    action = job["action"].toString ();
    region = job["region"].toString ();
    start = address = parseAddress (job["address"]);
    count = length = job["length"].toInt ();
    envm = job["microsemi"].toBool ();
    if (length <= 0 || length > limit || address + length > addressLimit)
    {
        return ru ? "Проверьте адрес и длину (от 1 байта до 16 МиБ)." : "Check address and length (1 byte to 16 MiB).";
    }
    const quint64 end = address + length;
    bool inside = false;
    if (region == "flash")
    {
        inside = containsRange (job, address, end);
    }
    else if (region == "ram" && action != "erase")
    {
        for (const auto& bank : job["ram"].toArray ())
        {
            inside |= containsRange (bank.toObject (), address, end);
        }
    }
    else if (region == "raw")
    {
        inside = action == "read" || action == "compare";
    }
    if (!inside)
    {
        return ru ? "Операция недоступна для выбранной области или диапазон выходит за её границы."
                  : "Operation not permitted for this region or requested range outside it.";
    }
    details = {{"address", hexAddress (address)}, {"bytes", length}, {"region", region}};
    if (region == "flash" && (action == "write" || action == "erase"))
    {
        const QString error = sectors (*this, job);
        if (!error.isEmpty ())
        {
            return error;
        }
    }
    if (action == "compare" || action == "write")
    {
        const QString file = job["file"].toString ();
        if (QFileInfo (file).suffix ().toLower () != "bin" || (expected = readExact (file, length)).isEmpty ())
        {
            return ru ? "Нужен доступный BIN-файл точно указанной длины." : "An available BIN file of the exact requested length is required.";
        }
    }
    else if (action == "erase")
    {
        expected = QByteArray (length, char (0xff));
    }
    return {};
}

QStringList
MemoryOperation::commands (const QString& setSpeed) const
{
    const bool modify = action == "write" || action == "erase";
    const bool flash = modify && region == "flash";
    const QString range = hexAddress (start) + " " + QString::number (count);
    QStringList steps {"echo {%MARK%halt}"};
    if (flash)
    {
        steps << "reset init" << setSpeed;
    }
    else
    {
        steps << "poll" << "set fl_state [[target current] curstate]" << "if {$fl_state ne {running} && $fl_state ne {halted}} {error {Unknown core state}}"
              << "halt";
    }
    steps << "wait_halt 5000";
    if (modify)
    {
        if (flash && action == "write" && count > length)
        {
            steps << "echo {%MARK%backup}" << "dump_image before.bin " + range;
        }
        /* Клиент атомарно публикует данные только после успешного чтения соседних байтов. */
        steps << "echo {%MARK%prepare}" << R"(for {set i 0} {![file exists ready.bin]} {incr i} {
    if {$i >= 500} {error {Host did not confirm memory operation}}
    sleep 20
})" << QString ("if {[file size ready.bin] != %1} {error {Incorrect payload size}}").arg (count)
              << "if {[[target current] curstate] ne {halted}} {error {Core must be halted}}";
        if (flash && !envm)
        {
            /* Без pad база и конец обязаны совпасть с физическими границами секторов драйвера. */
            steps << "echo {%MARK%erase}" << "flash erase_address " + range;
        }
        if (action == "write")
        {
            steps << "echo {%MARK%write}" << (flash ? "flash write_image " : "load_image ") + QString ("ready.bin %1 bin").arg (hexAddress (start));
        }
    }
    steps << (modify ? "echo {%MARK%verify}" : "echo {%MARK%read}");
    const QString dump = "dump_image result.bin " + range;
    steps << (modify ? dump : "set fl_failed [catch {" + dump + "} fl_read_error]");
    if (!flash)
    {
        steps << "if {$fl_state eq {running}} {echo {%MARK%resume}; resume}";
    }
    if (!modify)
    {
        steps << "if {$fl_failed} {echo {%MARK%read}; error $fl_read_error}";
    }
    return steps;
}

QString
MemoryOperation::publish (const QDir& directory)
{
    if (count > length)
    {
        QByteArray original = readExact (directory.filePath ("before.bin"), count);
        if (original.isEmpty ())
        {
            return ru ? "Не удалось полностью прочитать затронутые сектора. Запись запрещена." : "Incomplete sector backup. Write blocked.";
        }
        original.replace (qsizetype (address - start), length, expected);
        expected = std::move (original);
    }
    QSaveFile file (directory.filePath ("ready.bin"));
    if (expected.size () != count || !file.open (QIODevice::WriteOnly) || file.write (expected) != count || !file.commit ())
    {
        return ru ? "Не удалось подготовить проверенный образ для записи." : "Failed to prepare memory operation.";
    }
    prepared = true;
    return {};
}

QString
MemoryOperation::finish (const QDir& directory)
{
    const QByteArray bytes = readExact (directory.filePath ("result.bin"), count);
    if (bytes.isEmpty ())
    {
        return ru ? "Получено неверное количество байтов при чтении памяти." : "Memory read returned the wrong number of bytes.";
    }
    if (action == "read")
    {
        details["data"] = QString::fromLatin1 (bytes.toBase64 ());
        return {};
    }
    if (expected.size () != count || ((action == "write" || action == "erase") && !prepared))
    {
        return ru ? "OpenOCD не подтвердил подготовку данных." : "Data preparation was not confirmed by OpenOCD.";
    }
    for (int i = 0; i < count; ++i)
    {
        if (bytes.at (i) != expected.at (i))
        {
            const QString location = hexAddress (start + i);
            details["mismatchAddress"] = location;
            details["expected"] = quint8 (expected.at (i));
            details["actual"] = quint8 (bytes.at (i));
            return QString (ru ? "Несовпадение по адресу %1. Ожидалось 0x%2, прочитано 0x%3." : "Mismatch at %1. Expected 0x%2, read 0x%3.")
                .arg (location)
                .arg (quint8 (expected.at (i)), 2, 16, QChar ('0'))
                .arg (quint8 (bytes.at (i)), 2, 16, QChar ('0'));
        }
    }
    return {};
}
