/*!
 * \file SettingsPane.java
 * \brief Профили, шаблоны карты с платы, журнал, внешний вид и сведения о программе.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.AlertDialog;
import android.content.pm.PackageManager;
import android.view.View;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/*! \brief Общие параметры автономного приложения. */
final class SettingsPane
{
    private final MainActivity host;
    private final BoardStore store;
    private final LinearLayout root;

    /*! \brief Привязать настройки к работающему проекту. */
    SettingsPane(MainActivity host)
    {
        this.host = host;
        store = host.store;
        root = Ui.column(host);
    }

    /*! \return Параметры, актуальные при открытии вкладки. */
    View view()
    {
        root.removeAllViews();
        root.addView(Ui.title(host, "Настройки"));
        LinearLayout catalog = Ui.panel(host);
        catalog.addView(Ui.title(host, "Карты памяти"));
        TargetProfile target = store.target();
        StringBuilder text = new StringBuilder(target.name);
        text.append("\n").append(target.flash.name).append(" · ").append(target.flash.size / 1024).append(" КиБ");
        for (Region bank : target.ram)
        {
            text.append("\n").append(bank.name).append(" · ").append(bank.size / 1024).append(" КиБ");
        }
        catalog.addView(Ui.body(host, text.toString()));
        catalog.addView(Ui.row(host, Ui.button(host, "Профили МК", this::profiles), Ui.button(host, "Новый МК", () -> new ProfileEditor(host).show(null))));
        catalog.addView(Ui.button(host, "Определить карту с платы", this::detect));
        catalog.addView(Ui.body(host, "Для импорта JSON или CFG откройте редактор профиля. Перед сохранением проверьте границы памяти."));
        root.addView(catalog);

        LinearLayout options = Ui.panel(host);
        options.addView(Ui.title(host, "Операции"));
        CheckBox word = new CheckBox(host);
        word.setText("STM32F4 · программировать по 32 бита");
        word.setChecked(store.preferences.getBoolean("wordProgramming", false));
        word.setOnCheckedChangeListener((button, checked) -> store.preferences.edit().putBoolean("wordProgramming", checked).apply());
        options.addView(word);
        options.addView(Ui.body(host, "Только при стабильном питании 2,7–3,6 В. Для ST-Link необходимо подтверждение VTref. По умолчанию запись побайтовая."));
        options.addView(Ui.button(host, "Журнал операций", this::journal));
        options.addView(Ui.button(host, "Программаторы и OTG", this::guide));
        if (store.preferences.contains("backupProject"))
        {
            options.addView(Ui.button(host, "Копия проекта до восстановления", () -> host.saveFile("project-recovery.json",
                store.preferences.getString("backupProject", "{}").getBytes(StandardCharsets.UTF_8))));
            options.addView(Ui.button(host, "Копия профилей до восстановления", () -> host.saveFile("profiles-recovery.json",
                store.preferences.getString("backupProfiles", "[]").getBytes(StandardCharsets.UTF_8))));
        }
        root.addView(options);

        LinearLayout about = Ui.panel(host);
        about.addView(Ui.title(host, "О приложении"));
        about.addView(Ui.code(host, "Firmware Loader " + version() + "\nАвтор · SusokolovD"));
        about.addView(Ui.body(host, "Автономная работа через Android USB Host. Файлы открываются только через системный диалог."));
        boolean light = store.preferences.getBoolean("light", false);
        about.addView(Ui.button(host, light ? "Включить тёмную тему" : "Включить светлую тему", () ->
            host.changingDevice(() -> host.confirm("Сменить тему?", "Окно будет пересоздано. Локальные буферы и несохранённые снимки будут закрыты.", () ->
            {
                store.preferences.edit().putBoolean("light", !light).apply();
                host.recreate();
            }))));
        root.addView(about);
        return root;
    }

    /*! \return Версия, помещённая в манифест из VERSION. */
    @SuppressWarnings("deprecation")
    private String version()
    {
        try
        {
            return host.getPackageManager().getPackageInfo(host.getPackageName(), 0).versionName;
        }
        catch (PackageManager.NameNotFoundException ignored)
        {
            return "";
        }
    }

    /*! \brief Выбрать встроенный или пользовательский профиль для редактирования. */
    private void profiles()
    {
        List<String> ids = new ArrayList<>();
        List<String> names = new ArrayList<>();
        for (TargetProfile profile : store.targets.values())
        {
            ids.add(profile.id);
            names.add(profile.name + " · " + profile.flash.size / 1024 + " КиБ");
        }
        host.dialog(new AlertDialog.Builder(host).setTitle("Профили контроллеров")
            .setItems(names.toArray(new String[0]), (dialog, which) -> new ProfileEditor(host).show(ids.get(which)))
            .setNegativeButton("Закрыть", null).create());
    }

