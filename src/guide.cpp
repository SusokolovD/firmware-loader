/*!
 * \file guide.cpp
 * \brief Память, отладка, выбор драйверов и настройка интерфейса программатора.
 * \version 0.10.0
 * \date 2026-12-30
 */
#include "guide.h"
#include "desk.h"

#include <QDialog>
#include <QPainter>
#include <QScreen>
#include <QTabWidget>
#include <QTextBrowser>

/*!
 * \enum Figure
 * \brief Схемы действий в справочной системе.
 */
enum class Figure
{
    Sector, /*!< Сохранение неизменяемой части сектора. */
    Search, /*!< Поиск переменной по двум снимкам ОЗУ. */
    Adapter, /*!< Идентификаторы USB в диспетчере устройств. */
    Menu, /*!< Выбор драйвера через контекстное меню. */
    Recovery /*!< Переход через среду восстановления Windows. */
};

/*!
 * \brief Рисует автономную иллюстрацию с удвоенным разрешением.
 * \param figure Вид иллюстрации для открытой темы.
 * \param ru Язык подписей.
 * \return Изображение со схемой окна или диапазона памяти.
 */
static QImage
illustration (Figure figure, bool ru)
{
    QImage picture (1240, 290, QImage::Format_ARGB32_Premultiplied);
    picture.setDevicePixelRatio (2);
    picture.fill (Qt::transparent);
    QPainter painter (&picture);
    painter.setRenderHint (QPainter::Antialiasing);
    const QColor ink (UiKit::night ? "#e6eef7" : "#192c40");
    const QColor mute (UiKit::night ? "#acbdcc" : "#526980");
    const QColor fill (UiKit::night ? "#222e3c" : "#f0f4f8");
    const QColor highlight (UiKit::night ? "#12483f" : "#d3f0e9");
    const QColor accent (UiKit::night ? "#7ce6d0" : "#006456");
    const QColor panel (UiKit::night ? "#161d26" : "#ffffff");
    const auto box = [&] (QRect bounds, QColor color, int radius = 5)
    {
        painter.setBrush (color);
        painter.setPen (Qt::NoPen);
        painter.drawRoundedRect (bounds, radius, radius);
    };
    const auto text = [&] (QRect bounds, const QString& value, QColor color, bool bold = false, bool center = false)
    {
        QFont font ("Segoe UI");
        font.setPixelSize (14);
        font.setWeight (bold ? QFont::DemiBold : QFont::Normal);
        painter.setFont (font);
        painter.setPen (color);
        painter.drawText (bounds, (center ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter) | Qt::TextWordWrap, value);
    };
    box ({0, 0, 620, 145}, fill, 8);
    switch (figure)
    {
        case Figure::Sector:
        {
            text ({16, 8, 586, 28}, ru ? "STM32F405RG   /   Сектор 0   /   16 КиБ" : "STM32F405RG   /   Sector 0   /   16 KiB", ink, true);
            box ({16, 42, 144, 48}, panel);
            box ({164, 42, 144, 48}, QColor ("#007e70"));
            box ({312, 42, 292, 48}, panel);
            const QString kept = ru ? "Сохраняются" : "Preserved";
            text ({16, 42, 144, 48}, kept, mute, false, true);
            text ({164, 42, 144, 48}, ru ? "BIN · 4 КиБ" : "BIN · 4 KiB", Qt::white, true, true);
            text ({312, 42, 292, 48}, kept, mute, false, true);
            text ({16, 95, 140, 32}, "0x08000000", mute);
            text ({164, 95, 140, 32}, "0x08001000", accent, true);
            text ({312, 95, 140, 32}, "0x08002000", mute);
            text ({516, 95, 102, 32}, "0x08004000", mute);
            break;
        }
        case Figure::Search:
        {
            text ({16, 5, 588, 28}, ru ? "Поиск ОЗУ   /   Пример для uint16" : "RAM search   /   Example for uint16", ink, true);
            const QStringList actions = ru ? QStringList {"Новый поиск", "Сузить", "В наблюдение"} : QStringList {"New search", "Narrow", "Add watch"};
            const QStringList matches = ru ? QStringList {"12 совпадений", "1 совпадение", "0x20000120"} : QStringList {"12 matches", "1 match", "0x20000120"};
            for (int i = 0; i < 3; ++i)
            {
                const int x = 16 + 207 * i;
                box ({x, 38, 174, 94}, i == 2 ? highlight : panel);
                text ({x, 41, 174, 26}, actions.at (i), ink, true, true);
                if (i < 2)
                {
                    text ({x, 68, 174, 27}, (ru ? "Равно " : "Equal ") + QString::number (25 + i * 2), accent, true, true);
                    text ({x + 174, 68, 33, 27}, "→", mute, true, true);
                }
                else
                {
                    painter.setPen (QPen (accent, 2));
                    const QPolygon line {{x + 20, 86}, {x + 47, 86}, {x + 71, 72}, {x + 103, 72}, {x + 127, 81}, {x + 154, 81}};
                    painter.drawPolyline (line);
                }
                text ({x, 98, 174, 26}, matches.at (i), mute, false, true);
            }
            break;
        }
        case Figure::Adapter:
        {
            text ({16, 7, 586, 28}, ru ? "Свойства устройства   /   Сведения" : "Device properties   /   Details", ink, true);
            box ({16, 41, 588, 33}, panel);
            text ({26, 41, 550, 33}, ru ? "ИД оборудования" : "Hardware Ids", ink);
            text ({577, 41, 24, 33}, "⌄", mute);
            box ({16, 82, 588, 41}, highlight);
            text ({26, 82, 575, 41}, "USB\\VID_15BA&PID_002A&MI_00", accent, true);
            break;
        }
        case Figure::Menu:
        {
            text ({16, 3, 300, 30}, "USB Driver Tool", ink, true);
            text ({16, 33, 215, 26}, "Device Name", mute);
            text ({241, 33, 108, 26}, "Device ID", mute);
            text ({359, 33, 115, 26}, "Interface", mute);
            text ({500, 33, 105, 26}, "Driver", mute);
            box ({11, 61, 596, 29}, highlight, 2);
            text ({16, 61, 225, 29}, "Olimex ARM-USB-TINY-H", accent, true);
            text ({241, 61, 115, 29}, "15BA : 002A", accent, true);
            text ({359, 61, 32, 29}, "0", accent, true);
            text ({500, 61, 115, 29}, "FTDIBUS", accent);
            text ({16, 94, 249, 35}, ru ? "Правая кнопка мыши   →" : "Right-click the row   →", mute);
            box ({312, 87, 292, 55}, panel);
            box ({315, 90, 286, 24}, QColor ("#007e70"), 2);
            text ({323, 90, 270, 24}, "Install Libusb - WinUSB", Qt::white, true);
            text ({323, 114, 270, 24}, "Restore default driver", ink);
            break;
        }
        case Figure::Recovery:
        {
            box ({0, 0, 620, 145}, QColor ("#0d4c86"), 8);
            text ({15, 8, 585, 27}, ru ? "Среда восстановления Windows" : "Windows Recovery Environment", Qt::white, true);
            const QStringList labels = ru ? QStringList {"Поиск и устранение неисправностей", "Дополнительные параметры", "Параметры загрузки", "Перезагрузить"}
                                          : QStringList {"Troubleshoot", "Advanced options", "Startup Settings", "Restart"};
            for (int i = 0; i < labels.size (); ++i)
            {
                const int x = 14 + i * 151;
                box ({x, 43, 139, 86}, QColor ("#115ea7"), 2);
                text ({x + 7, 46, 124, 24}, "0" + QString::number (i + 1), QColor ("#a9d8ff"), true);
                text ({x + 7, 69, 125, 55}, labels.at (i), Qt::white);
            }
            break;
        }
    }
    painter.end ();
    return picture;
}

