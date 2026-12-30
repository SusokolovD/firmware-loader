/*!
 * \file DebugPane.java
 * \brief Мобильная вкладка отладки, наблюдения, диагностики и сверки ELF.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Spinner;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONException;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import static io.github.susokolovd.firmwareloader.DebugData.hex;

/*! \brief Экран отладки USB OTG с явными командами управления и локальным разбором символов. */
final class DebugPane extends DebugUi
{
    private static final String[] PAGES =
        {"Ядро", "Код Thumb", "Стек", "Точки", "Диагностика", "Наблюдение", "Поиск ОЗУ", "Периферия", "Сравнение", "ELF и MAP"};
    private static final String[] OPERATIONS = {"Пауза", "Шаг", "Пуск", "Сброс"};
    private static final ExecutorService PARSER = Executors.newSingleThreadExecutor();
    private final Handler timer = new Handler(Looper.getMainLooper());
    private final LinearLayout root;
    private final LinearLayout body;
    private final TextView state;
    private final Button section;
    private final SharedPreferences settings;
    private final List<DebugWatch> watches = new ArrayList<>();
    private int page;
    private int generation;
    private String device;
    private CortexDebug cpu;
    private CortexPoints points = new CortexPoints();
    private CortexFault fault;
    private ElfImage image;
    private ElfImage.Check check;
    private DebugSvd svd;
    private DebugPeripheral current;
    private DebugPeripheral reference;
    private DebugPeripheral comparison;
    private boolean changesOnly = true;
    private boolean hash;
    private int hse;
    private String peripheralReading;
    private int address;
    private String code;
    private String stack;
    private boolean returns;
    private int watchIndex;
    private int watchType = 4;
    private int watchAddress;
    private DebugUiGraph plot;
    private TextView latest;
    private Button pollButton;
    private int pollGeneration;
    private boolean polling;
    private boolean loading;
    private DebugData.Search search;
    private int searchMode;
    private String searchThreshold = "0";

