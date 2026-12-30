/*!
 * \file mapimport.cpp
 * \brief Пассивное чтение констант CFG и проверка карты банка OpenOCD.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "mapimport.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <optional>
#include <utility>

namespace
{
    using Number = std::optional<quint32>; /*!< Отсутствие значения отличается от нулевого адреса. */
    using Constants = QHash<QString, QString>; /*!< Простые константы, обнаруженные до объявления банка. */

    /*!
     * \brief Форматирует адрес в формате каталога.
     * \param value Числовой адрес.
     * \return HEX с восемью цифрами.
     */
    QString address (quint32 value)
    {
        return QString ("0x%1").arg (value, 8, 16, QChar ('0'));
    }

    /*!
     * \brief Распознаёт целое значение из CFG или ответа устройства.
     * \param text Запись числа.
     * \return Значение, если оно помещается в 32 бита.
     */
    Number number (const QString& text)
    {
        static const QRegularExpression literal (R"(\A(?:0[xX][a-fA-F0-9]+|0|[1-9][0-9]*)\z)");
        bool ok = false;
        const auto value = text.toUInt (&ok, 0);
        if (!ok || !literal.match (text).hasMatch ())
        {
            return {};
        }
        return value;
    }

    /*!
     * \brief Проверяет размер и правую границу диапазона.
     * \param start Базовый адрес.
     * \param length Длина в байтах.
     * \return Диапазон помещается в профиль.
     */
    bool range (quint32 start, quint32 length)
    {
        return length > 0 && length <= 0x7fffffffu && quint64 (start) + length <= 0x100000000ULL;
    }

    /*!
     * \brief Исключает служебные банки и адресные окна внешней памяти.
     * \param description Имя банка и драйвер.
     * \param start Базовый адрес при наличии.
     * \return Банку разрешено участвовать в предложении основной карты.
     */
    bool mainBank (const QString& description, Number start)
    {
        static const QRegularExpression auxiliary (
            R"(otp|spi|snor|alias|virtual|eeprom|external|nand|hyperbus|ficr|uicr|nvr|nvl|option|config|dataflash|dflash|flash_data|ldrom|userrow|cfi|xip)",
            QRegularExpression::CaseInsensitiveOption);
        if (auxiliary.match (description).hasMatch ())
        {
            return false;
        }
        if (!start)
        {
            return true;
        }
        if (*start >= 0x20000000)
        {
            return *start == 0x60000000 && description.contains ("envm", Qt::CaseInsensitive);
        }
        return !description.contains ("stm32", Qt::CaseInsensitive) || !*start || (*start >> 24) == 8;
    }

    /*!
     * \brief Считывает только команды верхнего уровня, пропуская тела процедур и условий.
     * \param path Локальный файл CFG.
     * \return Команды без вложенных строк Tcl.
     */
    QStringList declarations (const QString& path)
    {
        QFile file (path);
        if (!QFileInfo (file).isFile () || !file.open (QIODevice::ReadOnly) || file.size () > 2 * 1024 * 1024)
        {
            return {};
        }
        auto cfg = QString::fromUtf8 (file.readAll ());
        cfg.replace ("\\\r\n", " ");
        cfg.replace ("\\\n", " ");
        QStringList result;
        QString command;
        int depth = 0;
        bool quoted = false;
        bool escaped = false;
        for (const auto& row : cfg.split ('\n'))
        {
            if (row.trimmed ().startsWith ('#') && !quoted)
            {
                continue;
            }
            for (const auto ch : row)
            {
                if (!escaped)
                {
                    if (!quoted && !depth && ch == '#' && command.trimmed ().isEmpty ())
                    {
                        break;
                    }
                    if (ch == '"' && !depth)
                    {
                        quoted = !quoted;
                    }
                    if (!quoted && ch == '{')
                    {
                        ++depth;
                    }
                    if (!quoted && ch == '}')
                    {
                        if (!depth)
                        {
                            return {};
                        }
                        --depth;
                    }
                    if (!depth && !quoted && ch == ';')
                    {
                        if (!command.trimmed ().isEmpty ())
                        {
                            result << command.simplified ();
                        }
                        command.clear ();
                        continue;
                    }
                }
                escaped = !escaped && ch == '\\';
                command += ch;
            }
            if (!depth && !quoted)
            {
                if (!command.trimmed ().isEmpty ())
                {
                    result << command.simplified ();
                }
                command.clear ();
            }
            else
            {
                command += ' ';
            }
        }
        return depth || quoted ? QStringList {} : result;
    }

    /*!
     * \brief Читает запись из плоской таблицы SoftConsole по точному ключу.
     * \param rows Внешние команды файла.
     * \param table Имя таблицы.
     * \param key Идентификатор устройства.
     * \return Строковое значение или пустая строка при неоднозначности.
     */
    QString lookup (const QStringList& rows, const QString& table, const QString& key)
    {
        const auto prefix = "array set " + table + " {";
        QString value;
        for (const auto& row : rows)
        {
            if (row.startsWith (prefix) && row.endsWith ('}'))
            {
                const auto words = row.sliced (prefix.size (), row.size () - prefix.size () - 1).split (' ', Qt::SkipEmptyParts);
                if (words.size () % 2)
                {
                    return {};
                }
                for (qsizetype i = 0; i < words.size (); i += 2)
                {
                    if (words.at (i) == key)
                    {
                        if (!value.isEmpty ())
                        {
                            return {};
                        }
                        value = words.at (i + 1);
                    }
                }
            }
        }
        return value;
    }

    /*!
     * \brief Формирует запись ОЗУ с шагом навигации по умолчанию.
     * \param name Имя памяти.
     * \param start Адрес начала.
     * \param size Объём по описанию устройства.
     * \return Один банк ОЗУ в формате профиля.
     */
    QJsonArray ramBank (const QString& name, quint32 start, quint32 size)
    {
        return {QJsonObject {{"name", name}, {"base", address (start)}, {"size", int (size)}, {"pageSize", 256}}};
    }

    /*!
     * \brief Сопоставляет таблицы eSRAM и eNVM с профилем устройства Microsemi.
     * \param rows Команды файла target.
     * \param id Нормализованный идентификатор.
     * \param ru Выбор языка диагностики.
     * \return Физические объёмы с закрытой по умолчанию записью.
     */
    QJsonObject microsemi (const QStringList& rows, const QString& id, bool ru)
    {
        const QString family = lookup (rows, "device_family", id);
        const auto rom = number (lookup (rows, "device_envm_size", id));
        const auto ram = number (lookup (rows, "device_esram_size", id));
        const bool sf1 = id.startsWith ("A2F") && family == "SmartFusion";
        const bool sf2 = id.startsWith ("M2S") && family == "SmartFusion2";
        if ((!sf1 && !sf2) || !rom || !ram || !range (0x60000000, *rom) || !range (0x20000000, *ram) || *rom % 128 || *rom / 128 > 65536 ||
            rows.filter (" 0x60000000 $device_envm_size($DEVICE)").isEmpty () ||
            rows.filter ("-work-area-phys 0x20000000 -work-area-size $device_esram_size($DEVICE)").isEmpty ())
        {
            return {
                {"error", ru ? "Для выбранного МК в CFG нет согласованных таблиц eNVM и eSRAM." : "No matching eNVM and eSRAM tables for this MCU in CFG."}};
        }
        const QString note = ru ? "CFG Microsemi · физические объёмы eNVM и eSRAM. Границу записи задайте по проекту Libero. Шаг ОЗУ 256 байт для навигации."
                                : "Microsemi CFG · physical eNVM and eSRAM sizes. Set the write limit from Libero. RAM uses a 256-byte navigation step.";
        return {{"base", address (0x60000000)},
                {"size", int (*rom)},
                {"pageSize", 128},
                {"envmSize", int (*rom)},
                {"microsemi", true},
                {"eraseSupported", false},
                {"writableSize", 0},
                {"ram", ramBank ("eSRAM", 0x20000000, *ram)},
                {"note", note}};
    }

    /*!
     * \brief Подставляет простую константу без интерпретации выражений.
     * \param text Литерал или ссылка на переменную.
     * \param vars Значения известных констант.
     * \return Подставленное значение, исходный текст или пустая строка для рабочей области.
     */
    QString resolve (QString text, const Constants& vars)
    {
        if (text.startsWith ('"') && text.endsWith ('"') && text.size () > 1)
        {
            text = text.sliced (1, text.size () - 2);
        }
        if (text.startsWith ('$'))
        {
            const QString key = text.startsWith ("${") && text.endsWith ('}') ? text.sliced (2, text.size () - 3) : text.sliced (1);
            if (key.contains ("work", Qt::CaseInsensitive))
            {
                return {};
            }
            return vars.value (key, text);
        }
        return text;
    }
}

