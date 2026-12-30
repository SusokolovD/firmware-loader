/*!
 * \file cli.cpp
 * \brief Консольное управление загрузчиком прошивок.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "core.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QTextStream>

/*!
 * \brief Передаёт журнал процесса в поток диагностики, сохраняя stdout для результата.
 * \param line Строка вывода программы прошивки.
 */
static void
logLine (const QString& line)
{
    QTextStream stream (stderr);
    stream.setEncoding (QStringConverter::Utf8);
    stream << line << Qt::endl;
}

/*!
 * \brief Печатает текст или единый объект JSON, включая ошибки разбора параметров.
 * \param json Вывод в формате JSON.
 * \param status Код завершения программы.
 * \param message Текст для оператора.
 * \param data Дополнительные поля для автоматизации.
 * \return Код завершения программы.
 */
static int
report (bool json, int status, const QString& message, QJsonObject data = {})
{
    QTextStream stream (json || !status ? stdout : stderr);
    stream.setEncoding (QStringConverter::Utf8);
    if (json)
    {
        data["ok"] = status == 0;
        if (!data.contains ("code"))
        {
            data["code"] = status == 0 ? "ok" : (status == 2 ? "usage" : "config");
        }
        if (!data.contains ("message") && !message.isEmpty ())
        {
            data["message"] = message;
        }
        stream << QString::fromUtf8 (QJsonDocument (data).toJson (QJsonDocument::Compact));
    }
    else
    {
        stream << message;
    }
    stream << Qt::endl;
    return status;
}

/*!
 * \brief Показывает синтаксис команд без подключения к оборудованию.
 * \param ru Выбор русского языка.
 * \return Текст справки.
 */
static QString
usage (bool ru)
{
    const QString syntax = "fwloader [--lang ru|en] [--json] <command> [options]\n\n"
                           "  --help, -h    --version, -v\n"
                           "  probes | engines | targets\n"
                           "  scan | check | flash | read | write | compare | erase  [--dry-run]\n"
                           "    --project <file.json> --device <id|name>\n"
                           "    --probe <id> [--serial <id>] [--target <id>] [--interface swd|jtag]\n"
                           "    [--engine <id>] [--speed <kHz>] [--flashpro-port <name>]\n\n"
                           "  flash    --file <image.bin|image.hex> [--address <0x...>] [--writable-size <bytes>]\n"
                           "  read     --region flash|ram|raw --address <0x...> --length <bytes> [--file <new.bin> | --json]\n"
                           "  write    --region flash|ram --address <0x...> --file <input.bin> [--length <bytes>] [--writable-size <bytes>] --confirm\n"
                           "  compare  --region flash|ram|raw --address <0x...> --file <input.bin> [--length <bytes>]\n"
                           "  erase    --region flash --address <0x...> --length <bytes> --confirm\n\n";
    return syntax +
           (ru ? "Выберите устройство из проекта или задайте параметры напрямую.\n"
                 "scan ищет устройства, check проверяет подключение, flash записывает и проверяет прошивку.\n"
                 "Для flash можно взять образ и адрес из проекта. Для операций с памятью задайте их отдельно.\n"
                 "read создаёт новый BIN. С --json без файла возвращает данные в Base64.\n"
                 "write записывает BIN, compare сравнивает с BIN. По умолчанию длина равна размеру файла.\n"
                 "erase стирает целые сектора. Для write и erase нужен --confirm, кроме режима --dry-run.\n"
                 "Длина в байтах (до 16 МиБ), десятичная или 0x. Для A2F --writable-size равен числу доступных страниц из Libero × 128.\n"
                 "Режим --dry-run показывает команды без подключения и записи файлов.\n"
               : "Select one project device or provide the probe and target options directly.\n"
                 "scan discovers devices, check tests the connection, flash writes and verifies firmware.\n"
                 "flash may use the project image and address. Set separate memory options for other operations.\n"
                 "read creates a new BIN file. With --json and no file it returns Base64 data.\n"
                 "write programs a BIN file, compare checks against it. Length defaults to the file size.\n"
                 "erase clears whole sectors. write and erase require --confirm unless using --dry-run.\n"
                 "Length is in bytes (up to 16 MiB), decimal or 0x. A2F --writable-size is the Libero available page count × 128.\n"
                 "Use --dry-run to preview commands without connecting or writing files.\n") +
           "\nfwloader flash --project board.json --device cpu --dry-run\n"
           "fwloader read --project board.json --device cpu --region flash --address 0x08000000 --length 1024 --file sample.bin --dry-run";
}