    /*! \brief Создать экран без обращения к плате. */
    DebugPane(Activity activity, DebugHost host)
    {
        super(activity, host);
        settings = activity.getSharedPreferences("debug", Context.MODE_PRIVATE);
        root = group(null, false);
        LinearLayout row = group(root, true);
        section = button(row, "Ядро  ▾", false, () -> choose("Раздел отладки", PAGES, this::open));
        button(row, "Состояние", false, this::refresh);
        state = text(root, "Ядро ещё не опрошено.", false);
        state.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        LinearLayout controls = group(root, true);
        for (int i = 0; i < OPERATIONS.length; ++i)
        {
            final int operation = i;
            Button control = button(controls, OPERATIONS[i], false, () -> control(operation));
            if (i == 3)
            {
                control.setTextColor(activity.getColor(R.color.warning));
            }
        }
        body = group(root, false);
        root.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener()
        {
            @Override
            public void onViewAttachedToWindow(View view)
            {
                ensureDevice();
            }

            @Override
            public void onViewDetachedFromWindow(View view)
            {
                stopPolling();
            }
        });
    }

    /*! \return Содержимое для внешней прокрутки приложения. */
    View view()
    {
        ensureDevice();
        return root;
    }

    /*! \return Следует ли предупредить о неснятых точках до смены устройства. */
    boolean hasPoints()
    {
        return !points.items().isEmpty();
    }

    /*! \brief До изменения Flash исключить устаревшие снимки и символы, сохранив точки, наблюдения и эталон. */
    void invalidateFlash()
    {
        image = null;
        check = null;
        invalidateRam();
    }

    /*! \brief После внешней правки ОЗУ проверить значения переменных заново, сохранив загруженные символы. */
    void invalidateRam()
    {
        ++generation;
        stopPolling();
        loading = false;
        cpu = null;
        code = null;
        stack = null;
        fault = null;
        current = null;
        comparison = null;
        peripheralReading = null;
        search = null;
        for (DebugWatch watch : watches)
        {
            watch.fresh = false;
        }
        if (device != null)
        {
            show();
        }
    }

    /*! \brief Сбросить снимки и прекратить опрос без скрытых операций на контроллере. */
    void clear()
    {
        ++generation;
        stopPolling();
        device = null;
        cpu = null;
        points = new CortexPoints();
        fault = null;
        image = null;
        check = null;
        loading = false;
        svd = null;
        current = null;
        comparison = null;
        reference = null;
        peripheralReading = null;
        code = null;
        stack = null;
        search = null;
        watchIndex = 0;
        watchType = 4;
        watches.clear();
        hash = false;
        searchMode = 0;
        searchThreshold = "0";
        hse = 0;
        page = 0;
        state.setText("Ядро ещё не опрошено.");
        section.setText("Ядро  ▾");
        body.removeAllViews();
        if (root.isAttachedToWindow())
        {
            root.post(this::ensureDevice);
        }
    }

    /*! \brief Зафиксировать карту до фонового запроса. */
    private DebugData map()
    {
        return new DebugData(host.targetId(), host.flashBase(), host.flashSize(), host.ramBase(), host.ramSize());
    }

    /*! \brief Загружать настройки только при смене платы. */
    private void ensureDevice()
    {
        String key = host.deviceKey();
        if (key == null || key.equals(device))
        {
            return;
        }
        if (device != null)
        {
            clear();
        }
        device = key;
        address = host.flashBase();
        watchAddress = host.ramBase();
        hse = settings.getInt(key + ".hse", 0);
        try
        {
            JSONArray entries = new JSONArray(settings.getString(key + ".watches", "[]"));
            for (int i = 0; i < Math.min(entries.length(), DebugWatch.MAX_WATCHES); ++i)
            {
                JSONArray row = entries.getJSONArray(i);
                DebugWatch watch = new DebugWatch(map(), row.getInt(0), row.getInt(1));
                watch.condition = row.getInt(2);
                watch.threshold = row.getInt(3);
                if (watch.condition >= -1 && watch.condition < DebugData.CONDITIONS.length)
                {
                    watches.add(watch);
                }
            }
        }
        catch (JSONException | IOException ignored)
        {
            /* При изменении карты не выполнять обращения по старым адресам. */
            watches.clear();
        }
        show();
    }

    /*! \brief Сохранять конфигурацию наблюдения локально. Отсчёты и прошивка в настройки не попадают. */
    private void persist()
    {
        JSONArray array = new JSONArray();
        for (DebugWatch watch : watches)
        {
            array.put(new JSONArray().put(watch.address).put(watch.type).put(watch.condition).put(watch.threshold));
        }
        settings.edit().putString(device + ".watches", array.toString()).putInt(device + ".hse", hse).apply();
    }

    /*! \brief Переключить страницу и прекратить необязательные повторные чтения. */
    private void open(int index)
    {
        stopPolling();
        page = index;
        show();
    }

    /*! \brief Перестроить текущий раздел из последнего снимка без чтения оборудования. */
    private void show()
    {
        section.setText(PAGES[page] + "  ▾");
        state.setText(cpu == null ? "Для снимка ядра нажмите «Состояние»." : cpu.summary());
        state.setTextColor(activity.getColor(cpu != null && cpu.halted() ? R.color.warning : R.color.muted));
        body.removeAllViews();
        switch (page)
        {
            case 0:
                corePage();
                break;
            case 1:
                codePage();
                break;
            case 2:
                stackPage();
                break;
            case 3:
                pointsPage();
                break;
            case 4:
                faultPage();
                break;
            case 5:
                watchPage();
                break;
            case 6:
                searchPage();
                break;
            case 7:
                peripheralPage();
                break;
            case 8:
                comparePage();
                break;
            default:
                symbolsPage();
                break;
        }
    }

    /*! \brief Передать операцию в единую очередь хоста, исключая результаты прежней сессии. */
    private <T> void execute(String title, DebugHost.Task<T> task, DebugHost.Done<T> done)
    {
        stopPolling();
        int token = generation;
        host.execute(title, task, value ->
        {
            if (token == generation)
            {
                done.accept(value);
            }
        });
    }

    /*! \brief Обновить регистры без команды halt. */
    private void refresh()
    {
        execute("Состояние ядра", link -> new CortexDebug(link, true), this::updated);
    }

    /*! \brief Сбросить зависимые снимки после изменения состояния процессора. */
    private void updated(CortexDebug snapshot)
    {
        cpu = snapshot;
        fault = null;
        code = null;
        stack = null;
        if (cpu != null && cpu.registers != null)
        {
            address = cpu.registers[15] & ~1;
        }
        show();
    }

    /*! \brief Управление ядром требует явного действия. Перед остановкой учитывается риск watchdog. */
    private void control(int operation)
    {
        stopPolling();
        String[] warnings =
        {
            "Остановить ядро? Работа периферии и watchdog может продолжиться. Перед отключением выберите «Пуск».",
            "Выполнить одну инструкцию на остановленном ядре? Она может изменить состояние оборудования.",
            "Продолжить выполнение программы на плате?",
            "Перезапустить контроллер через SYSRESETREQ? Текущее состояние программы будет потеряно."
        };
        int token = generation;
        host.confirm(OPERATIONS[operation], warnings[operation], () ->
        {
            if (token != generation)
            {
                return;
            }
            updated(null);
            execute(OPERATIONS[operation], link ->
            {
                CortexDebug.checkCore(link);
                switch (operation)
                {
                    case 0:
                        CpuControl.halt(link);
                        break;
                    case 1:
                        CpuControl.step(link);
                        break;
                    case 2:
                        CpuControl.resume(link);
                        break;
                    default:
                        CpuControl.reset(link);
                        return null;
                }
                try
                {
                    return new CortexDebug(link, true);
                }
                catch (IOException error)
                {
                    throw new IOException("Команда выполнена. Не удалось повторно прочитать состояние ядра. " + error.getMessage(), error);
                }
            }, value ->
            {
                updated(value);
                if (operation == 3)
                {
                    host.message("Запрос сброса отправлен. Обновите состояние ядра.");
                }
            });
        });
    }

    /*! \return Символы до первой обнаруженной ошибки сопоставления ELF. */
    private ElfImage symbols()
    {
        return check != null && check.mismatch ? null : image;
    }

    /*! \brief Состояние, доступ к основным разделам и изменение регистров. */
    private void corePage()
    {
        text(body, "Регистры Cortex-M", true);
        if (cpu == null)
        {
            text(body, "«Состояние» читает системные регистры без паузы. Для PC, SP, LR и R0…R12 остановите ядро.", false);
        }
        else
        {
            result(body, cpu.format(symbols()));
        }
        LinearLayout first = group(body, true);
        button(first, "Код Thumb", false, () -> open(1));
        button(first, "Стек", false, () -> open(2));
        LinearLayout second = group(body, true);
        button(second, "Точки", false, () -> open(3));
        button(second, "Диагностика", false, () -> open(4));
        LinearLayout third = group(body, true);
        button(third, "Наблюдение", false, () -> open(5));
        button(third, "Поиск ОЗУ", false, () -> open(6));
        LinearLayout fourth = group(body, true);
        button(fourth, "Периферия", false, () -> open(7));
        button(fourth, "Сравнение", false, () -> open(8));
        button(body, "Символы ELF и MAP", false, () -> open(9));
        if (cpu != null && cpu.registers != null)
        {
            button(body, "Изменить регистр", false, this::editRegister);
            text(body, "Перед отключением проверьте, должно ли ядро остаться остановленным.", false);
        }
    }

    /*! \brief Запросить новую величину и подтвердить до записи. */
    private void editRegister()
    {
        final CortexDebug snapshot = cpu;
        final DebugData map = map();
        List<Integer> indexes = new ArrayList<>();
        List<String> names = new ArrayList<>();
        for (int i = 0; i < snapshot.registers.length; ++i)
        {
            if (i != 13 && i != 16)
            {
                indexes.add(i);
                names.add(CortexDebug.NAMES[i] + "    " + hex(snapshot.registers[i]));
            }
        }
        choose("Выберите регистр", names.toArray(new String[0]), position ->
        {
            int index = indexes.get(position);
            int old = snapshot.registers[index];
            String name = CortexDebug.NAMES[index];
            prompt(name + " · hex", hex(old), text ->
            {
                int value = DebugData.address(text);
                host.confirm("Изменить " + name, hex(old) + " → " + hex(value) + "?", () ->
                {
                    if (snapshot != cpu)
                    {
                        return;
                    }
                    execute("Запись регистра", link ->
                    {
                        CortexDebug.writeRegister(link, map, index, old, value);
                        return new CortexDebug(link, true);
                    }, this::updated);
                });
            });
        });
    }

    /*! \brief Локальный просмотр кода без изменения состояния ядра. */
    private void codePage()
    {
        text(body, "Инструкции Thumb", true);
        EditText at = field(body, "Адрес в hex", hex(address));
        LinearLayout row = group(body, true);
        button(row, "Прочитать", true, () ->
        {
            int start = DebugData.address(at.getText().toString());
            DebugData map = map();
            map.check(start, 2, false);
            int length = Math.min(128, map.available(start)) & ~1;
            ElfImage labels = symbols();
            execute("Чтение кода", link -> Thumb.listing(start, DebugData.read(link, start, length), 32, labels), listing ->
            {
                address = start;
                code = listing;
                show();
            });
        });
        button(row, "Точка FPB", false, () -> setPoint(0, DebugData.address(at.getText().toString()), 2));
        if (code != null)
        {
            result(body, code);
        }
        text(body, "Введите выровненный адрес начала инструкции. Неизвестные коды показаны как .hword.", false);
    }

    /*! \brief Прочитать до 64 слов от SP с выделением похожих на адреса возврата значений. */
    private void stackPage()
    {
        text(body, "Стек от SP", true);
        CheckBox filter = new CheckBox(activity);
        filter.setText("Только возможные возвраты");
        filter.setChecked(returns);
        filter.setOnCheckedChangeListener((widget, value) ->
        {
            returns = value;
            stack = null;
            show();
        });
        add(body, filter, 4);
        button(body, "Прочитать стек", true, () ->
        {
            DebugData map = map();
            ElfImage labels = symbols();
            boolean filtered = returns;
            execute("Чтение стека", link -> CortexDebug.stack(link, map, labels, filtered), text ->
            {
                if (returns == filtered)
                {
                    stack = text;
                    show();
                }
            });
        });
        if (stack != null)
        {
            result(body, stack);
        }
        text(body, "Нужна пауза. Маркер ↩ показывает указатель Thumb во Flash. Это может быть и обычное значение.", false);
    }

    /*! \brief Настройка FPB, DWT и vector catch. */
    private void pointsPage()
    {
        text(body, "Аппаратные точки", true);
        text(body, "Настройка требует паузы. Снимите точки перед отключением, иначе они могут остаться активными.", false);
        LinearLayout row = group(body, true);
        EditText at = field(row, "Адрес в hex", hex(address));
        Spinner size = select(row, new String[] {"8 бит", "16 бит", "32 бита"}, 2, "Размер записи");
        LinearLayout actions = group(body, true);
        button(actions, "На исполнение", false, () -> setPoint(0, DebugData.address(at.getText().toString()), 2));
        button(actions, "На запись", false, () -> setPoint(1, DebugData.address(at.getText().toString()), 1 << size.getSelectedItemPosition()));
        button(body, "Перехват HardFault", false, () -> setPoint(2, 0, 0));
        CortexPoints collection = points;
        for (CortexPoints.Point point : collection.items())
        {
            button(body, "Снять  ·  " + point.label, false, () -> host.confirm("Снять точку", point.label + "?", () ->
            {
                if (points != collection)
                {
                    return;
                }
                execute("Снятие точки", link ->
                {
                    collection.remove(link, point);
                    return true;
                }, ok -> show());
            }));
        }
        if (hasPoints())
        {
            text(body, "Если Пуск снова останавливается на той же инструкции, снимите её точку, выполните Шаг и установите точку повторно.", false);
        }
    }

    /*! \brief Проверить адрес до показа запроса, затем запомнить активированный слот. */
    private void setPoint(int kind, int at, int width) throws IOException
    {
        DebugData map = map();
        CortexPoints collection = points;
        if (kind < 2)
        {
            map.check(at, width, kind == 1);
        }
        String message = kind == 2 ? "Останавливать ядро при входе в HardFault?"
            : kind == 1 ? "Останавливать ядро при записи " + (width * 8) + " бит в " + hex(at) + "?"
            : "Останавливать ядро перед выполнением инструкции " + hex(at) + "?";
        host.confirm("Установить точку", message, () ->
        {
            if (collection != points)
            {
                return;
            }
            execute("Установка точки", link ->
            {
                if (kind == 0)
                {
                    collection.breakpoint(link, map, at);
                }
                else if (kind == 1)
                {
                    collection.watchpoint(link, map, at, width);
                }
                else
                {
                    collection.catchFault(link);
                }
                return true;
            }, ok -> open(3));
        });
    }

    /*! \brief Снимок SCB работает на запущенном ядре. Кадр проверяется только на паузе. */
    private void faultPage()
    {
        text(body, "Исключения и отказы", true);
        button(body, "Прочитать SCB", true, () ->
        {
            DebugData map = map();
            ElfImage labels = symbols();
            execute("Диагностика Cortex-M", link -> new CortexFault(link, map, labels), snapshot ->
            {
                updated(snapshot.core);
                fault = snapshot;
                show();
            });
        });
        text(body, "Для достоверного кадра остановитесь на входе в обработчик. Регистры читаются последовательно.", false);
        if (fault != null)
        {
            result(body, fault.report.toString().trim());
            if (fault.canInspect)
            {
                button(body, "Перейти к сохранённому PC", false, () ->
                {
                    address = fault.pc;
                    code = null;
                    open(1);
                });
            }
        }
        button(body, "Настроить перехват HardFault", false, () -> open(3));
    }

    /*! \brief Отобразить значения одной переменной и предоставить доступ к остальным. */
    private void watchPage()
    {
        text(body, "Наблюдение", true);
        LinearLayout row = group(body, true);
        EditText at = field(row, "Адрес в hex", hex(watchAddress));
        Spinner type = select(row, DebugData.TYPES, watchType, "Тип переменной");
        LinearLayout actions = group(body, true);
        button(actions, "Добавить", false, () -> addWatch(DebugData.address(at.getText().toString()), type.getSelectedItemPosition()));
        button(actions, "Из символов", false, () -> open(9));
        if (watches.isEmpty())
        {
            text(body, "Введите выровненный адрес во Flash или ОЗУ и тип данных. До 128 переменных на устройство.", false);
            return;
        }
        DebugWatch watch = watches.get(watchIndex);
        String label = symbols() == null ? "" : symbols().symbol(watch.address);
        button(body, (watchIndex + 1) + "/" + watches.size() + "  ·  " + hex(watch.address) + "  " + DebugData.TYPES[watch.type] + "  ▾", false,
            this::chooseWatch);
        if (!label.isEmpty())
        {
            text(body, label, false);
        }
        latest = text(body, "", true);
        plot = new DebugUiGraph(activity);
        body.addView(plot, new LinearLayout.LayoutParams(MATCH, dp(115)));
        LinearLayout update = group(body, true);
        button(update, "Прочитать", true, () ->
        {
            stopPolling();
            sample(false);
        });
        pollButton = button(update, "Опрос · 1 с", false, this::togglePolling);
        button(body, "Условие  ·  " + watch.rule(), false, () -> editRule(watch));
        LinearLayout edit = group(body, true);
        button(edit, "Изменить ОЗУ", false, () -> editWatch(watch));
        button(edit, "Точка DWT", false, () -> setPoint(1, watch.address, DebugData.width(watch.type)));
        LinearLayout files = group(body, true);
        button(files, "Сохранить CSV", false, () ->
        {
            if (watch.count == 0)
            {
                throw new IOException("Сначала прочитайте переменную.");
            }
            host.saveFile("watch-" + hex(watch.address) + ".csv", watch.csv());
        });
        button(files, "Удалить", false, () -> host.confirm("Удалить наблюдение", "Удалить " + hex(watch.address) + " и историю значений?", () ->
        {
            if (watches.remove(watch))
            {
                watchIndex = Math.max(0, Math.min(watchIndex, watches.size() - 1));
                persist();
                open(5);
            }
        }));
        text(body, "Опрос читает весь список. Срабатывание условия прекращает опрос, оставляя ядро в текущем состоянии. "
            + "График показывает до 256 последних измерений. CSV хранит до 4096 отсчётов выбранной переменной.", false);
        updateWatch();
    }

    /*! \brief Добавить новый адрес или выбрать существующую запись. */
    private void addWatch(int at, int type) throws IOException
    {
        DebugWatch item = new DebugWatch(map(), at, type);
        for (int i = 0; i < watches.size(); ++i)
        {
            if (watches.get(i).address == at && watches.get(i).type == type)
            {
                watchIndex = i;
                open(5);
                return;
            }
        }
        if (watches.size() >= DebugWatch.MAX_WATCHES)
        {
            throw new IOException("Достигнут предел 128 переменных.");
        }
        watchAddress = at;
        watchType = type;
        watchIndex = watches.size();
        watches.add(item);
        persist();
        open(5);
    }

    /*! \brief Показать выбор переменной с последним известным значением. */
    private void chooseWatch()
    {
        stopPolling();
        String[] names = new String[watches.size()];
        for (int i = 0; i < watches.size(); ++i)
        {
            DebugWatch item = watches.get(i);
            String label = symbols() == null ? "" : symbols().symbol(item.address);
            names[i] = hex(item.address) + "  " + DebugData.TYPES[item.type] + "  " + label
                + (item.count > 0 ? "  =  " + DebugData.display(item.type, item.last()) : "");
        }
        choose("Наблюдаемые переменные", names, index ->
        {
            if (index < watches.size())
            {
                watchIndex = index;
                watchAddress = watches.get(index).address;
                watchType = watches.get(index).type;
                show();
            }
        });
    }

    /*! \brief Обновить только график и текущий отсчёт без сброса положения прокрутки. */
    private void updateWatch()
    {
        DebugWatch item = watches.get(watchIndex);
        latest.setText(item.count == 0 ? "Нет отсчётов" : DebugData.display(item.type, item.last()) + "    ·    " + item.count + " изм.");
        plot.update(item);
        pollButton.setText(polling ? "Остановить опрос" : "Опрос · 1 с");
    }

    /*! \brief Настроить условие завершения опроса. */
    private void editRule(DebugWatch item)
    {
        stopPolling();
        String[] names = new String[DebugData.CONDITIONS.length + 1];
        names[0] = "Без условия";
        System.arraycopy(DebugData.CONDITIONS, 0, names, 1, DebugData.CONDITIONS.length);
        choose("Завершить опрос", names, index ->
        {
            if (index >= 1 && index <= 4)
            {
                prompt(names[index], DebugData.display(item.type, item.threshold), value ->
                {
                    item.threshold = DebugData.parse(item.type, value);
                    item.condition = index - 1;
                    persist();
                    show();
                });
            }
            else
            {
                item.condition = index - 1;
                persist();
                show();
            }
        });
    }

    /*! \brief Изменить только прочитанную переменную в банке ОЗУ. */
    private void editWatch(DebugWatch item) throws IOException
    {
        stopPolling();
        DebugData map = map();
        int width = DebugData.width(item.type);
        map.check(item.address, width, true);
        host.checkRam(item.address, width);
        if (!item.fresh)
        {
            throw new IOException("Сначала прочитайте текущее значение.");
        }
        int old = item.last();
        String previous = DebugData.display(item.type, old);
        prompt("Новое значение " + DebugData.TYPES[item.type], previous, text ->
        {
            int value = DebugData.parse(item.type, text);
            String summary = hex(item.address) + "  ·  " + previous + " → " + DebugData.display(item.type, value);
            host.confirm("Изменить ОЗУ", summary + "?\nТребуется остановленное ядро.", () ->
            {
                if (!watches.contains(item))
                {
                    return;
                }
                execute("Запись переменной", link ->
                {
                    host.checkRam(item.address, width);
                    item.write(link, map, old, value);
                    return true;
                }, result ->
                {
                    item.append(System.currentTimeMillis(), value);
                    show();
                });
            });
        });
    }

    /*! \brief Опрос допустим только после выдачи доступа к USB. */
    private void togglePolling()
    {
        if (polling)
        {
            stopPolling();
            return;
        }
        if (!host.canPoll())
        {
            host.message("Сначала выполните одиночное чтение и разрешите доступ к USB.");
            return;
        }
        sample(true);
    }

    /*! \brief Снять таймер, в том числе при уходе с экрана или при отказе USB. */
    private void stopPolling()
    {
        ++pollGeneration;
        timer.removeCallbacksAndMessages(null);
        polling = false;
        if (pollButton != null)
        {
            pollButton.setText("Опрос · 1 с");
        }
    }

    /*! \brief Следующий опрос назначается только после успешного ответа текущей платы. */
    private void sample(boolean repeat)
    {
        if (page != 5 || watches.isEmpty() || (repeat && (!host.canPoll() || !root.isShown())))
        {
            stopPolling();
            return;
        }
        final int token = ++pollGeneration;
        DebugData map = map();
        List<DebugWatch> requested = new ArrayList<>(watches);
        polling = false;
        pollButton.setText("Опрос · 1 с");
        host.execute("Наблюдение", link -> DebugWatch.sample(link, map, requested), values ->
        {
            if (token != pollGeneration || page != 5)
            {
                return;
            }
            long time = System.currentTimeMillis();
            int hit = -1;
            for (int i = 0; i < values.length; ++i)
            {
                if (requested.get(i).append(time, values[i]) && hit < 0)
                {
                    hit = i;
                }
            }
            if (hit >= 0)
            {
                watchIndex = hit;
                show();
                host.message("Условие выполнено для " + hex(watches.get(hit).address) + ".");
                return;
            }
            polling = repeat;
            updateWatch();
            if (repeat)
            {
                timer.postDelayed(() ->
                {
                    if (token == pollGeneration)
                    {
                        sample(true);
                    }
                }, 1000);
            }
        });
    }

    /*! \brief Поиск по основной области ОЗУ со сравнением последовательных снимков. */
    private void searchPage()
    {
        text(body, "Поиск в ОЗУ", true);
        if (host.ramSize() <= 0)
        {
            text(body, "В профиле нет области ОЗУ.", false);
            return;
        }
        text(body, "Начальный адрес и размер в байтах. Сравнение с предыдущим чтением доступно после первого снимка.", false);
        LinearLayout row = group(body, true);
        EditText at = field(row, "Адрес в hex", hex(search == null ? host.ramBase() : search.base));
        int defaultSize = Math.min(4096, host.ramSize());
        EditText size = field(row, "Размер в байтах", Integer.toString(search == null ? defaultSize : search.data.length));
        LinearLayout criteria = group(body, true);
        Spinner type = select(criteria, DebugData.TYPES, search == null ? 4 : search.type, "Тип поиска");
        Spinner mode = select(criteria, DebugData.CONDITIONS, searchMode, "Сравнение");
        EditText match = field(body, "Число или 0x…", searchThreshold);
        LinearLayout actions = group(body, true);
        button(actions, "Новый поиск", true, () -> scan(at, size, type, mode, match, false));
        if (search == null)
        {
            return;
        }
        button(actions, "Сузить", false, () -> scan(at, size, type, mode, match, true));
        DebugData.Search current = search;
        int total = current.found.cardinality();
        text(body, "Совпадений — " + total, true);
        if (total == 0)
        {
            return;
        }
        int width = DebugData.width(current.type);
        String[] names = new String[Math.min(total, 128)];
        int[] locations = new int[names.length];
        int i = current.found.nextSetBit(0);
        for (int j = 0; j < names.length; ++j)
        {
            int offset = i * width;
            locations[j] = current.base + offset;
            names[j] = hex(locations[j]) + "    " + DebugData.display(current.type, DebugData.bits(current.data, offset, current.type));
            i = current.found.nextSetBit(i + 1);
        }
        Spinner item = select(body, names, 0, "Адрес и значение");
        if (total > names.length)
        {
            text(body, "В списке первые 128 адресов. Уточните условие и нажмите «Сузить».", false);
        }
        LinearLayout tools = group(body, true);
        button(tools, "Наблюдать", false, () -> addWatch(locations[item.getSelectedItemPosition()], current.type));
        button(tools, "Точка DWT", false, () -> setPoint(1, locations[item.getSelectedItemPosition()], width));
    }

    /*! \brief Проверить диапазон до чтения, не приостанавливая работающий процессор. */
    private void scan(EditText at, EditText size, Spinner type, Spinner mode, EditText match, boolean refine) throws IOException
    {
        DebugData map = map();
        int address = DebugData.address(at.getText().toString());
        int count = Integer.parseInt(size.getText().toString().trim());
        int kind = type.getSelectedItemPosition();
        int width = DebugData.width(kind);
        int condition = mode.getSelectedItemPosition();
        String threshold = match.getText().toString().trim();
        int value = condition < 4 ? DebugData.parse(kind, threshold) : 0;
        map.check(address, width, true);
        if (count < width || count > DebugData.SEARCH_LIMIT || (count % width) != 0 || count > DebugData.remaining(map.ram, map.ramSize, address))
        {
            throw new IOException("Укажите кратный типу размер до 1 МиБ в границах ОЗУ.");
        }
        DebugData.Search previous = refine ? search : null;
        if (previous != null && (previous.base != address || previous.type != kind || previous.data.length != count))
        {
            throw new IOException("После изменения диапазона или типа начните новый поиск.");
        }
        execute("Поиск по ОЗУ", link ->
        {
            byte[] data = new byte[count];
            for (int offset = 0; offset < count; offset += 1024)
            {
                byte[] part = DebugData.read(link, address + offset, Math.min(1024, count - offset));
                System.arraycopy(part, 0, data, offset, part.length);
            }
            return new DebugData.Search(address, kind, data, condition, value, previous);
        }, result ->
        {
            search = result;
            searchMode = condition;
            searchThreshold = threshold;
            show();
        });
    }

    /*! \brief Проверить частоту HSE для вычисления скоростей по настройкам RCC. */
    private int hseValue(EditText field) throws IOException
    {
        String input = field.getText().toString().trim();
        int value = input.isEmpty() ? 0 : Integer.parseInt(input);
        if (value < 0 || value > 50000000)
        {
            throw new IOException("Введите HSE в диапазоне от 0 до 50 000 000 Гц.");
        }
        hse = value;
        persist();
        return value;
    }

    /*! \brief Встроенный снимок системных регистров и выборочный доступ к SVD. */
    private void peripheralPage()
    {
        DebugData map = map();
        text(body, "Периферия и IRQ", true);
        boolean builtin = DebugPeripheral.builtin(map);
        EditText input = null;
        if (builtin)
        {
            text(body, "Частота HSE в Гц для расчёта тактирования и скорости UART. Неизвестную частоту оставьте пустой.", false);
            input = field(body, "HSE в Гц", hse > 0 ? Integer.toString(hse) : "");
        }
        final EditText oscillator = input;
        button(body, builtin ? "RCC, GPIO, UART и IRQ" : "Считать SCB и IRQ", true, () ->
        {
            int frequency = oscillator == null ? 0 : hseValue(oscillator);
            execute("Чтение периферии", link -> new DebugPeripheral(link, map, frequency, false), value ->
            {
                current = value;
                show();
            });
        });
        button(body, loading ? "Открытие файла…" : "Открыть CMSIS-SVD", false, () -> importFile(true));
        if (svd != null)
        {
            text(body, svd.name + "  ·  регистров " + svd.entries.size() + "  ·  пропущено описаний " + svd.skipped, false);
            text(body, "Только прямые 32-битные регистры. Массивы, кластеры, наследование и поля с readAction пропускаются.", false);
            EditText query = field(body, "Имя или адрес", "");
            button(body, "Выбрать регистр", false, () -> findPeripheral(query.getText().toString().trim()));
            if (peripheralReading != null)
            {
                result(body, peripheralReading);
            }
        }
        if (current != null)
        {
            if (!current.outputs.isEmpty())
            {
                button(body, "Изменить выход GPIO", false, this::outputDialog);
            }
            result(body, current.report(null, false));
        }
    }

    /*! \brief Только подтверждённая смена уровня уже настроенного выхода без перенастройки вывода. */
    private void outputDialog()
    {
        DebugPeripheral snapshot = current;
        String[] names = new String[snapshot.outputs.size()];
        for (int i = 0; i < names.length; ++i)
        {
            DebugPeripheral.Output output = snapshot.outputs.get(i);
            names[i] = output.name + "    " + output.level + " → " + (1 - output.level);
        }
        choose("Настроенные выходы", names, index ->
        {
            DebugPeripheral.Output output = snapshot.outputs.get(index);
            String message = names[index] + ". Нужна пауза. Смена уровня может включить подключённое оборудование. Продолжить?";
            host.confirm("Изменить GPIO", message, () ->
            {
                if (snapshot != current)
                {
                    return;
                }
                execute("Запись BSRR", link ->
                {
                    output.toggle(link);
                    return true;
                }, ok ->
                {
                    current = null;
                    show();
                    host.message("Уровень регистра ODR изменён. Обновите снимок.");
                });
            });
        });
    }

    /*! \brief Импортированный файл никогда сам не инициирует чтение. */
    private void findPeripheral(String query)
    {
        String key = query.toLowerCase(Locale.ROOT);
        List<DebugSvd.Register> matches = new ArrayList<>();
        List<String> names = new ArrayList<>();
        for (DebugSvd.Register entry : svd.entries)
        {
            String title = entry.name + "  " + hex(entry.address);
            if (title.toLowerCase(Locale.ROOT).contains(key))
            {
                matches.add(entry);
                names.add(title);
                if (matches.size() == 128)
                {
                    break;
                }
            }
        }
        int token = generation;
        choose(names.size() == 128 ? "Первые 128 регистров" : "Регистр", names.toArray(new String[0]), index ->
        {
            DebugSvd.Register item = matches.get(index);
            host.confirm("Прочитать " + item.name, hex(item.address) + ". Чтение может сбросить флаг или извлечь данные из FIFO. Продолжить?", () ->
            {
                if (token == generation)
                {
                    execute("Чтение регистра", item::read, report ->
                    {
                        peripheralReading = report;
                        show();
                    });
                }
            });
        });
    }

    /*! \brief Сопоставить последовательные снимки текущего устройства. */
    private void comparePage()
    {
        text(body, "Сравнение снимков", true);
        text(body, "Эталон хранится до смены устройства. Во время чтения ядро может менять состояние регистров.", false);
        CheckBox digest = new CheckBox(activity);
        digest.setText("Включить SHA-256 всей Flash");
        digest.setChecked(hash);
        digest.setOnCheckedChangeListener((widget, selected) ->
        {
            hash = selected;
            comparison = null;
            reference = null;
            show();
        });
        add(body, digest, 4);
        LinearLayout actions = group(body, true);
        button(actions, "Снять эталон", true, () -> capture(false));
        if (reference == null)
        {
            return;
        }
        button(actions, "Сравнить", false, () -> capture(true));
        if (comparison == null)
        {
            text(body, "Эталон получен", true);
            result(body, reference.report(null, false));
            return;
        }
        CheckBox only = new CheckBox(activity);
        only.setText("Только различия");
        only.setChecked(changesOnly);
        only.setOnCheckedChangeListener((widget, selected) ->
        {
            changesOnly = selected;
            show();
        });
        add(body, only, 4);
        result(body, comparison.report(reference, changesOnly));
    }

    /*! \brief Не сравнивать снимки с разным набором полей. */
    private void capture(boolean compare)
    {
        DebugData map = map();
        int frequency = hse;
        boolean withDigest = hash;
        execute(compare ? "Сравнение" : "Чтение эталона", link -> new DebugPeripheral(link, map, frequency, withDigest), value ->
        {
            if (withDigest != hash)
            {
                return;
            }
            if (compare)
            {
                comparison = value;
            }
            else
            {
                reference = value;
                comparison = null;
            }
            show();
        });
    }

    /*! \brief Разбирать документ вне потока интерфейса и очереди обмена USB. */
    private void importFile(boolean peripheral)
    {
        if (loading)
        {
            return;
        }
        int token = generation;
        DebugData map = map();
        host.selectFile(peripheral ? "Выберите SVD" : "Выберите ELF, AXF, OUT или MAP", peripheral ? DebugSvd.LIMIT : ElfImage.LIMIT, (name, data) ->
        {
            if (token != generation)
            {
                return;
            }
            loading = true;
            show();
            PARSER.execute(() ->
            {
                try
                {
                    DebugSvd registers = peripheral ? new DebugSvd(name, data) : null;
                    ElfImage file = peripheral ? null : new ElfImage(name, data, map);
                    activity.runOnUiThread(() ->
                    {
                        if (token != generation)
                        {
                            return;
                        }
                        loading = false;
                        if (peripheral)
                        {
                            svd = registers;
                            peripheralReading = null;
                        }
                        else
                        {
                            image = file;
                            check = null;
                            code = null;
                            stack = null;
                            fault = null;
                        }
                        show();
                    });
                }
                catch (IOException | RuntimeException error)
                {
                    activity.runOnUiThread(() ->
                    {
                        if (token == generation)
                        {
                            loading = false;
                            show();
                            host.message(error instanceof IOException ? error.getMessage() : "Не удалось разобрать файл.");
                        }
                    });
                }
            });
        });
    }

    /*! \brief Поиск и сверка символов не меняют образ для программирования. */
    private void symbolsPage()
    {
        text(body, "Символы программы", true);
        text(body, "ARM ELF32 little-endian или текстовый MAP до 16 МиБ. Загружаемые байты ELF сверяются по физическим адресам PT_LOAD.", false);
        button(body, loading ? "Разбор файла…" : "Открыть ELF или MAP", true, () -> importFile(false));
        if (image == null)
        {
            return;
        }
        ElfImage file = image;
        text(body, file.name + "  ·  символов " + file.symbols.size() + "  ·  сегментов Flash " + file.segments.size(), false);
        if (!file.segments.isEmpty())
        {
            TextView detail = text(body, check == null ? "Файл ещё не сверен с платой." : check.report, false);
            detail.setTextColor(activity.getColor(check == null ? R.color.muted : check.complete ? R.color.accent : R.color.warning));
            button(body, "Сверить с платой", false, () -> execute("Сверка ELF", file::verify, result ->
            {
                if (image == file)
                {
                    check = result;
                    code = null;
                    stack = null;
                    fault = null;
                    show();
                }
            }));
        }
        else
        {
            text(body, "Загружаемых сегментов во Flash нет. Имена не сверены с платой.", false);
        }
        if (!file.symbols.isEmpty())
        {
            EditText query = field(body, "Имя или адрес 0x…", "");
            button(body, "Найти символ", false, () -> findSymbol(file, query.getText().toString().trim()));
        }
        button(body, "Закрыть файл", false, () ->
        {
            image = null;
            check = null;
            code = null;
            stack = null;
            fault = null;
            show();
        });
    }

    /*! \brief Имена функций ведут в Thumb, переменных — к выбору типа наблюдения. */
    private void findSymbol(ElfImage file, String query) throws IOException
    {
        String key = query.toLowerCase(Locale.ROOT);
        boolean byAddress = key.startsWith("0x");
        int location = byAddress ? DebugData.address(key) : 0;
        List<ElfImage.Symbol> symbols = new ArrayList<>();
        List<String> names = new ArrayList<>();
        for (ElfImage.Symbol item : file.symbols)
        {
            long delta = DebugData.u32(item.function ? location & ~1 : location) - DebugData.u32(item.address);
            boolean match = byAddress ? delta >= 0 && delta < Math.max(1, item.size) : item.name.toLowerCase(Locale.ROOT).contains(key);
            if (match)
            {
                symbols.add(item);
                names.add(hex(item.address) + "  " + item.name + (item.size > 0 ? "  ·  " + item.size + " Б" : ""));
                if (symbols.size() == 128)
                {
                    break;
                }
            }
        }
        choose(names.size() == 128 ? "Первые 128 символов" : "Символы", names.toArray(new String[0]), index ->
        {
            if (symbols() != file)
            {
                host.message("Файл не совпадает с платой. Используйте адрес вручную.");
                return;
            }
            ElfImage.Symbol item = symbols.get(index);
            if (item.function)
            {
                address = item.address;
                code = null;
                open(1);
            }
            else
            {
                choose(item.name, DebugData.TYPES, type -> run(() ->
                {
                    if (symbols() == file)
                    {
                        addWatch(item.address, type);
                    }
                }));
            }
        });
    }
}
