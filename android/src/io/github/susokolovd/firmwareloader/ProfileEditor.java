/*!
 * \file ProfileEditor.java
 * \brief Редактор карты памяти МК и предварительный просмотр импорта.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.AlertDialog;
import android.text.InputFilter;
import android.view.View;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/*! \brief Редактируется копия. Каталог меняется только после проверки карты и явного сохранения. */
final class ProfileEditor
{
    private final MainActivity host;
    private final List<Bank> banks = new ArrayList<>();
    private final Map<String, CheckBox> probes = new LinkedHashMap<>();
    private AlertDialog editor;
    private ScrollView scroll;
    private String original;
    private EditText id;
    private EditText name;
    private EditText deviceId;
    private EditText uid;
    private EditText cfg;
    private CheckBox mss;
    private EditText address;
    private EditText size;
    private EditText page;
    private EditText sectors;
    private CheckBox variable;
    private LinearLayout bankList;
    private TextView note;
    private boolean importing;

    /*! \brief Связать форму с открытым проектом. */
    ProfileEditor(MainActivity host)
    {
        this.host = host;
    }

    /*! \brief Открыть локальную копию профиля или пустую форму. */
    void show(String profile)
    {
        try
        {
            original = profile;
            open(profile == null ? null : host.store.profile(profile));
        }
        catch (IOException | JSONException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \brief Показать данные с платы и предложить исправить их до сохранения. */
    void showDraft(JSONObject data)
    {
        try
        {
            open(data);
            review();
        }
        catch (IOException | JSONException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \return Поле с видимой подписью и ограничением длины. */
    private EditText field(LinearLayout panel, String label, String example, boolean numeric)
    {
        panel.addView(Ui.body(host, label));
        EditText edit = numeric ? Ui.number(host, "", example) : Ui.field(host, "", example);
        edit.setFilters(new InputFilter[] { new InputFilter.LengthFilter(160) });
        edit.setContentDescription(label);
        panel.addView(edit);
        return edit;
    }

    /*! \return Переключатель с полной подписью. */
    private CheckBox option(LinearLayout panel, String text)
    {
        CheckBox check = new CheckBox(host);
        check.setText(text);
        check.setMinimumHeight(Ui.dp(host, 48));
        panel.addView(check);
        return check;
    }

    /*! \brief Заполнить верхнюю часть формы и справочные параметры ПК. */
    private void identity(LinearLayout form)
    {
        form.addView(Ui.row(host, Ui.button(host, "Из JSON", () -> host.selectFile("Профиль МК", MapConfig.LIMIT, (name, data) -> importFile(data, true))),
            Ui.button(host, "Из CFG", () -> host.selectFile("Файл target OpenOCD", MapConfig.LIMIT, (name, data) -> importFile(data, false)))));
        note = Ui.body(host, "Для таблиц Microsemi введите ID перед выбором CFG. Команды Tcl не выполняются.");
        form.addView(note);
        LinearLayout box = Ui.panel(host);
        form.addView(box);
        box.addView(Ui.title(host, "Контроллер"));
        id = field(box, "ID профиля", "STM32F405RG", false);
        name = field(box, "Название", "Как показывать в проекте", false);
        mss = option(box, "SmartFusion MSS · JTAG");
        deviceId = field(box, "DEV_ID STM32 · HEX", "0x413", true);
        uid = field(box, "Адрес UID · HEX", "0x1FFF7A10", true);
        box.addView(Ui.body(host, "Без DEV_ID проверяется ядро по CPUID. Адрес UID необязателен."));
        cfg = field(box, "Имя CFG для ПК · необязательно", "target/stm32f4x.cfg", false);
    }

    /*! \brief Выбрать равные страницы либо явную последовательность секторов. */
    private void geometry(LinearLayout form)
    {
        LinearLayout box = Ui.panel(host);
        form.addView(box);
        box.addView(Ui.title(host, "ПЗУ"));
        box.addView(Ui.body(host, "Размеры в байтах, HEX или в единицах K и M. Например, 16K означает 16 384 байта."));
        address = field(box, "Начало ПЗУ · HEX", "0x08000000", true);
        size = field(box, "Объём ПЗУ", "1M", true);
        variable = option(box, "Секторы разного размера");
        page = Ui.number(host, "", "Размер страницы, например 1024");
        box.addView(page);
        sectors = Ui.number(host, "", "4×16K, 64K, 7×128K");
        sectors.setContentDescription("Размеры секторов в порядке адресов");
        sectors.setSingleLine(false);
        sectors.setMinLines(2);
        sectors.setMaxLines(5);
        box.addView(sectors);
        TextView hint = Ui.body(host, "");
        box.addView(hint);
        variable.setOnCheckedChangeListener((button, checked) ->
        {
            page.setVisibility(checked ? View.GONE : View.VISIBLE);
            sectors.setVisibility(checked ? View.VISIBLE : View.GONE);
            hint.setText(checked ? "По порядку от первого сектора. Повтор можно записать как 4*16K. Если объём пуст, вычислим его по сумме."
                                : "Размер страницы должен делить объём ПЗУ без остатка.");
        });
        variable.setChecked(true);
        variable.setChecked(false);
        mss.setOnCheckedChangeListener((button, checked) ->
        {
            deviceId.setEnabled(!checked);
            uid.setEnabled(!checked);
            variable.setEnabled(!checked);
            if (checked)
            {
                variable.setChecked(false);
                page.setText("128");
                address.setText("0x60000000");
            }
        });
    }

    /*! \brief Список банков ОЗУ и совместимых адаптеров. */
    private void options(LinearLayout form)
    {
        LinearLayout memory = Ui.panel(host);
        form.addView(memory);
        memory.addView(Ui.title(host, "Банки ОЗУ"));
        memory.addView(Ui.body(host, "Укажите известные банки. Размер страницы задаёт шаг навигации."));
        bankList = Ui.column(host);
        memory.addView(bankList);
        memory.addView(Ui.button(host, "Добавить банк", () -> addBank(null)));

        LinearLayout links = Ui.panel(host);
        form.addView(links);
        links.addView(Ui.title(host, "Программаторы"));
        for (Map.Entry<String, String> probe : host.store.probeNames.entrySet())
        {
            String key = probe.getKey();
            String suffix = key.equals("flashpro4") ? " · только ПК" : key.equals("flashpro5") ? " · Embedded" : "";
            CheckBox check = option(links, probe.getValue() + suffix);
            check.setChecked(!key.startsWith("flashpro"));
            probes.put(key, check);
        }
        links.addView(Ui.body(host, "Профиль описывает совместимость. Для доступа через USB требуются поддерживаемый адаптер и протокол."));
    }

    /*! \brief Открыть длинную форму в прокручиваемом диалоге. При ошибке ввода все поля остаются на месте. */
    private void open(JSONObject row) throws IOException, JSONException
    {
        LinearLayout form = Ui.column(host);
        identity(form);
        geometry(form);
        options(form);
        if (row != null)
        {
            fill(profile(row), row.optString("targetCfg"), row.optString("note"));
        }
        if (original != null)
        {
            form.addView(Ui.button(host, "Сбросить профиль", this::reset));
        }
        scroll = Ui.scroll(form);
        editor = new AlertDialog.Builder(host).setTitle(original == null ? "Карта памяти" : original).setView(scroll)
            .setNegativeButton("Отмена", null).setPositiveButton("Проверить", null).create();
        editor.setOnShowListener(dialog -> editor.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(button -> review()));
        editor.setCanceledOnTouchOutside(false);
        host.dialog(editor);
    }

    /*! \brief Одна редактируемая запись о банке ОЗУ. */
    private final class Bank
    {
        final LinearLayout box = Ui.column(host);
        final EditText label = field(box, "Банк ОЗУ", "SRAM", false);
        final EditText start = field(box, "Начало ОЗУ · HEX", "0x20000000", true);
        final EditText length = field(box, "Объём ОЗУ", "128K", true);
        final EditText step = field(box, "Страница ОЗУ", "256", true);

        /*! \brief Перенести банк в поля, не придумывая объём неизвестной области. */
        Bank(Region source)
        {
            if (source == null)
            {
                label.setText(banks.isEmpty() ? "SRAM" : "SRAM" + (banks.size() + 1));
                step.setText("256");
            }
            else
            {
                label.setText(source.name);
                start.setText(Region.hex(source.base));
                length.setText(Integer.toString(source.size));
                step.setText(Integer.toString(source.pageSize));
            }
            box.addView(Ui.button(host, "Убрать банк", () ->
            {
                banks.remove(this);
                bankList.removeView(box);
            }));
        }

        /*! \return Геометрия с нормализованными адресом и размерами. */
        JSONObject row() throws IOException, JSONException
        {
            return new JSONObject().put("name", text(label)).put("base", Region.hex(Region.address(text(start))))
                .put("size", MapConfig.bytes(text(length), "Объём банка")).put("pageSize", MapConfig.bytes(text(step), "Шаг ОЗУ"));
        }
    }

    /*! \brief Добавить поле в пределах лимита хранилища и перевести фокус на новую строку. */
    private void addBank(Region source)
    {
        if (banks.size() >= 16)
        {
            host.error("Поддерживается до 16 банков ОЗУ.");
            return;
        }
        Bank bank = new Bank(source);
        banks.add(bank);
        bankList.addView(bank.box);
        if (source == null)
        {
            bank.start.requestFocus();
        }
    }

    /*! \brief Заменить только список банков. */
    private void replaceBanks(List<Region> regions)
    {
        bankList.removeAllViews();
        banks.clear();
        for (Region region : regions)
        {
            addBank(region);
        }
    }

    /*! \brief Перенести валидированную карту в форму. */
    private void fill(TargetProfile target, String path, String message)
    {
        id.setText(target.id);
        name.setText(target.name);
        mss.setChecked(target.microsemi);
        deviceId.setText(target.chipId == 0 ? "" : String.format(Locale.ROOT, "0x%03X", target.chipId));
        uid.setText(target.uidAddress == -1 ? "" : Region.hex(target.uidAddress));
        cfg.setText(path);
        Region rom = target.flash;
        address.setText(Region.hex(rom.base));
        size.setText(Integer.toString(rom.size));
        variable.setChecked(rom.pageSize == 0);
        if (rom.pageSize == 0)
        {
            int[] sizes = new int[rom.pages];
            for (int i = 0; i < sizes.length; ++i)
            {
                sizes[i] = rom.start(i + 1) - rom.start(i);
            }
            sectors.setText(MapConfig.describe(sizes));
            page.setText("");
        }
        else
        {
            page.setText(Integer.toString(rom.pageSize));
            sectors.setText("");
        }
        replaceBanks(Arrays.asList(target.ram));
        for (Map.Entry<String, CheckBox> item : probes.entrySet())
        {
            item.getValue().setChecked(Arrays.asList(target.probes).contains(item.getKey()));
        }
        note.setText(message.isEmpty() ? "Измените ID, чтобы сохранить копию под другим именем." : message);
    }

    /*! \return Текст без внешних пробелов. */
    private static String text(EditText edit)
    {
        return edit.getText().toString().trim();
    }

    /*! \return Копия полей формы. Неподтверждённые операции и права на запись eNVM не переносятся. */
    private JSONObject draft() throws IOException, JSONException
    {
        JSONObject row = new JSONObject().put("id", text(id)).put("name", text(name));
        String path = MapConfig.label(text(cfg));
        if (!path.isEmpty())
        {
            row.put("targetCfg", path);
        }
        if (!mss.isChecked() && !text(deviceId).isEmpty())
        {
            int chip = Region.address(text(deviceId));
            if (chip < 1 || chip > 0xFFF)
            {
                throw new IOException("DEV_ID · введите от 0x001 до 0xFFF или оставьте поле пустым.");
            }
            row.put("chipId", String.format(Locale.ROOT, "0x%03X", chip));
        }
        if (!mss.isChecked() && !text(uid).isEmpty())
        {
            row.put("uidAddress", Region.hex(Region.address(text(uid))));
        }
        row.put("base", Region.hex(Region.address(text(address))));
        int total = 0;
        if (variable.isChecked())
        {
            JSONArray sizes = new JSONArray();
            for (int length : MapConfig.sectors(text(sectors)))
            {
                sizes.put(length);
                total += length;
            }
            row.put("sectors", sizes);
        }
        else
        {
            row.put("pageSize", MapConfig.bytes(text(page), "Страница ПЗУ"));
        }
        int bytes = text(size).isEmpty() && total > 0 ? total : MapConfig.bytes(text(size), "Объём ПЗУ");
        row.put("size", bytes);
        if (mss.isChecked())
        {
            row.put("microsemi", true).put("envmSize", bytes).put("eraseSupported", false).put("writableSize", 0);
        }
        JSONArray ram = new JSONArray();
        for (Bank bank : banks)
        {
            ram.put(bank.row());
        }
        JSONArray links = new JSONArray();
        for (Map.Entry<String, CheckBox> item : probes.entrySet())
        {
            if (item.getValue().isChecked())
            {
                links.put(item.getKey());
            }
        }
        return row.put("ram", ram).put("probes", links);
    }

    /*! \return Печатное имя ограниченной длины. */
    private static String printable(String value) throws IOException
    {
        if (value.length() > 160 || value.matches("(?s).*[\\p{Cntrl}\\u202A-\\u202E\\u2066-\\u2069].*"))
        {
            throw new IOException("Проверьте длину текста и управляющие символы в профиле.");
        }
        return value;
    }

    /*! \return Проверенный профиль без неоднозначного описания одной и той же страницы. */
    private static TargetProfile profile(JSONObject row) throws IOException, JSONException
    {
        MapConfig.label(row.optString("targetCfg"));
        TargetProfile target = BoardStore.parseTarget(row);
        printable(target.name);
        for (Region area : target.ram)
        {
            printable(area.name);
        }
        Region rom = target.flash;
        if (rom.pages > 65536)
        {
            throw new IOException("В ПЗУ допустимо до 65 536 страниц.");
        }
        if (row.has("uidAddress") && (target.microsemi || Region.unsigned(target.uidAddress) + 12 > 0x100000000L))
        {
            throw new IOException("Проверьте адрес UID STM32.");
        }
        if (target.microsemi)
        {
            if (rom.base != 0x60000000 || rom.pageSize != 128 || row.optInt("envmSize", rom.size) != rom.size || row.optBoolean("eraseSupported"))
            {
                throw new IOException("Для MSS укажите eNVM с адреса 0x60000000 и равные страницы по 128 Б без отдельного стирания.");
            }
        }
        else if (row.has("envmSize") || row.has("writableSize") || !row.optBoolean("eraseSupported", true))
        {
            throw new IOException("Указанный режим ограничения записи поддерживается только для eNVM MSS.");
        }
        return target;
    }

    /*! \brief Проверить поля профиля и допустимые типы в банках ОЗУ. Никакие команды или произвольные параметры не импортируются. */
    private static void schema(JSONObject row, boolean bank) throws IOException, JSONException
    {
        Iterator<String> fields = row.keys();
        while (fields.hasNext())
        {
            String key = fields.next();
            Object value = row.get(key);
            if (bank && !Arrays.asList("name", "base", "size", "pageSize").contains(key))
            {
                throw new IOException("Неизвестный параметр в описании банка ОЗУ.");
            }
            switch (key)
            {
                case "id":
                case "name":
                case "base":
                case "chipId":
                case "uidAddress":
                case "targetCfg":
                    if (!(value instanceof String))
                    {
                        throw new IOException("Ожидается строка в поле " + key + ".");
                    }
                    printable((String)value);
                    break;

                case "size":
                case "pageSize":
                case "envmSize":
                case "writableSize":
                    if (!(value instanceof Long) && !(value instanceof String))
                    {
                        throw new IOException("Ожидается целое число в поле " + key + ".");
                    }
                    row.put(key, Region.number(value.toString(), key.equals("writableSize") ? 0 : 1, Region.MAX_BYTES, key));
                    break;

                case "microsemi":
                case "eraseSupported":
                    if (!(value instanceof Boolean))
                    {
                        throw new IOException("Ожидается логическое значение в поле " + key + ".");
                    }
                    break;

                case "probes":
                case "sectors":
                case "ram":
                    array(row.getJSONArray(key), key);
                    break;

                default:
                    throw new IOException("Ожидается один профиль МК без дополнительных полей и команд.");
            }
        }
    }

    /*! \brief Вложенными объектами могут быть только банки ОЗУ. */
    private static void array(JSONArray values, String key) throws IOException, JSONException
    {
        int limit = key.equals("sectors") ? 65536 : key.equals("ram") ? 16 : 128;
        if (values.length() > limit)
        {
            throw new IOException("Слишком много элементов в массиве " + key + ".");
        }
        for (int i = 0; i < values.length(); ++i)
        {
            if (key.equals("ram"))
            {
                schema(values.getJSONObject(i), true);
            }
            else if (key.equals("sectors"))
            {
                Object value = values.get(i);
                if (!(value instanceof Long) && !(value instanceof String))
                {
                    throw new IOException("Размер сектора должен быть целым числом байтов.");
                }
                values.put(i, Region.number(value.toString(), 1, Region.MAX_BYTES, "Размер сектора"));
            }
            else if (values.get(i) instanceof String)
            {
                printable(values.getString(i));
            }
            else
            {
                throw new IOException("Укажите строковые ID программаторов.");
            }
        }
    }

    /*! \return Показывать из каталога только отдельные карты, не исполняя параметры сторонних утилит. */
    private Runnable selectProfile(JSONArray targets) throws IOException, JSONException
    {
        if (targets.length() == 0 || targets.length() > 128)
        {
            throw new IOException("Ожидается каталог с 1–128 профилями МК.");
        }
        Map<String, JSONObject> profiles = new LinkedHashMap<>();
        String[] labels = new String[targets.length()];
        for (int i = 0; i < targets.length(); ++i)
        {
            JSONObject row = targets.getJSONObject(i);
            String key = printable(row.getString("id"));
            if (!key.matches("[A-Za-z0-9._-]{1,72}") || profiles.put(key.toLowerCase(Locale.ROOT), row) != null || row.has("targets"))
            {
                throw new IOException("В каталоге недопустимый или повторяющийся ID профиля МК.");
            }
            String title = printable(row.optString("name", key));
            labels[i] = title.equals(key) ? key : title + " · " + key;
        }
        return () -> host.dialog(new AlertDialog.Builder(host).setTitle("Профиль из каталога")
            .setItems(labels, (dialog, index) ->
            {
                if (editor.isShowing())
                {
                    importFile(targets.optJSONObject(index).toString().getBytes(StandardCharsets.UTF_8), true);
                }
            }).setNegativeButton("Отмена", null).create());
    }

    /*! \return Один профиль UTF-8. Совпадающие страницы и сектора приводятся к единой записи. */
    private static JSONObject readProfile(byte[] data) throws IOException, JSONException
    {
        JSONObject row = StrictJson.parse(data);
        if (row.has("targets"))
        {
            row.getJSONArray("targets");
            return row;
        }
        schema(row, false);
        if (row.has("sectors") && row.has("pageSize"))
        {
            JSONArray list = row.getJSONArray("sectors");
            int step = row.getInt("pageSize");
            if ((long)list.length() * step != row.getInt("size"))
            {
                throw new IOException("Размер страниц противоречит списку секторов.");
            }
            for (int i = 0; i < list.length(); ++i)
            {
                if (list.getInt(i) != step)
                {
                    throw new IOException("Укажите размер страницы или список секторов.");
                }
            }
            row.remove("sectors");
        }
        return row;
    }

    /*! \brief Предварительно проверить совместимость и отложить замену полей до подтверждения. */
    private Runnable profilePreview(JSONObject row, List<String> available) throws IOException, JSONException
    {
        TargetProfile target = profile(row);
        for (String probe : target.probes)
        {
            if (!available.remove(probe))
            {
                throw new IOException("Проверьте неизвестный или повторяющийся ID программатора в профиле.");
            }
        }
        String path = row.optString("targetCfg");
        String message = summary(target) + "\n\nЗаменить поля редактора? Каталог изменится после сохранения.";
        return () -> host.confirm("Загрузить профиль?", message, () ->
        {
            fill(target, path, "Профиль из JSON. Проверьте геометрию памяти и адаптеры.");
            scroll.scrollTo(0, 0);
        });
    }

    /*! \brief Разобрать выбранный документ вне потока экрана и запросить подтверждение до замены полей. */
    private void importFile(byte[] data, boolean json)
    {
        if (importing || !editor.isShowing())
        {
            return;
        }
        String selected = text(id);
        List<String> available = new ArrayList<>(probes.keySet());
        CharSequence previous = note.getText();
        importing = true;
        note.setText(json ? "Проверка профиля…" : "Поиск констант в CFG…");
        new Thread(() ->
        {
            Runnable result;
            try
            {
                if (json)
                {
                    JSONObject row = readProfile(data);
                    result = row.has("targets") ? selectProfile(row.getJSONArray("targets")) : profilePreview(row, available);
                }
                else
                {
                    MapConfig map = MapConfig.parse(data, selected);
                    String message = map.preview() + "\n\nЗаполнить известные поля и заменить найденные банки? Проверьте остальные значения вручную.";
                    result = () -> host.confirm("Заполнить из CFG?", message, () -> apply(map));
                }
            }
            catch (JSONException | IOException | RuntimeException error)
            {
                String message = error.getMessage();
                result = () -> host.error("Не удалось импортировать карту. " + (message == null ? "Проверьте формат файла." : message));
            }
            Runnable done = result;
            host.runOnUiThread(() ->
            {
                importing = false;
                if (editor.isShowing() && !host.isFinishing() && !host.isDestroyed())
                {
                    note.setText(previous);
                    done.run();
                }
            });
        }, "FirmwareLoader-map").start();
    }

    /*! \brief Перенести только известные из CFG значения, не выдавая разрешений на запись. */
    private void apply(MapConfig map)
    {
        if (map.microsemi)
        {
            mss.setChecked(true);
            deviceId.setText("");
            uid.setText("");
            if (text(cfg).isEmpty())
            {
                cfg.setText("board/microsemi-cortex-m3.cfg");
            }
        }
        if (map.base != null)
        {
            address.setText(Region.hex(map.base));
        }
        if (map.size != null)
        {
            size.setText(Integer.toString(map.size));
        }
        if (map.page != null)
        {
            variable.setChecked(false);
            page.setText(Integer.toString(map.page));
            sectors.setText("");
        }
        if (!map.banks.isEmpty())
        {
            replaceBanks(map.banks);
        }
        note.setText(map.note);
        scroll.scrollTo(0, 0);
    }

    /*! \return Сводка диапазонов и условий записи. */
    private static String summary(TargetProfile target)
    {
        Region rom = target.flash;
        StringBuilder text = new StringBuilder(target.name);
        text.append("\n").append(rom.name).append(" · ").append(rom.range()).append("\n").append(rom.size).append(" Б");
        text.append(rom.pageSize == 0 ? " · секторов " : " · страниц ").append(rom.pages);
        if (rom.pageSize != 0)
        {
            text.append(" по ").append(rom.pageSize).append(" Б");
        }
        for (Region bank : target.ram)
        {
            text.append('\n').append(bank.name).append(" · ").append(bank.range()).append(" · ").append(bank.size).append(" Б");
        }
        if (target.microsemi)
        {
            text.append("\n\nГраница записи eNVM задаётся в устройстве по проекту Libero. Профиль не выдаёт разрешений на запись.");
        }
        else if (!target.stm32Writable())
        {
            text.append("\n\nДля этой карты запись и стирание ПЗУ в Android недоступны.");
        }
        return text.toString();
    }

    /*! \brief Показать фактическую карту и нормализованный JSON до изменения хранилища. */
    private void review()
    {
        if (importing)
        {
            host.message("Дождитесь проверки файла.");
            return;
        }
        try
        {
            JSONObject row = draft();
            TargetProfile target = profile(row);
            String json = row.toString(2);
            LinearLayout panel = Ui.column(host);
            panel.addView(Ui.body(host, summary(target)));
            if (!note.getText().toString().isEmpty())
            {
                panel.addView(Ui.body(host, note.getText().toString()));
            }
            panel.addView(Ui.button(host, "Экспорт JSON", () -> host.saveFile(target.id + ".json", json.getBytes(StandardCharsets.UTF_8))));
            String preview = json.length() < 24576 ? json : json.substring(0, 24576) + "\n…\nПри экспорте сохранится весь профиль.";
            panel.addView(Ui.code(host, preview));
            host.dialog(new AlertDialog.Builder(host).setTitle("Проверка карты").setView(Ui.scroll(panel))
                .setNegativeButton("Изменить", null).setPositiveButton("Сохранить", (dialog, button) ->
                {
                    Runnable save = () -> host.changingDevice(() -> persist(target.id, row));
                    if (!target.id.equals(original) && host.store.targets.containsKey(target.id))
                    {
                        host.confirm("Заменить " + target.id + "?", "Устройства с этим ID получат новую карту памяти.", save);
                    }
                    else
                    {
                        save.run();
                    }
                }).create());
        }
        catch (JSONException | IOException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \brief Явно предупредить об удалении пользовательского профиля. */
    private void reset()
    {
        String message = "Встроенная карта будет восстановлена. Пользовательский профиль будет удалён, если он не используется в проекте.";
        host.confirm("Сбросить " + original + "?", message, () -> host.changingDevice(() -> persist(original, null)));
    }

    /*! \brief Передать изменения каталогу и обновить активный проект только в случае успеха. */
    private void persist(String key, JSONObject row)
    {
        try
        {
            if (row == null)
            {
                host.store.restoreProfile(key);
            }
            else
            {
                host.store.saveProfile(row);
            }
            editor.dismiss();
            host.profilesChanged();
            host.message(row == null ? "Профиль сброшен · " + key : "Карта сохранена · " + key);
        }
        catch (JSONException | IOException error)
        {
            host.error(error.getMessage());
        }
    }
}
