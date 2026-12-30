/*!
 * \file ProjectPane.java
 * \brief Устройства проекта, привязка адаптера, модули и обмен JSON с настольным Firmware Loader.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.AlertDialog;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Spinner;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

/*! \brief Модули влияют только на отображение, каждая плата имеет собственные параметры. */
final class ProjectPane
{
    private final MainActivity host;
    private final BoardStore store;
    private final LinearLayout root;

    /*! \brief Создать форму проекта. */
    ProjectPane(MainActivity host)
    {
        this.host = host;
        store = host.store;
        root = Ui.column(host);
    }

    /*! \brief Показать проект с выделенным устройством и быстрым доступом к настройкам. */
    View view()
    {
        root.removeAllViews();
        root.addView(Ui.title(host, "Проект"));
        root.addView(Ui.row(host, Ui.button(host, "Открыть JSON", this::openFile), Ui.button(host, "Сохранить JSON", this::save)));
        LinearLayout selected = Ui.panel(host);
        JSONObject device = store.device();
        selected.addView(Ui.title(host, device.optString("name")));
        String detail = store.probeNames.get(device.optString("probe")) + " · " + device.optString("transport").toUpperCase(Locale.ROOT);
        detail += device.has("speed") ? " · " + device.optInt("speed") + " кГц" : " · штатная частота";
        selected.addView(Ui.body(host, detail));
        if (device.has("tap"))
        {
            selected.addView(Ui.body(host, "JTAG TAP " + device.optInt("tap")));
        }
        if (!device.optString("serial").isEmpty())
        {
            selected.addView(Ui.body(host, "S/N " + device.optString("serial")));
        }
        if (store.hasDesktopBinding())
        {
            selected.addView(Ui.body(host, "Привязка к порту ПК. Чтобы работать через OTG, измените устройство или сделайте копию."));
        }
        if (store.target().microsemi)
        {
            selected.addView(Ui.body(host, "Доступно для записи eNVM — " + device.optInt("writableSize", 0) / 128 + " стр."));
        }
        selected.addView(Ui.code(host, store.target().flash.name + " · " + store.target().flash.size / 1024 + " КиБ\n" + store.target().flash.range()));
        selected.addView(Ui.row(host, Ui.button(host, "Изменить", () -> edit(false)), Ui.button(host, "Копировать", () -> edit(true))));
        selected.addView(Ui.primary(host, "Сканировать МК", this::check));
        if ("jtag".equals(device.optString("transport")))
        {
            selected.addView(Ui.button(host, "Сканировать цепочку JTAG", this::scanTaps));
        }
        root.addView(selected);
        root.addView(Ui.row(host, Ui.button(host, "+ Устройство", () -> edit(true, true)), Ui.button(host, "+ Модуль", () -> group(null))));
        for (int i = 0; i < store.groups().length(); ++i)
        {
            module(store.groups().optString(i));
        }
        module("");
        if (store.devices().length() > 1)
        {
            Button remove = Ui.button(host, "Удалить выбранное устройство", this::remove);
            remove.setTextColor(host.getColor(R.color.warning));
            root.addView(remove);
        }
        root.addView(Ui.button(host, "Новый проект", () -> host.changingDevice(() ->
            host.confirm("Новый проект?", "Текущий проект будет заменён. Экспортируйте его, чтобы сохранить копию.", () ->
            {
                try
                {
                    store.newProject();
                    host.profilesChanged();
                }
                catch (IOException | JSONException error)
                {
                    host.error(error.getMessage());
                }
            }))));
        return root;
    }

    /*! \brief Отобразить устройства одного модуля без группового выполнения операций. */
    private void module(String group)
    {
        LinearLayout list = Ui.panel(host);
        TextView title = Ui.title(host, group.isEmpty() ? "Без модуля" : group);
        if (!group.isEmpty())
        {
            list.addView(Ui.row(host, title, Ui.button(host, "Править", () -> group(group))));
        }
        else
        {
            list.addView(title);
        }
        for (int i = 0; i < store.devices().length(); ++i)
        {
            JSONObject item = store.devices().optJSONObject(i);
            if (!group.equals(item.optString("group")))
            {
                continue;
            }
            boolean selected = store.device() == item;
            String titleText = item.optString("name");
            String model = item.optString("target");
            String details = titleText.contains(model) ? "" : model + " · ";
            details += store.probeNames.get(item.optString("probe")) + " · " + item.optString("transport").toUpperCase(Locale.ROOT);
            String name = (selected ? "✓  " : "") + titleText + "\n" + details;
            Button choose = Ui.button(host, name, () ->
            {
                if (!selected)
                {
                    host.changingDevice(() ->
                    {
                        store.select(item);
                        host.profilesChanged();
                    });
                }
                else
                {
                    host.open(MainActivity.FLASH);
                }
            });
            choose.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            choose.setTextColor(host.getColor(selected ? R.color.accent : R.color.text));
            list.addView(choose);
        }
        if (list.getChildCount() > 1 || !group.isEmpty())
        {
            root.addView(list);
        }
    }