/*!
 * \brief Загружает ровно одно устройство, разрешая путь к образу относительно проекта.
 * \param path Путь к файлу проекта.
 * \param key Идентификатор или имя устройства.
 * \param request Параметры выбранного устройства.
 * \param ru Выбор русского языка.
 * \return Описание ошибки или пустая строка.
 */
static QString
readDevice (const QString& path, const QString& key, QJsonObject& request, bool ru)
{
    QFile file (path);
    if (!file.open (QIODevice::ReadOnly))
    {
        return path + " — " + file.errorString ();
    }
    const auto devices = QJsonDocument::fromJson (file.readAll ()).object ().value ("devices");
    if (!devices.isArray ())
    {
        return (ru ? "Ожидается проект JSON с массивом devices — " : "Expected a JSON project with a devices array — ") + path;
    }
    for (const auto& entry : devices.toArray ())
    {
        const auto device = entry.toObject ();
        if (device.value ("id").toString () == key || device.value ("name").toString () == key)
        {
            if (!request.isEmpty ())
            {
                return (ru ? "Неоднозначный выбор устройства — " : "Ambiguous device — ") + key;
            }
            request = device;
        }
    }
    if (request.isEmpty ())
    {
        return (ru ? "Устройство не найдено — " : "Device not found — ") + key;
    }
    const auto image = request.value ("file").toString ();
    if (!image.isEmpty () && QDir::isRelativePath (image))
    {
        request["file"] = QFileInfo (path).absoluteDir ().absoluteFilePath (image);
    }
    return {};
}

/*!
 * \brief Разбирает положительный размер в байтах без неявного восьмеричного формата.
 * \param text Десятичная строка или шестнадцатеричное число с префиксом.
 * \return Число байтов либо ноль при ошибке.
 */
static int
byteCount (const QString& text)
{
    static const QRegularExpression format (R"(\A(?:[0-9]+|0[xX][0-9a-fA-F]+)\z)");
    if (!format.match (text).hasMatch ())
    {
        return 0;
    }
    return text.toInt (nullptr, text.startsWith ("0x", Qt::CaseInsensitive) ? 16 : 10);
}

/*!
 * \brief Проверяет операцию с памятью независимо от настроек основной прошивки в проекте.
 * \param parser Явно переданные параметры командной строки.
 * \param request Параметры подключения и задания для общего ядра.
 * \param ru Выбор языка диагностики.
 * \return Пустая строка при успехе или сообщение для оператора.
 */
static QString
prepareMemory (const QCommandLineParser& parser, QJsonObject& request, bool ru)
{
    const auto action = request.value ("action").toString ();
    const bool input = action == "write" || action == "compare";
    const bool read = action == "read";
    const bool preview = request.value ("dryRun").toBool ();
    const auto region = parser.value ("region").toLower ();
    const auto address = parser.value ("address");
    if (region != "flash" && !(region == "ram" && action != "erase") && !(region == "raw" && (read || action == "compare")))
    {
        return ru ? "Укажите допустимую для операции область --region." : "Choose a valid --region for this operation.";
    }
    if (!QRegularExpression (R"(\A0[xX][0-9a-fA-F]{1,8}\z)").match (address).hasMatch ())
    {
        return ru ? "Укажите 32-битный адрес --address 0x…." : "Specify a 32-bit --address 0x….";
    }

    /* Для чтения никогда не используем путь исходной прошивки, сохранённый в проекте. */
    request.remove ("file");
    int length = byteCount (parser.value ("length"));
    if (parser.isSet ("file"))
    {
        const QFileInfo file (parser.value ("file"));
        if (file.suffix ().compare ("bin", Qt::CaseInsensitive) != 0)
        {
            return ru ? "Укажите файл .bin." : "Specify a .bin file.";
        }
        if (read && (file.exists () || file.isSymLink () || !file.absoluteDir ().exists ()))
        {
            return ru ? "Для чтения выберите новое имя файла в существующей папке." : "Choose a new file name in an existing directory.";
        }
        if (input)
        {
            if (!file.isFile () || !file.isReadable () || file.size () <= 0 || file.size () > 16 * 1024 * 1024)
            {
                return ru ? "Нужен непустой BIN до 16 МиБ." : "Specify a nonempty BIN file up to 16 MiB.";
            }
            if (parser.isSet ("length") && length != file.size ())
            {
                return ru ? "Значение --length должно совпадать с размером BIN." : "--length must match the BIN size.";
            }
            length = int (file.size ());
        }
        request["file"] = file.absoluteFilePath ();
    }
    else if (input || (read && !parser.isSet ("json") && !preview))
    {
        return ru ? "Укажите --file с путём к BIN." : "Specify --file with a BIN path.";
    }
    if (length <= 0 || length > 16 * 1024 * 1024 || quint64 (address.toUInt (nullptr, 16)) + length > 0x100000000ULL)
    {
        return ru ? "Проверьте --length от 1 байта до 16 МиБ и границы адресов." : "Check --length (1 byte to 16 MiB) and the address range.";
    }
    request["region"] = region;
    request["address"] = address;
    request["length"] = length;
    return {};
}