/*!
 * \brief Создаёт ссылку на выбранный раздел официальной документации.
 * \param hostPath Адрес страницы без протокола.
 * \param caption Подпись ссылки.
 * \return Ссылка HTTPS для встроенного просмотрщика.
 */
static QString
reference (const QString& hostPath, const QString& caption)
{
    QUrl url = QUrl::fromUserInput (hostPath);
    url.setScheme ("https");
    return QString ("<a href='%1'>%2</a>").arg (url.toString ().toHtmlEscaped (), caption.toHtmlEscaped ());
}

/*!
 * \brief Вставляет тему с автономным рисунком и ссылками на документацию.
 * \param tabs Контейнер тем.
 * \param ru Выбор языка иллюстрации.
 * \param caption Заголовок вкладки.
 * \param figure Схема для пояснения действий.
 * \param body Текст раздела с меткой расположения иллюстрации.
 * \param links Ссылки для самостоятельной проверки.
 */
static void
addTopic (QTabWidget* tabs, bool ru, const QString& caption, Figure figure, QString body, const QStringList& links)
{
    auto* browser = new QTextBrowser;
    browser->setAccessibleName (caption);
    browser->setOpenExternalLinks (true);
    browser->setStyleSheet ("QTextBrowser {border:none; padding: 2px;}");
    auto* document = browser->document ();
    document->setDocumentMargin (14);
    const QString accent = UiKit::night ? "#51d5c1" : "#007567";
    const QString warning = UiKit::night ? "#ffac98" : "#a6321f";
    document->setDefaultStyleSheet (
        QString ("body{font-size:14px;} h2{font-size:20px;margin-top:3px;margin-bottom:12px;} h3{margin-top:17px;font-size:15px;color:%1;} "
                 "p{margin-top:6px;margin-bottom:9px;line-height:132%;} a{color:%1;} .warning{color:%2;} .figure{margin-top:12px;margin-bottom:10px;}")
            .arg (accent, warning));
    document->addResource (QTextDocument::ImageResource, QUrl ("guide:figure"), illustration (figure, ru));
    body.replace ("@figure", "<p align='center' class='figure'><img src='guide:figure' width='620' height='145'></p>");
    browser->setHtml ("<body>" + body + "<h3>" + (ru ? "Документация" : "Documentation") + "</h3><p>" + links.join (" &nbsp; · &nbsp; ") + "</p></body>");
    tabs->addTab (browser, caption);
}