QJsonObject
mapFromCfg (const QString& path, const QString& id, bool ru)
{
    auto rows = declarations (path);
    const QJsonObject noData {{"error", ru ? "В CFG нет однозначной карты. Запросите геометрию с платы или укажите её вручную."
                                           : "CFG does not specify a unique map. Read the device geometry or enter it manually."}};
    if (rows.isEmpty ())
    {
        return {{"error", ru ? "Не удалось прочитать объявления CFG." : "Cannot read CFG declarations."}};
    }
    /* Только прямая ссылка board → target из этого же комплекта. Поиск Tcl, внешние пути и рекурсия исключены. */
    static const QRegularExpression include (R"(^source \[find target/([a-zA-Z0-9_.-]+\.cfg)\]$)");
    const QDir folder = QFileInfo (path).absoluteDir ();
    if (folder.dirName () == "board")
    {
        const auto files = rows.filter (include);
        if (files.size () > 1)
        {
            return noData;
        }
        if (!files.isEmpty ())
        {
            const QFileInfo target (folder, "../target/" + include.match (files.front ()).captured (1));
            const auto directory = QFileInfo (folder, "..").canonicalFilePath ();
            if (directory.isEmpty () || !target.canonicalFilePath ().startsWith (directory + "/target/"))
            {
                return noData;
            }
            const auto nested = declarations (target.filePath ());
            if (nested.isEmpty ())
            {
                return noData;
            }
            const auto index = rows.indexOf (files.front ());
            rows = rows.mid (0, index) + nested + rows.mid (index + 1);
        }
    }
    if (!rows.filter ("array set device_envm_size {").isEmpty ())
    {
        return microsemi (rows, id.trimmed ().toUpper ().left (6), ru);
    }

    Constants vars;
    QJsonObject map;
    bool selected = false;
    bool extra = false;
    for (const auto& row : std::as_const (rows))
    {
        if (row.startsWith ("set "))
        {
            const auto words = row.split (' ');
            if (words.size () == 3)
            {
                vars.insert (words[1], resolve (words[2], vars));
            }
            else if (words.size () > 3)
            {
                vars.remove (words[1]);
            }
        }
        else if (row.startsWith ("unset "))
        {
            const auto names = row.sliced (6).split (' ');
            for (const auto& name : names)
            {
                vars.remove (name);
            }
        }
        else if (row.startsWith ("flash bank "))
        {
            const auto words = row.split (' ');
            if (words.size () < 9)
            {
                continue;
            }
            const auto start = number (resolve (words[4], vars));
            const auto bytes = number (resolve (words[5], vars));
            const auto description = resolve (words[2], vars) + " " + resolve (words[3], vars);
            if (!mainBank (description, start))
            {
                continue;
            }
            if (selected)
            {
                extra = true;
                continue;
            }
            selected = true;
            if (bytes && *bytes)
            {
                if (!range (start.value_or (0), *bytes))
                {
                    return noData;
                }
                map["size"] = int (*bytes);
            }
            if (start && (*start || map.contains ("size")))
            {
                map["base"] = address (*start);
            }
        }
    }
    for (const QString& name : {"SRAM", "RAM", "_SRAM", "_RAM"})
    {
        const auto base = number (vars.value (name + "_BASE"));
        const auto size = number (vars.value (name + "_SIZE"));
        if (!base || !size || !range (*base, *size))
        {
            continue;
        }
        const quint64 first = map.value ("base").toString ().toUInt (nullptr, 0);
        if (map.contains ("base") && map.contains ("size") && first < quint64 (*base) + *size && *base < first + map["size"].toInt ())
        {
            return noData;
        }
        map["ram"] = ramBank (name.startsWith ('_') ? name.sliced (1) : name, *base, *size);
        break;
    }
    if (map.isEmpty ())
    {
        return noData;
    }
    QStringList notes;
    notes << (ru ? "CFG · только явные константы. Уточните разбиение Flash на сектора с платы или вручную."
                 : "CFG · explicit constants only. Read the flash sector layout from the board or enter it manually.");
    if (!map.contains ("base"))
    {
        notes << (ru ? "Начало Flash неизвестно." : "Flash start unavailable.");
    }
    if (!map.contains ("size"))
    {
        notes << (ru ? "Размер Flash неизвестен." : "Flash size unavailable.");
    }
    if (extra)
    {
        notes << (ru ? "Обнаружено несколько банков. Показан первый основной банк." : "Multiple banks found. Showing the first main bank.");
    }
    if (map.contains ("ram"))
    {
        notes << (ru ? "Шаг ОЗУ 256 байт для навигации." : "RAM uses a 256-byte navigation step.");
    }
    else
    {
        notes << (ru ? "Объём ОЗУ неизвестен. Work area описывает рабочий буфер." : "RAM size unavailable. Work area describes a scratch buffer.");
    }
    map["note"] = notes.join (' ');
    return map;
}