/*!
 * \brief Сохраняет подтверждённый результат чтения с исключительным созданием файла.
 * \param request Задание с именем нового файла и ожидаемой длиной.
 * \param result Результат ядра. Содержимое файла удаляется из JSON.
 * \param ru Язык диагностики.
 */
static void
saveRead (const QJsonObject& request, QJsonObject& result, bool ru)
{
    const auto encoded = result.take ("data").toString ().toLatin1 ();
    const auto bytes = QByteArray::fromBase64 (encoded, QByteArray::AbortOnBase64DecodingErrors);
    QFile file (request["file"].toString ());
    QString error;
    if (bytes.size () != request["length"].toInt ())
    {
        error = ru ? "Длина прочитанных данных не совпадает с запросом." : "Read length differs from the request.";
    }
    else if (!file.open (QIODevice::WriteOnly | QIODevice::NewOnly))
    {
        error = file.errorString ();
    }
    else if (file.write (bytes) != bytes.size () || !file.flush ())
    {
        error = file.errorString ();
        file.remove ();
    }
    result["file"] = file.fileName ();
    if (!error.isEmpty ())
    {
        result["ok"] = false;
        result["code"] = "file";
        result["message"] = file.fileName () + " — " + error;
    }
    else
    {
        result["message"] = (ru ? "Сохранён файл " : "Saved ") + file.fileName ();
    }
}

/*!
 * \brief Разбирает аргументы и выполняет одну явно заданную операцию.
 * \param argc Число аргументов с именем программы.
 * \param argv Аргументы командной строки.
 * \return 0 при успехе, 2 при ошибке аргументов, 3 при ошибке проекта, 4 при сбое операции.
 */