/*!
 * \brief Объясняет чтение памяти и отличия записи Flash от работы с ОЗУ.
 * \param ru Выбор языка текста.
 * \return Содержание раздела.
 */
static QString
memoryGuide (bool ru)
{
    return ru ? R"(<h2>Чтение и запись памяти</h2>
<p>Выберите плату и проверьте соединение. Укажите область, начальный адрес в HEX и число байтов. Нажмите <b>Прочитать</b>.
Сохраните исходные данные через <b>Сохранить BIN</b>. За одну операцию можно передать до 16 МиБ, включая затронутые сектора.</p>
<h3>Как изменить часть сектора</h3>
<p>Например, для записи 4 КиБ с адреса 0x08001000 выберите <b>Flash</b> и <b>Записать BIN…</b>.
Размер берётся из файла. Перед подтверждением сверьте конечный адрес и номера секторов.</p>
@figure
<p>При записи BIN в расширенном режиме программа считывает затронутые сектора целиком, заменяет нужные байты, стирает сектора Flash и записывает их заново.
Контрольное чтение охватывает и соседние байты. Границы на схеме указывают начало следующего диапазона.</p>
<p>В простом режиме при прошивке соседние данные в стираемых секторах могут быть потеряны.</p>
<p class='warning'>При обрыве связи или потере питания можно потерять весь стираемый сектор. Заранее сохраните его целиком.</p>
<h3>Байты, страницы и сравнение</h3>
<p>Двойной щелчок по байту изменяет локальный буфер. <b>Записать буфер</b> переносит его в память.
<b>Сравнить</b> сверяет память с выбранным BIN и сообщает адрес первого отличия.</p>
<p><b>Страницы…</b> задаёт диапазон от первой до последней страницы включительно. Нумерация начинается с нуля.
<b>Стереть…</b> работает только с целыми секторами. После записи Flash или стирания ядро остаётся остановленным.</p>
<p>У SmartFusion A2F укажите доступный приложению размер eNVM по проекту Libero без страниц конфигурации MSS.
Запись идёт страницами по 128 байт. Отдельное стирание недоступно.</p>
<h3>ОЗУ и весь диапазон адресов</h3>
<p>В ОЗУ запись идёт без сброса. После успешного обмена ранее работавшее ядро продолжает выполнение.
Не перезаписывайте стек и активные данные. После сброса программа может заново инициализировать ОЗУ.</p>
<p>Для произвольного адреса доступны чтение и сравнение. Сверьтесь с картой памяти МК.
Чтение регистров периферии может сбросить флаги или извлечь данные из очереди.</p>)"
              : R"(<h2>Reading and writing memory</h2>
<p>Select a board and check the connection. Choose a region, hexadecimal start address and byte count. Click <b>Read</b>.
Use <b>Save BIN</b> to back up the original data. One transfer can cover up to 16 MiB including the affected sectors.</p>
<h3>Changing part of a sector</h3>
<p>For example, to write 4 KiB at 0x08001000, select <b>Flash</b> and <b>Write BIN…</b>.
The file determines the length. Check the end address and sector numbers before confirming.</p>
@figure
<p>In advanced mode, a BIN write reads the affected sectors in full, replaces the selected bytes, erases the flash sectors and writes them back.
Readback also checks the preserved bytes. Each boundary shown above starts the next range.</p>
<p>Programming in simple mode may erase adjacent data in the affected sectors.</p>
<p class='warning'>Loss of power or connection may destroy an entire sector. Save a full backup of that sector before writing.</p>
<h3>Bytes, pages and comparison</h3>
<p>Double-click a byte to edit the local buffer. <b>Write buffer</b> transfers it to the target.
<b>Compare</b> checks memory against a BIN file and reports the first mismatch address.</p>
<p><b>Pages…</b> selects a range from the first through the last page, inclusive. Numbering starts at zero.
<b>Erase…</b> only accepts whole sectors. Flash writes and erases leave the core halted.</p>
<p>For SmartFusion A2F, enter the available eNVM size from the Libero project, excluding the MSS configuration pages.
Writes use 128-byte pages. Separate erase is unavailable.</p>
<h3>RAM and address space</h3>
<p>Writes to RAM do not reset the processor. A previously running core resumes after a successful transfer.
Avoid overwriting the stack or active data. The application may reinitialize RAM on reset.</p>
<p>Arbitrary addresses allow read and compare only. Consult the MCU memory map first.
Reading peripheral registers can clear flags or remove data from a queue.</p>)";
}

/*!
 * \brief Объясняет подключение без ELF, поиск переменных и перехват исключений.
 * \param ru Выбор языка текста.
 * \return Содержание раздела отладки.
 */
