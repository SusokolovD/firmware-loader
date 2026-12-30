/*!
 * \file BoardStore.java
 * \brief Общий с настольным приложением каталог, локальные карты и проект модулей.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.UUID;

/*! \brief Локальный проект без сохранения прошивок, данных платы и разрешений USB. */
final class BoardStore
{
    final SharedPreferences preferences;
    final Map<String, TargetProfile> targets = new LinkedHashMap<>();
    final Map<String, String> probeNames = new LinkedHashMap<>();
    private final Map<String, JSONObject> factory = new LinkedHashMap<>();
    private final Map<String, JSONObject> edited = new LinkedHashMap<>();
    private JSONObject project;
    private JSONObject active;

    /*! \brief Прочитать встроенный каталог и последнюю корректную конфигурацию. */
    BoardStore(Context context) throws IOException, JSONException
    {
        preferences = context.getSharedPreferences("firmware-loader", Context.MODE_PRIVATE);
        JSONObject catalog;
        try (InputStream stream = context.getAssets().open("catalog.json"))
        {
            catalog = json(readAll(stream, 1024 * 1024));
        }
        JSONArray adapters = catalog.getJSONArray("probes");
        for (int i = 0; i < adapters.length(); ++i)
        {
            JSONObject item = adapters.getJSONObject(i);
            probeNames.put(item.getString("id"), item.getString("name"));
        }
        JSONArray defaults = catalog.getJSONArray("targets");
        for (int i = 0; i < defaults.length(); ++i)
        {
            JSONObject item = defaults.getJSONObject(i);
            TargetProfile target = parseTarget(item);
            factory.put(target.id, item);
            targets.put(target.id, target);
        }
        JSONArray local = new JSONArray(preferences.getString("profiles", "[]"));
        for (int i = 0; i < local.length(); ++i)
        {
            JSONObject item = local.getJSONObject(i);
            TargetProfile target = parseTarget(item);
            targets.put(target.id, target);
            edited.put(target.id, item);
        }
        String saved = preferences.getString("project", "");
        if (saved.isEmpty())
        {
            newProject();
        }
        else
        {
            loadProject(new JSONObject(saved), preferences.getString("active", ""));
        }
    }

    /*! \brief Ограничить размер документа, включая документы без известной длины. */
    static byte[] readAll(InputStream input, int limit) throws IOException
    {
        if (input == null)
        {
            throw new IOException("Документ недоступен.");
        }
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        byte[] chunk = new byte[16384];
        for (int n; (n = input.read(chunk)) != -1; )
        {
            if (n <= 0 || n > limit - output.size())
            {
                throw new IOException("Нельзя прочитать файл. Предел размера — " + limit / 1024 + " КиБ.");
            }
            output.write(chunk, 0, n);
        }
        if (output.size() == 0)
        {
            throw new IOException("Пустой файл.");
        }
        return output.toByteArray();
    }

    /*! \brief Разобрать JSON UTF-8 из проекта, сохранённого на ПК. */
    static JSONObject json(byte[] data) throws IOException
    {
        return StrictJson.parse(data);
    }