    /*! \brief Импортировать проверенную копию, не выполняя сохранённые в ней действия или пути. */
    private void openFile()
    {
        host.selectFile("Проект Firmware Loader", 1024 * 1024, (name, data) ->
        {
            try
            {
                JSONObject incoming = BoardStore.json(data);
                int count = incoming.getJSONArray("devices").length();
                String note = name + " · устройств " + count + ".\nЛокальный проект будет заменён. Файлы прошивок выберите заново на телефоне.";
                host.changingDevice(() -> host.confirm("Открыть проект?", note, () -> replace(incoming, "")));
            }
            catch (IOException | JSONException error)
            {
                host.error("Проверьте JSON проекта. " + error.getMessage());
            }
        });
    }

    /*! \brief Сохранить структуру групп и исходные дополнительные поля проекта. */
    private void save()
    {
        try
        {
            host.saveFile("FirmwareLoader-project.json", store.copy().toString(2).getBytes(StandardCharsets.UTF_8));
        }
        catch (JSONException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \brief Заменить проект только при успешной проверке всех устройств. */
    private void replace(JSONObject project, String id)
    {
        try
        {
            store.loadProject(project, id);
            host.profilesChanged();
        }
        catch (IOException | JSONException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \brief Создать, переименовать или убрать визуальную группу без удаления плат. */
    private void group(String previous)
    {
        EditText name = Ui.field(host, previous == null ? "" : previous, "Имя модуля");
        LinearLayout form = Ui.column(host);
        form.addView(name);
        if (previous != null)
        {
            form.addView(Ui.body(host, "Чтобы убрать модуль и оставить устройства, очистите его имя."));
        }
        host.dialog(new AlertDialog.Builder(host).setTitle(previous == null ? "Новый модуль" : "Изменить модуль")
            .setView(Ui.scroll(form)).setNegativeButton("Отмена", null).setPositiveButton("Сохранить", (dialog, which) ->
            {
                try
                {
                    String value = name.getText().toString().trim();
                    if (value.isEmpty() && previous == null)
                    {
                        throw new JSONException("Укажите имя модуля.");
                    }
                    JSONObject copy = store.copy();
                    JSONArray groups = copy.getJSONArray("groups");
                    for (int i = groups.length() - 1; i >= 0; --i)
                    {
                        if (groups.getString(i).equals(previous))
                        {
                            groups.remove(i);
                        }
                    }
                    if (!value.isEmpty())
                    {
                        groups.put(value);
                    }
                    JSONArray boards = copy.getJSONArray("devices");
                    for (int i = 0; i < boards.length(); ++i)
                    {
                        JSONObject item = boards.getJSONObject(i);
                        if (item.optString("group").equals(previous))
                        {
                            item.put("group", value);
                        }
                    }
                    store.loadProject(copy, store.device().optString("id"));
                    host.open(MainActivity.PROJECT);
                }
                catch (IOException | JSONException error)
                {
                    host.error(error.getMessage());
                }
            }).create());
    }

    /*! \brief Удалить одно устройство с подтверждением. */
    private void remove()
    {
        host.changingDevice(() -> host.confirm("Удалить из проекта?", store.device().optString("name"), () ->
        {
            try
            {
                JSONObject copy = store.copy();
                copy.getJSONArray("devices").remove(activeIndex());
                replace(copy, "");
            }
            catch (JSONException error)
            {
                host.error(error.getMessage());
            }
        }));
    }

    /*! \return Положение активного устройства. */
    private int activeIndex()
    {
        for (int i = 0; i < store.devices().length(); ++i)
        {
            if (store.devices().optJSONObject(i) == store.device())
            {
                return i;
            }
        }
        throw new IllegalStateException("Нет выбранного устройства.");
    }

    /*! \brief Настроить модель, адаптер, транспорт и индивидуальные ограничения записи. */
    private void edit(boolean duplicate)
    {
        edit(duplicate, false);
    }

    /*! \brief Начать с заводской конфигурации или скопировать настройки выбранного устройства без физических привязок. */
    private void edit(boolean duplicate, boolean defaults)
    {
        JSONObject original = defaults ? new JSONObject() : store.device();
        List<String> types = new ArrayList<>(store.probeNames.keySet());
        List<String> targets = new ArrayList<>(store.targets.keySet());
        List<String> labels = new ArrayList<>();
        for (TargetProfile profile : store.targets.values())
        {
            labels.add(profile.name);
        }
        List<String> modules = new ArrayList<>();
        modules.add("Без модуля");
        for (int i = 0; i < store.groups().length(); ++i)
        {
            modules.add(store.groups().optString(i));
        }
        LinearLayout form = Ui.column(host);
        String initialName = duplicate && !defaults ? original.optString("name") + " · копия" : original.optString("name");
        EditText name = Ui.field(host, initialName, "Имя устройства");
        Spinner module = Ui.list(host, modules.toArray(new String[0]), modules.indexOf(store.device().optString("group")));
        String initialTarget = original.optString("target", "STM32F405RG");
        Spinner target = Ui.list(host, labels.toArray(new String[0]), targets.indexOf(initialTarget));
        Spinner type = Ui.list(host, store.probeNames.values().toArray(new String[0]), types.indexOf(original.optString("probe", "stlink")));
        Spinner protocol = Ui.list(host, new String[] {"SWD", "JTAG"}, "jtag".equals(original.optString("transport")) ? 1 : 0);
        EditText speed = Ui.number(host, original.optString("speed", ""), "Штатная");
        EditText tap = Ui.number(host, original.optString("tap", ""), "Авто");
        EditText serial = Ui.field(host, duplicate ? "" : original.optString("serial"), "Любой адаптер этого типа");
        EditText start = Ui.number(host, original.optString("address", "0x08000000"), "Начало ПЗУ");
        EditText allowed = Ui.number(host, duplicate ? "0" : String.valueOf(original.optInt("writableSize", 0) / 128), "0");
        CheckBox unbind = new CheckBox(host);
        form.addView(name);
        form.addView(Ui.body(host, "Модуль"));
        form.addView(module);
        form.addView(Ui.body(host, "Контроллер"));
        form.addView(target);
        form.addView(Ui.body(host, "Программатор"));
        form.addView(type);
        form.addView(Ui.row(host, Ui.body(host, "Интерфейс"), Ui.body(host, "Частота, кГц")));
        form.addView(Ui.row(host, protocol, speed));
        form.addView(Ui.body(host, "Номер TAP от TDO, с нуля · только JTAG"));
        form.addView(tap);
        form.addView(Ui.body(host, "Серийный номер USB"));
        form.addView(serial);
        if (!duplicate && store.hasDesktopBinding())
        {
            unbind.setText("Снять привязку к порту ПК для работы через USB OTG");
            form.addView(unbind);
        }
        if (!host.usb.currentSerial().isEmpty())
        {
            form.addView(Ui.button(host, "Подставить номер подключённого", () -> serial.setText(host.usb.currentSerial())));
        }
        form.addView(Ui.body(host, "Адрес BIN · при смене МК используется начало ПЗУ"));
        form.addView(start);
        form.addView(Ui.body(host, "SmartFusion · страницы приложения по 128 Б из Libero. Ноль запрещает запись. При смене МК лимит сбрасывается."));
        form.addView(allowed);
        TextView note = Ui.body(host, "");
        note.setTextColor(host.getColor(R.color.warning));
        form.addView(note);
        AlertDialog editor = new AlertDialog.Builder(host).setTitle(defaults ? "Новое устройство" : duplicate ? "Копия устройства" : "Устройство")
            .setView(Ui.scroll(form)).setNegativeButton("Отмена", null).setPositiveButton("Сохранить", null).create();
        host.dialog(editor);
        editor.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(button ->
        {
            try
            {
                JSONObject copy = store.copy();
                JSONArray entries = copy.getJSONArray("devices");
                JSONObject item = duplicate ? new JSONObject().put("id", UUID.randomUUID().toString()) : entries.getJSONObject(activeIndex());
                TargetProfile profile = store.targets.get(targets.get(target.getSelectedItemPosition()));
                String probe = types.get(type.getSelectedItemPosition());
                String transport = protocol.getSelectedItemPosition() == 0 ? "swd" : "jtag";
                if (!profile.accepts(probe, transport))
                {
                    throw new IOException("Сочетание МК, программатора и интерфейса не поддерживается.");
                }
                boolean sameTarget = profile.id.equals(initialTarget);
                int base = sameTarget ? Region.address(start.getText().toString()) : profile.flash.base;
                profile.flash.offset(base, 1);
                int group = module.getSelectedItemPosition();
                item.put("name", name.getText().toString().trim()).put("group", group == 0 ? "" : modules.get(group));
                item.put("probe", probe).put("target", profile.id).put("transport", transport).put("address", Region.hex(base));
                item.put("serial", serial.getText().toString().trim());
                if (unbind.isChecked())
                {
                    item.remove("path");
                    item.remove("flashProPort");
                }
                item.remove("speed");
                item.remove("tap");
                item.remove("writableSize");
                if (!speed.getText().toString().trim().isEmpty())
                {
                    item.put("speed", Region.number(speed.getText().toString(), 1, 50000, "Частота"));
                }
                if ("jtag".equals(transport) && !tap.getText().toString().trim().isEmpty())
                {
                    item.put("tap", Region.number(tap.getText().toString(), 0, 255, "Номер TAP"));
                }
                if (profile.microsemi)
                {
                    int count = sameTarget ? Region.number(allowed.getText().toString(), 0, profile.flash.size / 128, "Страницы eNVM") : 0;
                    item.put("writableSize", count * 128);
                }
                if (duplicate)
                {
                    entries.put(item);
                }
                host.changingDevice(() ->
                {
                    try
                    {
                        store.loadProject(copy, item.optString("id"));
                        editor.dismiss();
                        host.profilesChanged();
                    }
                    catch (IOException | JSONException error)
                    {
                        note.setText(error.getMessage());
                    }
                });
            }
            catch (JSONException | IOException error)
            {
                note.setText(error.getMessage());
            }
        });
    }

    /*! \brief При проверке связи отдельно показать версию адаптера, ID и ревизию. */
    private void check()
    {
        TargetProfile target = store.target();
        host.usb.run("Сканирование МК", false, (link, progress) ->
        {
            if (target.chipId == 0)
            {
                int cpu = target.identify(link);
                return link.version() + "\nCPUID " + Region.hex(cpu) + "\n\nЯдро отвечает. CPUID не определяет точную модель контроллера.";
            }
            int value = link.read32(0xE0042000);
            int family = value & 0xFFF;
            if (value == -1 || family == 0)
            {
                throw new IOException("Не удалось получить достоверный DBGMCU_IDCODE.");
            }
            String id = String.format(Locale.ROOT, "DBGMCU_IDCODE %s\nDEV_ID 0x%03X · REV_ID 0x%04X", Region.hex(value), family, value >>> 16);
            List<String> names = new ArrayList<>();
            for (TargetProfile candidate : store.targets.values())
            {
                if (candidate.chipId == family)
                {
                    names.add(candidate.name);
                }
            }
            String matches = names.isEmpty() ? "Нет соответствия в каталоге." : "Общий ID у профилей\n" + String.join(", ", names);
            String hint = family == target.chipId ? "Сверьте точную модель по маркировке." : "Семейство отличается. Измените профиль в проекте.";
            return link.version() + "\n" + id + "\n\n" + matches + "\n\n" + hint;
        }, result -> host.dialog(new AlertDialog.Builder(host).setTitle("Результат сканирования").setMessage(result)
            .setPositiveButton("Готово", null).setNeutralButton("Изменить профиль", (dialog, which) -> edit(false)).create()));
    }

    /*! \brief Показать фактически обнаруженные TAP, не подставляя индекс при неоднозначной цепи. */
    private void scanTaps()
    {
        host.usb.scan(taps ->
        {
            if (taps.length == 0)
            {
                host.error("Видимые узлы JTAG не найдены.");
                return;
            }
            String text = String.join("\n", taps);
            if ("stlink".equals(store.device().optString("probe")))
            {
                text += "\n\nST-Link сообщает только доступный отладчику IDCODE.";
            }
            host.dialog(new AlertDialog.Builder(host).setTitle("Узлы JTAG").setMessage(text)
                .setPositiveButton("Закрыть", null).setNeutralButton("Изменить TAP", (dialog, which) -> edit(false)).create());
        });
    }
}