static QString
debugGuide (bool ru)
{
    return ru ? R"(<h2>Отладка Cortex-M</h2>
<p>Выберите плату, программатор, SWD или JTAG и откройте <b>Отладка → Подключить</b>.
Firmware Loader запускает OpenOCD и проверяет МК без команды сброса. Образ прошивки не требуется.
Возможность чтения на работающем ядре зависит от МК, программатора и сборки OpenOCD.</p>
<h3>Символы ELF и сверка прошивки</h3>
<p>Перетащите ELF на окно или выберите <b>ELF → Открыть ELF</b>. Символы берутся из ARM ELF32 той же сборки.
Двойной щелчок по функции на остановленном ядре открывает инструкции. Для переменной выберите тип в наблюдении.
Кнопка <b>Сверить с платой</b> сравнивает загружаемые байты по физическим адресам Flash без стирания, записи и сброса.
Знак «?» означает, что полное совпадение не подтверждено. «!» требует проверки файла или версии прошивки.
При расхождении символы ELF отключаются. Привязка сохраняется отдельно для каждой платы.</p>
<h3>Заполнение карты контроллера</h3>
<p>В настройках микроконтроллера откройте <b>Карта памяти → Из CFG</b> или <b>С платы</b>.
Сверьте предложенные адреса и сектора и перенесите данные в редактор. Команда «С платы» запускает OpenOCD с выбранным CFG.
Используйте доверенные скрипты. Неизвестные участки ОЗУ уточните по документации микроконтроллера.</p>
<p class='warning'>Остановка ядра меняет работу устройства. Сначала убедитесь, что остановка допустима.
Если плата должна продолжать выполнение после отладки, нажмите <b>Пуск</b>, затем <b>Отключить</b>.
Снятие аппаратных точек может кратковременно остановить ядро.</p>
<h3>Как найти переменную, если известны только её значения</h3>
<p>В разделе <b>Поиск ОЗУ</b> выберите банк, диапазон до 1 МиБ и тип данных.
Если тип неизвестен, оставьте <b>Все типы</b>. На схеме показан пример с условными адресом и числом совпадений.</p>
@figure
<p>При показании 25 выберите <b>Равно</b>, введите 25 и нажмите <b>Новый поиск</b>.
Когда показание изменится на 27, введите 27 и нажмите <b>Сузить</b>. Повторяйте с новыми значениями.
Если известно только направление изменения, выберите <b>Все значения</b>, а на следующем шаге <b>Возросло</b> или <b>Уменьшилось</b>.</p>
<p>Выберите строку и нажмите <b>В наблюдение</b>. На вкладке <b>Наблюдение</b> включите <b>Опрос</b> и выберите переменную для графика.
Адрес также можно ввести вручную или загрузить символы из <b>MAP</b> той же сборки прошивки. Выберите тип самостоятельно.
Кнопка <b>CSV</b> сохраняет до 4096 последних отсчётов каждой переменной.</p>
<p>Настройте условие и нажмите <b>Применить</b>. Флажок <b>Остановить ядро</b> запрашивает остановку при срабатывании на очередном отсчёте.
Краткий импульс между чтениями может остаться незамеченным. Чтобы поймать саму запись процессора в ОЗУ, нажмите <b>Пауза</b>,
выберите выровненный адрес, нажмите <b>Точка записи</b> и затем <b>Пуск</b>.</p>
<h3>Инструкции, стек и HardFault</h3>
<p>На Cortex-M3 и M4 откройте <b>Диагностика</b>, чтобы проверить активное исключение и флаги SCB без остановки.
Снимок обновляется при подключении, открытии раздела и по кнопке <b>Обновить</b>.
Флаги прошлых ошибок могут сохраняться. Текущий обработчик показывает поле VECTACTIVE.</p>
<p>В комплектных профилях STM32F1/F4 с xPack и Espressif подключение отладчика не включает заморозку watchdog.
Учитывайте риск сброса платы при остановке ядра. При валидном кадре программа проверяет, совпадает ли адрес прямого вызова BL перед возвратом с PC.</p>
<p>Нажмите <b>Пауза</b> и откройте <b>Ядро</b>. Двойной щелчок по инструкции устанавливает или снимает аппаратную точку.
<b>Шаг</b> выполняет одну инструкцию. <b>Сброс</b> после подтверждения перезапускает МК с остановкой.
Фильтр <b>Возвраты</b> показывает возможные адреса возврата в стеке. Обычные данные могут выглядеть как адреса.</p>
<p>Чтобы поймать повторяющийся сбой, на остановленном ядре выберите <b>Точки → Перехват HardFault</b> и нажмите <b>Пуск</b>.
При остановке откройте <b>Диагностика</b>. Сверьте причину, сохранённый PC и достоверность кадра исключения.
При отложенной ошибке шины сохранённый PC может указывать за пределы вызвавшей сбой инструкции.</p>
<p>На старых ST-Link с HLA перехват занимает аппаратную точку на входе в обработчик. Если несколько исключений используют
один обработчик, проверьте активное исключение. После переноса таблицы векторов установите перехват заново.</p>
<h3>Периферия и сравнение плат</h3>
<p>На STM32F405 и F407 откройте <b>Периферия</b> и нажмите <b>Обновить</b>. Для расчёта частот от HSE укажите частоту генератора платы в Гц.
Для своего МК нажмите <b>Открыть SVD</b>. Проверьте по документации, какие регистры допустимо читать, и добавьте их через <b>В опрос</b>.</p>
<p class='warning'>Чтение некоторых регистров сбрасывает флаги или извлекает данные из FIFO. Перед изменением регистра,
поля или значения ОЗУ остановите ядро и проверьте адрес и значение в окне подтверждения.</p>
<p>В разделе <b>Сравнение</b> выберите источником эталона эту плату или другую плату той же модели на отдельном программаторе.
При необходимости включите <b>SHA-256 Flash</b> для обоих снимков. Нажмите <b>Снять эталон</b>, затем <b>Сравнить</b>.
Снимите отметки у меняющихся полей и включите <b>Только различия</b>. После отключения сохраните проект вместе с эталоном.</p>)"
              : R"(<h2>Debugging Cortex-M</h2>