    /*! \brief Разобрать профиль с явными границами без выполнения выбранных на ПК сценариев. */
    static TargetProfile parseTarget(JSONObject row) throws JSONException, IOException
    {
        String id = row.getString("id").trim();
        if (!id.matches("[A-Za-z0-9._-]{1,72}"))
        {
            throw new IOException("Для ID профиля используйте латинские буквы, цифры, точку, дефис и подчёркивание.");
        }
        int chipId = row.has("chipId") ? Region.address(row.getString("chipId")) : 0;
        int uid = row.has("uidAddress") ? Region.address(row.getString("uidAddress")) : -1;
        boolean mss = row.optBoolean("microsemi", false);
        if (mss && chipId != 0)
        {
            throw new IOException("Для MSS используется CPUID, оставьте DEV_ID пустым.");
        }
        JSONArray sizes = row.optJSONArray("sectors");
        int[] sectors = null;
        if (sizes != null)
        {
            if (sizes.length() > 65536)
            {
                throw new IOException("Слишком много секторов.");
            }
            sectors = new int[sizes.length()];
            for (int i = 0; i < sectors.length; ++i)
            {
                sectors[i] = Region.number(sizes.getString(i), 1, Region.MAX_BYTES, "Размер сектора");
            }
        }
        Region flash = new Region(mss ? "eNVM" : "Flash", Region.address(row.getString("base")),
            Region.number(row.getString("size"), 1, Region.MAX_BYTES, "Объём ПЗУ"), row.optInt("pageSize"), sectors);
        JSONArray areas = row.optJSONArray("ram");
        List<Region> banks = new ArrayList<>();
        if (areas != null)
        {
            for (int i = 0; i < areas.length(); ++i)
            {
                JSONObject bank = areas.getJSONObject(i);
                banks.add(new Region(bank.optString("name", "SRAM"), Region.address(bank.getString("base")),
                    Region.number(bank.getString("size"), 1, Region.MAX_BYTES, "Объём ОЗУ"), bank.optInt("pageSize", 256), null));
            }
        }
        JSONArray adapters = row.getJSONArray("probes");
        List<String> probes = new ArrayList<>();
        for (int i = 0; i < adapters.length(); ++i)
        {
            probes.add(adapters.getString(i));
        }
        return new TargetProfile(id, row.optString("name", id), chipId, uid, mss, flash, banks.toArray(new Region[0]), probes.toArray(new String[0]));
    }

    /*! \return Сохранённая карта или исходный профиль для редактирования копии. */
    JSONObject profile(String id) throws JSONException
    {
        JSONObject row = edited.containsKey(id) ? edited.get(id) : factory.get(id);
        return row == null ? new JSONObject() : new JSONObject(row.toString());
    }

    /*! \brief Сохранить только валидный профиль с возможностью возврата к заводской карте. */
    void saveProfile(JSONObject row) throws IOException, JSONException
    {
        TargetProfile target = parseTarget(row);
        if (targets.size() >= 128 && !targets.containsKey(target.id))
        {
            throw new IOException("В каталоге уже 128 профилей.");
        }
        boolean available = false;
        for (String probe : target.probes)
        {
            available |= probeNames.containsKey(probe);
        }
        if (!available)
        {
            throw new IOException("Профиль не содержит ни одного известного адаптера.");
        }
        verifyProfile(target);
        edited.put(target.id, new JSONObject(row.toString()));
        targets.put(target.id, target);
        persistProfiles();
    }

    /*! \brief Восстановить встроенный профиль либо убрать неиспользуемый пользовательский МК. */
    void restoreProfile(String id) throws JSONException, IOException
    {
        if (factory.containsKey(id))
        {
            TargetProfile target = parseTarget(factory.get(id));
            verifyProfile(target);
            targets.put(id, target);
        }
        else
        {
            for (int i = 0; i < devices().length(); ++i)
            {
                if (id.equals(devices().getJSONObject(i).getString("target")))
                {
                    throw new IOException("Сначала выберите другой профиль у всех устройств проекта.");
                }
            }
            targets.remove(id);
        }
        edited.remove(id);
        persistProfiles();
    }

    /*! \brief Не оставлять нерабочий проект при правке общей карты или её восстановлении. */
    private void verifyProfile(TargetProfile target) throws IOException, JSONException
    {
        if ("STM32F405RG".equals(target.id) && (!target.accepts("stlink", "swd") || target.flash.base != 0x08000000))
        {
            throw new IOException("Профиль нового проекта должен поддерживать ST-Link, SWD и Flash с 0x08000000. Задайте карте новый ID.");
        }
        for (int i = 0; i < devices().length(); ++i)
        {
            JSONObject item = devices().getJSONObject(i);
            if (target.id.equals(item.getString("target")))
            {
                try
                {
                    validateDevice(new JSONObject(item.toString()), target);
                }
                catch (IOException error)
                {
                    throw new IOException("Карта несовместима с устройством «" + item.optString("name") + "». " + error.getMessage(), error);
                }
            }
        }
    }