QJsonObject
mapFromFlashInfo (const QString& report, bool ru)
{
    const QJsonObject invalid {{"error", ru ? "OpenOCD не вернул полную согласованную карту секторов основного банка 0."
                                            : "OpenOCD did not return a complete, consistent sector map for primary bank 0."}};
    if (report.isEmpty () || report.size () > 8 * 1024 * 1024)
    {
        return invalid;
    }
    static const QRegularExpression header (
        R"(^#\s*0\s*:\s*([\w.$-]+(?:\s+\([\w.-]+\))?)\s+at\s+(0x[\da-f]+),\s*size\s+(0x[\da-f]+)(?:,\s*buswidth\s+\d+,\s*chipwidth\s+\d+)?$)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression sector (R"(^#\s*(\d+):\s*(0x[\da-f]+)\s+\((0x[\da-f]+)(?:\s+(\d+)\s*Ki?B)?\)(?:\s+.*)?$)",
                                            QRegularExpression::CaseInsensitiveOption);
    Number start;
    Number size;
    QJsonArray lengths;
    quint64 expected = 0;
    bool uniform = true;
    const auto lines = report.tokenize (u'\n');
    for (const auto row : lines)
    {
        const auto line = row.trimmed ();
        if (line.startsWith (u"Error:", Qt::CaseInsensitive) || line.startsWith (u"Error :", Qt::CaseInsensitive))
        {
            return invalid;
        }
        if (!line.startsWith (u'#'))
        {
            continue;
        }
        const auto bank = header.matchView (line);
        if (bank.hasMatch ())
        {
            if (start)
            {
                return invalid;
            }
            start = number (bank.captured (2));
            size = number (bank.captured (3));
            if (!start || !size || !range (*start, *size) || !mainBank (bank.captured (1), start))
            {
                return invalid;
            }
            continue;
        }
        const auto part = sector.matchView (line);
        if (!start || !size || !part.hasMatch () || lengths.size () >= 65536)
        {
            return invalid;
        }
        const auto index = number (part.captured (1));
        const auto offset = number (part.captured (2));
        const auto length = number (part.captured (3));
        if (!index || *index != lengths.size () || !offset || *offset != expected || !length || !*length || expected + *length > *size ||
            (part.hasCaptured (4) && number (part.captured (4)) != *length / 1024))
        {
            return invalid;
        }
        uniform &= lengths.isEmpty () || lengths.first ().toInt () == int (*length);
        lengths.append (int (*length));
        expected += *length;
    }
    if (!start || !size || lengths.isEmpty () || expected != *size)
    {
        return invalid;
    }
    const QString note = ru ? "OpenOCD · банк Flash 0. Прочитаны адрес, размер и сектора. Размер ОЗУ и разрешения на запись не определены."
                            : "OpenOCD · flash bank 0. Address, size and sectors read. RAM size and write permissions are unknown.";
    QJsonObject result {{"base", address (*start)}, {"size", int (*size)}, {"sectors", lengths}, {"note", note}};
    if (uniform)
    {
        result["pageSize"] = lengths.first ();
    }
    return result;
}