<p>Select the board, probe and SWD or JTAG, then choose <b>Debug → Attach</b>.
Firmware Loader starts OpenOCD and checks the target without issuing a reset command. No firmware image is required.
Reading memory while the core runs depends on the target, probe and OpenOCD build.</p>
<h3>ELF symbols and firmware verification</h3>
<p>Drop an ARM ELF32 file from the same build or use <b>ELF → Open ELF</b>. Double-click a function while halted to open its code,
or a variable to choose a watch type. <b>Compare with board</b> reads the loadable bytes at their physical flash addresses.
The check never writes, erases or resets. A question mark means the full image has not been verified. An exclamation mark
indicates a problem with the file or a mismatch. Mismatched symbols are disabled. The project saves the file reference per board.</p>
<h3>Memory map import</h3>
<p>In the target settings use <b>Memory map → From CFG</b> or <b>From board</b>. Review the addresses and sectors before
applying them to the editor. Board detection runs OpenOCD with the selected configuration. Only use trusted scripts.
Check the device documentation for missing RAM regions.</p>
<p class='warning'>Halting the core changes device behavior. Check that it is safe to pause.
To leave the application running, click <b>Run</b> before <b>Detach</b>. Removing hardware breakpoints can briefly halt the core.</p>
<h3>Finding a variable by its values</h3>
<p>In <b>RAM search</b>, choose a RAM bank, a range up to 1 MiB and a data type.
Choose <b>All types</b> if the type is unknown. The address and match counts below are examples.</p>
@figure
<p>When the device displays 25, choose <b>Equal</b>, enter 25 and click <b>New search</b>.
When the reading changes to 27, enter 27 and click <b>Narrow</b>. Repeat as the reading changes.
If you only know the direction of change, start with <b>Any value</b> and then use <b>Increased</b> or <b>Decreased</b>.</p>
<p>Select a result and click <b>Add watch</b>. In <b>Watch</b>, enable <b>Poll</b> and select a variable to plot.
You can also enter an address or load <b>MAP</b> symbols from the matching firmware build. Select the data type yourself.
Click <b>CSV</b> to save up to 4096 recent samples per variable.</p>
<p>Choose a condition and click <b>Apply</b>. <b>Halt core</b> requests a halt when a sample triggers the condition.
Polling can miss short changes. To catch a CPU write to RAM, click <b>Halt</b>, select an aligned address,
click <b>Watchpoint</b> and then <b>Run</b>.</p>
<h3>Instructions, stack and HardFault</h3>
<p>On Cortex-M3 and M4, open <b>Faults</b> to check the current exception and SCB flags without halting.
The snapshot updates on attach, when you open this page or click <b>Refresh</b>.
Flags may persist after previous faults. VECTACTIVE identifies the current handler.</p>
<p>For bundled STM32F1/F4 profiles on xPack and Espressif, attaching does not enable watchdog freeze.
The watchdog may reset the board when halted. For a valid frame the debugger checks whether a direct BL before the return address targets the stacked PC.</p>
<p>Click <b>Halt</b> and open <b>Core</b>. Double-click an instruction to toggle a hardware breakpoint.
<b>Step</b> executes a single instruction. <b>Reset</b> asks for confirmation, resets the MCU and halts the core.
The <b>Returns</b> filter shows possible return addresses on the stack. Ordinary data can look like addresses.</p>
<p>To catch a recurring crash, halt the core, enable <b>Breakpoints → Catch HardFault</b> and click <b>Run</b>.
When the core stops, open <b>Faults</b>. Check the fault flags, stacked PC and exception frame confidence.
With an imprecise bus fault, the stacked PC may point beyond the failing instruction.</p>
<p>On older ST-Link probes using HLA, this uses a hardware breakpoint at the handler entry.
Check the active exception if several exceptions share one handler. Reapply the breakpoint if the vector table moves.</p>
<h3>Peripherals and board comparison</h3>
<p>On STM32F405 and F407, open <b>Peripherals</b> and click <b>Refresh</b>. Enter the board oscillator frequency in Hz for HSE-based clocks.
For a custom MCU, click <b>Open SVD</b>. Check the reference manual before adding registers to periodic reads with <b>Watch</b>.</p>
<p class='warning'>Reading some registers clears flags or removes data from a FIFO. Before changing a register, field or RAM value,
halt the core and check the address and value in the confirmation dialog.</p>
<p>In <b>Compare</b>, use the current board or another board of the same model on a separate probe as the reference.
Optionally enable <b>SHA-256 Flash</b> for both snapshots. Click <b>Set reference</b> and then <b>Compare</b>.
Uncheck fields that change during normal operation and select <b>Differences only</b>. Detach and save the project to keep the reference.</p>)";
}