int
main (int argc, char** argv)
{
    QCoreApplication app (argc, argv);
    const auto args = app.arguments ();
    const bool json = args.contains ("--json");
    QCommandLineParser parser;
    parser.addOptions ({{QStringList {"h", "help"}, ""}, {QStringList {"v", "version"}, ""}, {"dry-run", ""}, {"json", ""}, {"confirm", ""}});
    const QStringList fields {"probe", "serial", "target", "interface", "speed", "engine", "flashpro-port"};
    for (const auto& name : fields + QStringList {"lang", "project", "device", "file", "address", "region", "length", "writable-size"})
    {
        parser.addOption ({name, "", "value"});
    }
    const bool parsed = parser.parse (args);
    const auto lang = parser.value ("lang");
    const bool ru = parser.isSet ("lang") ? lang == "ru" : QLocale::system ().language () == QLocale::Russian;
    if (!parsed || (parser.isSet ("lang") && lang != "en" && lang != "ru"))
    {
        return report (json, 2, parsed ? "--lang ru|en" : parser.errorText ());
    }
    if (parser.isSet ("help") || args.size () == 1)
    {
        return report (json, 0, usage (ru));
    }
    if (parser.isSet ("version"))
    {
        return report (json, 0, QStringLiteral ("fwloader ") + FW_VERSION, {{"version", FW_VERSION}, {"author", FW_AUTHOR}});
    }
    const auto commands = parser.positionalArguments ();
    const QString command = commands.value (0);
    const bool listing = command == "probes" || command == "engines" || command == "targets";
    const bool modifying = command == "write" || command == "erase";
    const bool memory = modifying || command == "read" || command == "compare";
    if (commands.size () != 1 || (!listing && !memory && command != "scan" && command != "check" && command != "flash"))
    {
        return report (json, 2, usage (ru));
    }
    const auto names = parser.optionNames ();
    const bool project = parser.isSet ("project");
    for (const auto& name : names)
    {
        /* Пропущенное значение не должно поглотить флаг --dry-run. */
        const bool flag = name == "json" || name == "dry-run" || name == "confirm";
        const auto value = flag ? QString () : parser.value (name).trimmed ();
        if (names.count (name) > 1 || (listing && name != "json" && name != "lang") || (project && fields.contains (name)) ||
            (name == "confirm" && !modifying) || ((name == "region" || name == "length") && !memory) ||
            (name == "writable-size" && command != "flash" && !(command == "write" && parser.value ("region").toLower () == "flash")) ||
            ((name == "file" || name == "address") && !memory && (command != "flash" || project)) || (name == "file" && command == "erase") ||
            (!flag && (value.isEmpty () || value.startsWith ('-'))))
        {
            return report (json, 2, (ru ? "Недопустимый параметр --" : "Invalid option --") + name);
        }
    }
    if (modifying && !parser.isSet ("dry-run") && !parser.isSet ("confirm"))
    {
        return report (json, 2,
                       ru ? "Для записи или стирания требуется --confirm. Для проверки используйте --dry-run."
                          : "Write and erase require --confirm. Use --dry-run to preview.");
    }
    if (listing)
    {
        const auto profiles = catalog ().value (command).toArray ();
        const auto items = command == "probes" ? discoverProbes (profiles) : profiles;
        if (json)
        {
            return report (true, 0, {}, {{command, items}});
        }
        QStringList lines;
        for (const auto& entry : items)
        {
            const auto item = entry.toObject ();
            const auto id = item.value (command == "probes" ? "probe" : "id").toString ();
            QStringList row {id, item.value ("name").toString ()};
            if (command == "probes")
            {
                row << item.value ("usb").toString () << item.value ("serial").toString () << item.value ("path").toString ();
                if (item.value ("ambiguous").toBool ())
                {
                    row << (ru ? "неоднозначный выбор" : "ambiguous");
                }
            }
            lines << row.join ('\t');
        }
        const QString message = lines.isEmpty () ? (ru ? "Список пуст" : "No entries") : lines.join ('\n');
        return report (false, 0, message);
    }
    QJsonObject request;
    if (project != parser.isSet ("device"))
    {
        return report (json, 2, "--project <file.json> --device <id|name>");
    }
    if (project)
    {
        const auto error = readDevice (parser.value ("project"), parser.value ("device"), request, ru);
        if (!error.isEmpty ())
        {
            return report (json, 3, error);
        }
    }
    else
    {
        for (const auto& field : fields)
        {
            if (parser.isSet (field))
            {
                const QString key = field == "interface" ? "transport" : (field == "flashpro-port" ? "flashProPort" : field);
                request[key] = parser.value (field);
            }
        }
        if (parser.isSet ("speed"))
        {
            const int speed = parser.value ("speed").toInt ();
            if (speed <= 0)
            {
                return report (json, 2, ru ? "Укажите положительную частоту в кГц" : "Expected a positive speed in kHz");
            }
            request["speed"] = speed;
        }
    }
    request["action"] = command;
    request["dryRun"] = parser.isSet ("dry-run");
    request["ru"] = ru;
    if (parser.isSet ("writable-size"))
    {
        const int size = byteCount (parser.value ("writable-size"));
        if (size <= 0 || size % 128 != 0)
        {
            return report (json, 2,
                           ru ? "--writable-size должен быть положительным числом, кратным 128." : "--writable-size must be a positive multiple of 128.");
        }
        request["writableSize"] = size;
    }
    if (memory)
    {
        const auto error = prepareMemory (parser, request, ru);
        if (!error.isEmpty ())
        {
            return report (json, 2, error);
        }
    }
    else if (command == "flash" && !project)
    {
        if (!parser.isSet ("file"))
        {
            return report (json, 2, "--file <image.bin|image.hex>");
        }
        request["file"] = QFileInfo (parser.value ("file")).absoluteFilePath ();
        if (parser.isSet ("address"))
        {
            request["address"] = parser.value ("address");
        }
    }
    const std::atomic_bool canceled {false};
    auto result = runJob (request, logLine, canceled);
    if (command == "read" && !request.value ("dryRun").toBool () && result.value ("ok").toBool () && parser.isSet ("file"))
    {
        saveRead (request, result, ru);
    }
    QStringList lines {result.value ("message").toString ()};
    for (const auto& key : {"arguments", "taps", "detected"})
    {
        const auto value = result.value (key);
        if (value.isArray () && !value.toArray ().isEmpty ())
        {
            lines << QString::fromUtf8 (QJsonDocument (value.toArray ()).toJson (QJsonDocument::Compact));
        }
        else if (!value.toString ().isEmpty ())
        {
            lines << value.toString ();
        }
    }
    return report (json, result.value ("ok").toBool () ? 0 : 4, lines.join ('\n'), result);
}