    /*! \brief Сохранять переопределения отдельно от неизменяемого каталога APK. */
    private void persistProfiles()
    {
        preferences.edit().putString("profiles", new JSONArray(edited.values()).toString()).apply();
    }

    /*! \return Выбранная запись проекта. */
    JSONObject device()
    {
        return active;
    }

    /*! \return Порт из Windows нельзя молча заменить произвольным адаптером Android. */
    boolean hasDesktopBinding()
    {
        return !active.optString("path").trim().isEmpty() || !active.optString("flashProPort").trim().isEmpty();
    }

    /*! \return Выбранная карта памяти. */
    TargetProfile target()
    {
        return targets.get(active.optString("target"));
    }

    /*! \return Список модулей для визуальной группировки. */
    JSONArray groups()
    {
        return project.optJSONArray("groups");
    }

    /*! \return Устройства текущего проекта с сохранением полей настольной версии. */
    JSONArray devices()
    {
        return project.optJSONArray("devices");
    }

    /*! \return Идентификатор проекта и устройства для локальных заметок. */
    String key()
    {
        return project.optString("mobileId") + "." + active.optString("id") + "." + target().id;
    }

    /*! \brief Создать один готовый для чтения профиль по умолчанию. */
    void newProject() throws JSONException, IOException
    {
        JSONObject first = new JSONObject().put("id", "cpu").put("name", "STM32F405RG").put("probe", "stlink")
            .put("group", "Модуль 1").put("transport", "swd").put("target", "STM32F405RG").put("address", "0x08000000");
        loadProject(new JSONObject().put("devices", new JSONArray().put(first)), "cpu");
    }

    /*! \brief Запретить неявное преобразование null, чисел и вложенных объектов в строковые параметры. */
    private static String text(Object value, String field, int limit) throws IOException
    {
        if (!(value instanceof String) || ((String)value).length() > limit || ((String)value).matches("(?s).*[\\p{Cntrl}\\u202A-\\u202E\\u2066-\\u2069].*"))
        {
            throw new IOException("Поле " + field + " должно быть строкой до " + limit + " символов без управляющих знаков.");
        }
        return ((String)value).trim();
    }

    /*! \brief Проверить параметры платы и привести числовые поля к единому представлению для optInt и ПК. */
    private static void validateDevice(JSONObject item, TargetProfile target) throws IOException, JSONException
    {
        String probe = item.getString("probe");
        String transport = item.optString("transport", target.microsemi || "tiny-h".equals(probe) || probe.startsWith("flashpro") ? "jtag" : "swd");
        if (!target.accepts(probe, transport))
        {
            throw new IOException("Профиль " + target.id + " не поддерживает " + probe + " через " + transport + ".");
        }
        if (item.has("speed"))
        {
            item.put("speed", Region.number(item.getString("speed"), 1, 50000, "Частота"));
        }
        if (item.has("tap"))
        {
            if (!"jtag".equals(transport))
            {
                throw new IOException("Номер TAP допустим только для JTAG.");
            }
            item.put("tap", Region.number(item.getString("tap"), 0, 255, "Номер TAP"));
        }
        if (item.has("writableSize"))
        {
            int allowed = Region.number(item.getString("writableSize"), 0, target.flash.size, "Диапазон eNVM");
            if (allowed % 128 != 0 || (!target.microsemi && allowed != 0))
            {
                throw new IOException("Задайте разрешённую длину eNVM целым числом страниц по 128 Б только для SmartFusion.");
            }
            item.put("writableSize", allowed);
        }
        int address = Region.address(item.optString("address", Region.hex(target.flash.base)));
        target.flash.offset(address, 1);
        item.put("transport", transport).put("address", Region.hex(address));
    }