/*!
 * \brief Описывает выбор драйвера с учётом модели адаптера.
 * \param ru Выбор языка текста.
 * \return Содержание раздела.
 */
static QString
driversGuide (bool ru)
{
    return ru ? R"(<h2>Какой драйвер нужен в Windows 10 и 11</h2>
<p>Сначала проверьте соединение без замены драйвера. Windows часто назначает WinUSB автоматически.
Библиотека libusb используется программой на ПК. Она не требует установки отдельного системного драйвера для каждого МК.</p>
<h3>Как опознать интерфейс</h3>
<p>Нажмите Win + X и откройте <b>Диспетчер устройств</b>. Отключите и подключите программатор, чтобы найти его запись.
Откройте <b>Свойства → Сведения → ИД оборудования</b>. Запишите идентификаторы, поставщика и версию действующего драйвера.</p>
@figure
<p>Пример для Olimex ARM-USB-TINY-H. VID определяет производителя, PID обозначает устройство, MI_00 — интерфейс 0.
При наличии нескольких экземпляров дополнительно проверьте серийный номер и USB-порт.</p>
<h3>Выбор по модели</h3>
<p><b>ST-Link.</b> Начните с подписанного пакета STSW-LINK009 от ST. Сохраните драйверы ST Bridge и виртуального COM-порта.</p>
<p><b>J-Link.</b> Современные модели обычно используют WinUSB. Проверьте настройку в J-Link Configurator.
Принудительная замена драйвера на старом адаптере может нарушить работу утилит SEGGER.</p>
<p><b>Olimex ARM-USB-TINY-H.</b> Для OpenOCD на базе libusb проверьте привязку WinUSB к каналу A для JTAG.
Если смена необходима, см. вкладку USB Driver Tool.</p>
<p><b>FlashPro 4/5.</b> Установите штатный пакет Microchip до подключения программатора.
Для поставляемой сборки SoftConsole проверьте доступность fpServer. Сохраните штатный драйвер FlashPro.</p>)"
              : R"(<h2>Choosing a driver on Windows 10 and 11</h2>
<p>Try connecting before changing drivers. Windows often assigns WinUSB automatically.
The libusb library runs on the PC. You do not need a separate system driver for each MCU.</p>
<h3>Identify the interface</h3>
<p>Press Win + X and open <b>Device Manager</b>. Unplug and reconnect the probe to identify its entry.
Open <b>Properties → Details → Hardware Ids</b>. Record the IDs, current driver provider and version.</p>
@figure
<p>This example shows an Olimex ARM-USB-TINY-H. VID identifies the vendor, PID the product and MI_00 interface 0.
If several probes are present, also check the serial number and USB port.</p>
<h3>Choose by model</h3>
<p><b>ST-Link.</b> Start with the signed STSW-LINK009 package from ST. Keep the ST Bridge and virtual COM port drivers.</p>
<p><b>J-Link.</b> Recent models usually use WinUSB. Check the setting in J-Link Configurator.
Forcing a different driver on older probes can prevent SEGGER tools from connecting.</p>
<p><b>Olimex ARM-USB-TINY-H.</b> With libusb-based OpenOCD, check the WinUSB binding for JTAG channel A.
If a change is needed, see the USB Driver Tool tab.</p>
<p><b>FlashPro 4/5.</b> Install the Microchip package before connecting the programmer.
The bundled SoftConsole build needs access to fpServer. Keep the FlashPro driver.</p>)";
}

/*!
 * \brief Показывает последовательность выбора и восстановления драйвера.
 * \param ru Выбор языка текста.
 * \return Содержание раздела.
 */