    /*! \brief Для известных STM32 считать фактический размер. CPUID MSS не определяет точный вариант A2F. */
    private void detect()
    {
        TargetProfile target = store.target();
        host.usb.run("Чтение параметров МК", true, (link, progress) ->
        {
            if (target.chipId == TargetProfile.F1 || target.chipId == TargetProfile.F4)
            {
                return Stm32Flash.detectSize(link, target.chipId);
            }
            if (target.microsemi)
            {
                return 0;
            }
            throw new IOException("Для этого МК требуется JSON, CFG или карта из документации изготовителя.");
        }, size ->
        {
            try
            {
                JSONObject draft = store.profile(target.id);
                if (size > 0)
                {
                    draft.put("base", "0x08000000").put("size", size);
                    if (target.chipId == TargetProfile.F4)
                    {
                        JSONArray sectors = new JSONArray();
                        int remaining = size;
                        for (int i = 0; remaining > 0; ++i)
                        {
                            int bytes = i < 4 ? 16384 : i == 4 ? 65536 : 131072;
                            remaining -= bytes;
                            sectors.put(bytes);
                        }
                        draft.put("sectors", sectors);
                        draft.remove("pageSize");
                    }
                    else
                    {
                        draft.put("pageSize", 1024);
                        draft.remove("sectors");
                    }
                    draft.put("note", "С платы получен объём Flash. Геометрия взята по семейству, ОЗУ оставлено из профиля.");
                }
                else
                {
                    draft.put("note", "Проверено ядро Cortex-M3. Размеры MSS взяты из выбранного профиля, сверьте их с Libero.");
                }
                new ProfileEditor(host).showDraft(draft);
            }
            catch (JSONException error)
            {
                host.error(error.getMessage());
            }
        });
    }

    /*! \brief Просмотреть ограниченный журнал текущего сеанса и при необходимости сохранить в файл. */
    private void journal()
    {
        LinearLayout form = Ui.column(host);
        String contents = host.journal();
        TextView log = Ui.code(host, contents);
        log.setTextSize(13);
        form.addView(log);
        host.dialog(new AlertDialog.Builder(host).setTitle("Журнал сеанса").setView(Ui.scroll(form))
            .setPositiveButton("Закрыть", null).setNeutralButton("Сохранить TXT", (dialog, which) ->
                host.saveFile("FirmwareLoader-log.txt", contents.getBytes(StandardCharsets.UTF_8))).create());
    }

    /*! \brief Привести реальные ограничения мобильных драйверов без инструкций для Windows. */
    private void guide()
    {
        LinearLayout form = Ui.column(host);
        form.addView(Ui.title(host, "Первое чтение"));
        form.addView(Ui.body(host, host.getString(R.string.setup_probe)));
        form.addView(Ui.body(host, host.getString(R.string.setup_otg)));
        form.addView(Ui.body(host, host.getString(R.string.setup_read)));
        form.addView(Ui.body(host, "Список физических адаптеров открывается кнопкой USB OTG. Номер # действует только до отключения."));
        form.addView(Ui.title(host, "Поддержка адаптеров"));
        form.addView(Ui.body(host, "ST-Link/V2, V2-1, V3 и V3P · SWD, JTAG при наличии соответствующих выводов. По JTAG доступен один IDCODE."));
        form.addView(Ui.body(host, "J-Link · SWD и JTAG. Olimex ARM-USB-TINY-H и Embedded FlashPro5 · JTAG. Номер TAP отсчитывается от TDO с нуля."));
        form.addView(Ui.body(host, "Для SmartFusion MSS нужен прямой доступ к Cortex-M3. Проверьте JTAGSEL. Программирование FPGA не выполняется."));
        form.addView(Ui.body(host, "FlashPro 4 и внешний FlashPro 5 требуют недоступного здесь драйвера. Подмена USB ID не добавляет поддержку."));
        form.addView(Ui.title(host, "Перед записью"));
        form.addView(Ui.body(host, "Сверьте маркировку, питание и карту памяти. Сохраните исходные данные. Остановка ядра влияет на таймеры и watchdog."));
        form.addView(Ui.body(host, "Не закрывайте приложение и не отсоединяйте адаптер до результата. Защита чтения и записи не снимается."));
        host.dialog(new AlertDialog.Builder(host).setTitle("Работа по OTG").setView(Ui.scroll(form)).setPositiveButton("Закрыть", null).create());
    }
}