    /*! \brief Проверить весь проект до замены локального состояния и заполнить необязательные поля. */
    void loadProject(JSONObject next, String choice) throws IOException, JSONException
    {
        JSONArray devices = next.getJSONArray("devices");
        if (devices.length() < 1 || devices.length() > 256)
        {
            throw new IOException("В проекте должно быть от 1 до 256 устройств.");
        }
        JSONArray groups = next.has("groups") ? next.getJSONArray("groups") : new JSONArray();
        Set<String> names = new HashSet<>();
        Map<String, String> modules = new LinkedHashMap<>();
        if (groups.length() > 256)
        {
            throw new IOException("В проекте допустимо до 256 модулей.");
        }
        for (int i = 0; i < groups.length(); ++i)
        {
            String name = text(groups.get(i), "groups", 128);
            if (name.isEmpty() || modules.put(name.toLowerCase(Locale.ROOT), name) != null)
            {
                throw new IOException("Пустое или повторяющееся имя модуля.");
            }
            groups.put(i, name);
        }
        JSONObject selected = devices.getJSONObject(0);
        for (int i = 0; i < devices.length(); ++i)
        {
            JSONObject item = devices.getJSONObject(i);
            for (String key : new String[] {"id", "name", "group", "serial", "probe", "target", "transport", "engine",
                                           "address", "flashProPort", "file", "path"})
            {
                if (item.has(key))
                {
                    boolean path = key.equals("file") || key.equals("path");
                    String field = text(item.get(key), key, path ? 4096 : 128);
                    if (!path)
                    {
                        item.put(key, field);
                    }
                }
            }
            TargetProfile target = targets.get(item.getString("target"));
            if (target == null || !probeNames.containsKey(item.getString("probe")))
            {
                throw new IOException("Устройство " + (i + 1) + ". Неизвестный программатор или профиль МК. Сначала импортируйте профиль.");
            }
            String id = item.optString("id", "").trim();
            if (id.isEmpty())
            {
                id = UUID.randomUUID().toString();
            }
            String name = item.optString("name", id).trim();
            String lower = name.toLowerCase(Locale.ROOT);
            if (name.isEmpty() || !names.add(id.toLowerCase(Locale.ROOT)) || (!id.equalsIgnoreCase(name) && !names.add(lower)))
            {
                throw new IOException("Имена и ID устройств должны быть уникальными.");
            }
            String group = item.optString("group", "").trim();
            if (!group.isEmpty())
            {
                String key = group.toLowerCase(Locale.ROOT);
                if (!modules.containsKey(key))
                {
                    if (groups.length() == 256)
                    {
                        throw new IOException("В проекте допустимо до 256 модулей.");
                    }
                    groups.put(group);
                    modules.put(key, group);
                }
                group = modules.get(key);
            }
            validateDevice(item, target);
            item.put("id", id).put("name", name).put("group", group);
            if (id.equals(choice))
            {
                selected = item;
            }
        }
        next.put("groups", groups);
        if (!next.optString("mobileId").matches("[a-fA-F0-9-]{36}"))
        {
            next.put("mobileId", UUID.randomUUID().toString());
        }
        if (next.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8).length > 1024 * 1024)
        {
            throw new IOException("Проект с заполненными параметрами превышает 1 МиБ.");
        }
        project = next;
        select(selected);
    }

    /*! \brief Выбрать устройство и запомнить состояние проекта. */
    void select(JSONObject device)
    {
        active = device;
        preferences.edit().putString("project", project.toString()).putString("active", active.optString("id")).apply();
    }

    /*! \return Независимая копия для редактирования или экспорта. */
    JSONObject copy() throws JSONException
    {
        return new JSONObject(project.toString());
    }
}