static QString
toolGuide (bool ru)
{
    return ru ? R"(<h2>USB Driver Tool 2.1</h2>
<p>Меняйте драйвер только при подтверждённой несовместимости. Сначала найдите подписанный пакет производителя.
Сообщение OpenOCD о занятом адаптере может означать, что с ним работает отладчик. Закройте IDE и другие сеансы OpenOCD.</p>
<h3>1. Проверьте выбранное устройство</h3>
<p>Оставьте подключённым один программатор. После проверки происхождения утилиты откройте <b>UsbDriverTool\UsbDriverTool.exe</b>
из папки с комплектом драйверов. Подпапки с driver.xml должны оставаться рядом с программой.</p>
<p>Сравните <b>Device ID</b> и <b>Interface</b> с данными диспетчера устройств. На схеме показан пример для интерфейса JTAG.</p>
@figure
<h3>2. Назначьте драйвер</h3>
<p>Щёлкните правой кнопкой по строке отладочного интерфейса. Для показанного случая выберите <b>Install Libusb - WinUSB</b>.
В комплекте также есть отдельный вариант WinUSB. Устанавливайте только один подходящий пакет.
Проверьте издателя и сведения о драйвере до подтверждения запроса Windows.</p>
<p class='warning'>Не меняйте драйвер родительского составного устройства, USB-концентратора, UART или другого интерфейса.
Временный сертификат утилиты не подтверждает происхождение пакета. При сомнении отмените установку.</p>
<h3>3. Проверьте связь и при необходимости верните драйвер</h3>
<p>Переподключите адаптер, убедитесь в отсутствии предупреждений Windows и проверьте соединение с платой без записи.
Если прежнее ПО перестало работать, выберите <b>Restore default driver</b> для той же строки, когда пункт доступен.
Если исходная версия не восстановилась, переустановите подписанный пакет изготовителя.</p>)"
              : R"(<h2>USB Driver Tool 2.1</h2>
<p>Change the binding only for a confirmed driver mismatch. Look for a signed vendor package first.
A busy probe may already be in use by a debugger. Close the IDE and other OpenOCD sessions.</p>
<h3>1. Confirm the selected device</h3>
<p>Leave only one probe connected. After checking the tool's origin, open <b>UsbDriverTool\UsbDriverTool.exe</b>
from the driver kit. Keep its subfolders containing driver.xml with the executable.</p>
<p>Match <b>Device ID</b> and <b>Interface</b> to Device Manager. The diagram shows an example JTAG interface.</p>
@figure
<h3>2. Assign a driver</h3>
<p>Right-click the debug interface row. In this example select <b>Install Libusb - WinUSB</b>.
The kit also has a separate WinUSB option. Install just one appropriate package.
Check the publisher and driver details before accepting the Windows prompt.</p>
<p class='warning'>Leave the composite parent, USB hub, UART and other interfaces unchanged.
A temporary certificate generated by the tool does not prove package origin. Cancel if unsure.</p>
<h3>3. Test the connection and restore the previous driver if needed</h3>
<p>Reconnect the probe, check Windows for warnings and test the connection without writing.
If the original software stops working, select <b>Restore default driver</b> for the same row if available.
If the original version is not restored, reinstall the signed vendor package.</p>)";
}

/*!
 * \brief Описывает разовый диагностический режим и его ограничения.
 * \param ru Выбор языка текста.
 * \return Содержание раздела.
 */
static QString
startupGuide (bool ru)
{
    return ru ? R"(<h2>Если Windows отклоняет подпись</h2>
<p>Для обычной установки WinUSB особая загрузка не нужна. Проверьте подпись пакета и запросите актуальную подписанную версию у изготовителя.</p>
<p class='warning'>Ослабление проверки подписи позволяет установить потенциально опасный драйвер с доступом к ядру Windows.
Разовая диагностика допустима только для проверенного пакета по инструкции изготовителя с разрешения администратора.
Для неизвестного пакета прекратите установку.</p>
<h3>Вход в среду восстановления</h3>
<p>Сохраните работу. При включённом BitLocker заранее подготовьте ключ восстановления. Удерживайте Shift при выборе
<b>Пуск → Питание → Перезагрузка</b>. Можно также открыть параметры восстановления.</p>
<p><b>Windows 11</b> &nbsp; Параметры → Система → Восстановление.<br>
<b>Windows 10</b> &nbsp; Параметры → Обновление и безопасность → Восстановление.</p>
<p>В разделе <b>Особые варианты загрузки</b> выберите перезагрузку. Далее пройдите указанные на схеме шаги.</p>
@figure
<h3>Только для одной загрузки</h3>
<p>После перезагрузки проверьте название пункта <b>Отключить обязательную проверку подписи драйверов</b>.
Обычно это <b>7</b> или <b>F7</b>. Для обычной загрузки нажмите Enter.</p>
<p>Завершив диагностику, перезагрузитесь в обычном режиме и проверьте устройство. Если Windows снова блокирует пакет,
обратитесь к поставщику. Сохраните Secure Boot и постоянную проверку подписей включёнными.</p>)"
              : R"(<h2>If Windows rejects the signature</h2>
<p>Normal WinUSB installation needs no special boot mode. Check the package signature and request a current signed release from the vendor.</p>
<p class='warning'>Relaxing signature enforcement can allow an unsafe driver to gain access to the Windows kernel.
Use one-time diagnostics only for a verified package when instructed by the vendor and approved by your administrator.
Stop installation if the package is unknown.</p>
<h3>Open Windows Recovery Environment</h3>
<p>Save your work. If BitLocker is enabled, have the recovery key ready. Hold Shift while choosing
<b>Start → Power → Restart</b>. You can also use Recovery in Settings.</p>
<p><b>Windows 11</b> &nbsp; Settings → System → Recovery.<br>
<b>Windows 10</b> &nbsp; Settings → Update &amp; Security → Recovery.</p>
<p>Under <b>Advanced startup</b>, choose Restart now. Then follow the steps shown below.</p>
@figure
<h3>One boot only</h3>
<p>After restarting, check for <b>Disable Driver Signature Enforcement</b>.
Usually this is <b>7</b> or <b>F7</b>. Press Enter to boot normally.</p>
<p>After diagnostics, restart normally and check the device. If Windows blocks the package again,
contact the vendor. Keep Secure Boot and permanent signature enforcement enabled.</p>)";
}

void
showGuide (QWidget* parent, bool ru)
{
    auto* modes = parent ? parent->findChild<QTabWidget*> ("modes") : nullptr;
    const bool debugging = modes && modes->currentWidget () && modes->currentWidget ()->findChild<QTabWidget*> ("debugTools");
    const auto selectDebug = [debugging] (QTabWidget* topics)
    {
        if (debugging && topics)
        {
            if (auto* page = topics->findChild<QTextBrowser*> ("debugGuide"))
            {
                topics->setCurrentWidget (page);
            }
        }
    };
    if (parent)
    {
        auto* current = parent->findChild<QDialog*> ("loaderGuide", Qt::FindDirectChildrenOnly);
        if (current && current->isVisible ())
        {
            if (current->property ("ru").toBool () == ru && current->property ("night").toBool () == UiKit::night)
            {
                selectDebug (current->findChild<QTabWidget*> ("guideTopics"));
                current->showNormal ();
                current->raise ();
                current->activateWindow ();
                return;
            }
            current->close ();
        }
    }
    auto* dialog = new QDialog (parent);
    dialog->setObjectName ("loaderGuide");
    dialog->setProperty ("ru", ru);
    dialog->setProperty ("night", UiKit::night);
    dialog->setAttribute (Qt::WA_DeleteOnClose);
    dialog->setWindowTitle (ru ? "Справка Firmware Loader" : "Firmware Loader Help");
    dialog->setWindowIcon (UiKit::glyph ("help"));
    auto* layout = new QVBoxLayout (dialog);
    layout->setContentsMargins (14, 8, 14, 14);
    auto* tabs = new QTabWidget;
    tabs->setObjectName ("guideTopics");
    tabs->setDocumentMode (true);
    layout->addWidget (tabs);
    addTopic (
        tabs, ru, ru ? "Память" : "Memory", Figure::Sector, memoryGuide (ru),
        {reference ("openocd.org/doc/html/Flash-Commands.html", "OpenOCD Flash"), reference ("openocd.org/doc/html/General-Commands.html", "OpenOCD Target")});
    addTopic (tabs, ru, ru ? "Отладка" : "Debug", Figure::Search, debugGuide (ru),
              {reference ("openocd.org/doc/html/General-Commands.html", "OpenOCD"),
               reference ("openocd.org/doc/html/Architecture-and-Core-Commands.html", "Vector Catch"),
               reference ("arm-software.github.io/CMSIS_5/SVD/html/elem_registers.html", "CMSIS-SVD")});
    tabs->widget (tabs->count () - 1)->setObjectName ("debugGuide");
    selectDebug (tabs);
    addTopic (tabs, ru, ru ? "Драйверы USB" : "USB drivers", Figure::Adapter, driversGuide (ru),
              {reference ("www.st.com/en/development-tools/stsw-link009.html", "ST"), reference ("kb.segger.com/J-Link_WinUSB_driver_selection", "SEGGER"),
               reference ("www.olimex.com/Products/ARM/JTAG/ARM-USB-TINY-H/", "Olimex"),
               reference ("www.microchip.com/en-us/development-tool/FLASHPRO5", "Microchip")});
    addTopic (tabs, ru, "USB Driver Tool", Figure::Menu, toolGuide (ru),
              {reference ("visualgdb.com/UsbDriverTool/", "Sysprogs"),
               reference ("learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/automatic-installation-of-winusb", "Microsoft WinUSB")});
    addTopic (tabs, ru, ru ? "Параметры загрузки" : "Startup settings", Figure::Recovery, startupGuide (ru),
              {reference ("support.microsoft.com/en-us/windows/experience/backup-recovery/windows-recovery-environment", "Windows RE"),
               reference ("support.microsoft.com/en-us/windows/experience/startup-boot/windows-startup-settings", "Microsoft Startup Settings")});
    auto* close = UiKit::button (ru ? "Закрыть" : "Close");
    layout->addWidget (close, 0, Qt::AlignRight);
    QObject::connect (close, &QPushButton::clicked, dialog, &QDialog::close);
    dialog->resize (QSize (780, 710).boundedTo (dialog->screen ()->availableGeometry ().size () - QSize (48, 86)));
    dialog->show ();
}
