/*!
 * \file MainActivity.java
 * \brief Основное окно Firmware Loader для автономной работы с Android USB Host.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONException;

import java.io.IOException;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Date;
import java.util.Locale;

/*! \brief Экран проекта, прошивки, памяти, отладки и настроек. */
public final class MainActivity extends Activity implements DebugHost
{
    static final int PROJECT = 0;
    static final int FLASH = 1;
    static final int MEMORY = 2;
    static final int DEBUG = 3;
    static final int SETTINGS = 4;
    private static final String[] LABELS = {"Проект", "Прошивка", "Память", "Отладка", "Ещё"};
    private static final int[] ICONS = {R.drawable.nav_project, R.drawable.nav_flash, R.drawable.nav_memory,
                                        R.drawable.nav_debug, R.drawable.nav_settings};

    BoardStore store;
    UsbHub usb;
    ProjectPane project;
    FlashPane flash;
    MemoryPane memory;
    private SettingsPane settings;
    private DebugPane debug;
    Documents documents;
    private final Button[] navigation = new Button[LABELS.length];
    private final ArrayDeque<String> journal = new ArrayDeque<>();
    private final int[] positions = new int[LABELS.length];
    private int page = -1;
    private boolean foreground;
    private boolean blocked;
    private boolean compact;
    private ScrollView scroll;

    /*! \brief Применить светлую или тёмную палитру ко всем ресурсам до создания элементов. */
    @Override
    protected void attachBaseContext(Context base)
    {
        boolean light = base.getSharedPreferences("firmware-loader", MODE_PRIVATE).getBoolean("light", false);
        Configuration config = new Configuration();
        config.uiMode = light ? Configuration.UI_MODE_NIGHT_NO : Configuration.UI_MODE_NIGHT_YES;
        super.attachBaseContext(base.createConfigurationContext(config));
    }

    /*! \brief Создать панели и подключить существующий проект. */
    @Override
    protected void onCreate(Bundle state)
    {
        super.onCreate(state);
        setContentView(R.layout.main);
        configureInsets();
        try
        {
            store = new BoardStore(this);
        }
        catch (JSONException | IOException error)
        {
            recovery(error.getMessage());
            return;
        }
        usb = new UsbHub(this);
        documents = new Documents(this);
        scroll = findViewById(R.id.scroll);
        LinearLayout row = findViewById(R.id.navigation);
        for (int i = 0; i < navigation.length; ++i)
        {
            final int index = i;
            navigation[i] = Ui.button(this, LABELS[i], () -> open(index));
            row.addView(navigation[i], new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        }
        findViewById(R.id.usb_choice).setOnClickListener(view -> usb.choose());
        findViewById(R.id.active).setOnClickListener(view -> open(PROJECT));
        project = new ProjectPane(this);
        flash = new FlashPane(this);
        memory = new MemoryPane(this);
        debug = new DebugPane(this, this);
        settings = new SettingsPane(this);
        open(state == null ? FLASH : state.getInt("page", FLASH));
        if (Build.VERSION.SDK_INT >= 33)
        {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(0, this::back);
        }
        log("Открыт проект · " + store.device().optString("name"));
    }

    /*! \brief Дать восстановить запуск без очистки данных приложения и с копией повреждённого проекта. */
    private void recovery(String problem)
    {
        SharedPreferences saved = getSharedPreferences("firmware-loader", MODE_PRIVATE);
        AlertDialog.Builder report = new AlertDialog.Builder(this).setTitle("Не удалось открыть проект")
            .setNegativeButton("Закрыть", (dialog, which) -> finish()).setCancelable(false);
        if (saved.contains("project") || saved.contains("profiles"))
        {
            problem += "\n\nМожно вернуться к заводским профилям и новому проекту. Копии прежних данных будут доступны в разделе «Ещё».";
            report.setPositiveButton("Восстановить запуск", (dialog, which) ->
            {
                saved.edit().putString("backupProject", saved.getString("project", "{}"))
                    .putString("backupProfiles", saved.getString("profiles", "[]"))
                    .remove("project").remove("active").remove("profiles").apply();
                recreate();
            });
        }
        report.setMessage(problem).show();
    }

    /*! \brief Защитить навигацию и рабочую область от перекрытия системными панелями. */
    @SuppressWarnings("deprecation")
    private void configureInsets()
    {
        View screen = findViewById(R.id.screen);
        if (getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE)
        {
            compact = true;
            arrangeHeader();
        }
        if (Build.VERSION.SDK_INT >= 30)
        {
            getWindow().setDecorFitsSystemWindows(false);
            screen.setOnApplyWindowInsetsListener((view, insets) ->
            {
                Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                view.setPadding(safe.left, safe.top, safe.right, safe.bottom);
                return insets;
            });
        }
        View content = findViewById(R.id.content);
        content.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) ->
        {
            int side = Math.max(Ui.dp(this, 16), (right - left - Ui.dp(this, 720)) / 2);
            if (side != view.getPaddingLeft())
            {
                view.setPadding(side, Ui.dp(this, 16), side, Ui.dp(this, 32));
            }
        });
    }

    /*! \brief При повороте обновить шапку до измерения дочерних представлений, не разрывая текущую сессию USB. */
    @Override
    public void onConfigurationChanged(Configuration configuration)
    {
        super.onConfigurationChanged(configuration);
        boolean landscape = configuration.orientation == Configuration.ORIENTATION_LANDSCAPE;
        if (landscape != compact)
        {
            compact = landscape;
            arrangeHeader();
        }
    }

    /*! \brief В альбомной ориентации объединить выбор платы и USB в одну строку. */
    private void arrangeHeader()
    {
        LinearLayout screen = findViewById(R.id.screen);
        LinearLayout header = findViewById(R.id.header);
        View active = findViewById(R.id.active);
        findViewById(R.id.app_title).setVisibility(compact ? View.GONE : View.VISIBLE);
        int spacing = Ui.dp(this, compact ? 2 : 8);
        header.setPaddingRelative(Ui.dp(this, 16), spacing, Ui.dp(this, 12), spacing);
        if (compact)
        {
            screen.removeView(active);
            header.addView(active, 1, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        }
        else
        {
            header.removeView(active);
            screen.addView(active, 1, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        }
        navigation();
    }

    /*! \brief Согласовать подписи панели с доступной высотой и выбранной вкладкой. */
    private void navigation()
    {
        for (int i = 0; i < navigation.length; ++i)
        {
            if (navigation[i] != null)
            {
                Ui.navigation(navigation[i], ICONS[i], i == page, compact);
            }
        }
    }

    /*! \brief Выбрать вкладку, сохраняя прокрутку и содержимое полей других вкладок. */
    void open(int index)
    {
        if (blocked)
        {
            return;
        }
        if (page >= 0)
        {
            positions[page] = page == index ? 0 : scroll.getScrollY();
        }
        page = index;
        View selected;
        switch (page)
        {
            case PROJECT:
                selected = project.view();
                break;
            case MEMORY:
                selected = memory.view();
                break;
            case DEBUG:
                selected = debug.view();
                break;
            case SETTINGS:
                selected = settings.view();
                break;
            default:
                selected = flash.view();
                break;
        }
        LinearLayout content = findViewById(R.id.content);
        content.removeAllViews();
        content.addView(selected);
        navigation();
        scroll.post(() -> scroll.scrollTo(0, positions[page]));
    }

    /*! \brief При смене устройства исключить перенос буфера, образа и результатов опроса на другую плату. */
    void profilesChanged()
    {
        flash.reset();
        memory.reset();
        debug.clear();
        usb.rebind();
        for (int i = 0; i < positions.length; ++i)
        {
            positions[i] = 0;
        }
        log("Выбрано устройство · " + store.device().optString("name") + " · " + targetId());
        open(page);
    }

    /*! \brief Сбросить старые дампы и символы перед командой, которая может изменить ПЗУ даже при частичном сбое. */
    void invalidateFlash()
    {
        memory.clear();
        flash.disconnect();
        debug.invalidateFlash();
    }

    /*! \brief Снять устаревшие снимки перед внешней записью ОЗУ. */
    void invalidateRam()
    {
        memory.clear();
        debug.invalidateRam();
    }

    /*! \brief Предупредить о точках останова, которые останутся в прежней плате. */
    void changingDevice(Runnable changed)
    {
        if (debug.hasPoints())
        {
            confirm("На плате установлены точки", "Снимите их на вкладке отладки до смены устройства. Переключиться и оставить точки на плате?", changed);
        }
        else
        {
            changed.run();
        }
    }

    /*! \brief Показать фактическое состояние USB и очистить устаревшие данные. */
    void connectionChanged(boolean changed)
    {
        TextView board = findViewById(R.id.device_name);
        TextView link = findViewById(R.id.link);
        String title = store.device().optString("name");
        String model = store.target().name;
        board.setText(title.contains(model) ? title : title + "  ·  " + model);
        link.setText(usb.description());
        link.setTextColor(getColor(usb.ready() ? R.color.accent : R.color.muted));
        if (changed)
        {
            if (debug.hasPoints())
            {
                message("При отключении USB точки останова остаются на плате.");
            }
            debug.clear();
            flash.disconnect();
            memory.clear();
            log(usb.description());
        }
    }

    /*! \brief Показать ход операции и оставить дисплей включённым до её завершения. */
    void progress(String title, int completed, int total)
    {
        blocked = true;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        findViewById(R.id.progress_panel).setVisibility(View.VISIBLE);
        ProgressBar bar = findViewById(R.id.progress);
        bar.setIndeterminate(total <= 0);
        int value = total > 0 ? (int)(1000L * completed / total) : 0;
        bar.setProgress(value);
        TextView line = findViewById(R.id.progress_text);
        line.setText(title + (total > 0 ? "  ·  " + value / 10 + "%" : ""));
    }

    /*! \brief Вернуть управление пользователю после закрытия ресурсов USB или документа. */
    void idle()
    {
        blocked = false;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        findViewById(R.id.progress_panel).setVisibility(View.GONE);
    }

    /*! \brief Не принимать повторные нажатия и не менять профиль во время операции. */
    @Override
    public boolean dispatchTouchEvent(MotionEvent event)
    {
        return blocked || super.dispatchTouchEvent(event);
    }

    /*! \brief Вести ограниченный журнал текущего сеанса без записи дампов на диск. */
    void log(String text)
    {
        if (journal.size() >= 160)
        {
            journal.removeFirst();
        }
        journal.addLast(new SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(new Date()) + "  " + text);
    }

    /*! \return Журнал в хронологическом порядке. */
    String journal()
    {
        return String.join("\n", journal);
    }

    /*! \brief Показать диалог, только если текущая активность ещё владеет экраном. */
    void dialog(AlertDialog alert)
    {
        if (!isFinishing() && !isDestroyed())
        {
            alert.show();
        }
    }

    /*! \brief Сообщить об ошибке без потери длинного текста. */
    void error(String text)
    {
        log("Ошибка · " + text);
        dialog(new AlertDialog.Builder(this).setTitle("Операция не выполнена").setMessage(text).setPositiveButton("Понятно", null).create());
    }

    /*! \brief Короткий результат операции. */
    @Override
    public void message(String text)
    {
        log(text);
        if (text.length() > 84)
        {
            dialog(new AlertDialog.Builder(this).setTitle("Firmware Loader").setMessage(text).setPositiveButton("Закрыть", null).create());
        }
        else
        {
            Toast.makeText(this, text, Toast.LENGTH_LONG).show();
        }
    }

    /*! \brief Попросить явное подтверждение и привязать его к текущему подключению. */
    @Override
    public void confirm(String title, String detail, Runnable accepted)
    {
        int token = usb.token();
        dialog(new AlertDialog.Builder(this).setTitle(title).setMessage(detail).setNegativeButton("Отмена", null)
            .setPositiveButton("Подтвердить", (dialog, which) ->
            {
                if (token != usb.token() || blocked)
                {
                    error("Подключение изменилось. Проверьте устройство и повторите действие.");
                    return;
                }
                accepted.run();
            }).create());
    }

    /*! \brief Любая команда отладки проходит через ту же проверку целевого МК. */
    @Override
    public <T> void execute(String title, Task<T> task, Done<T> done)
    {
        TargetProfile target = store.target();
        usb.run(title, true, (link, progress) ->
        {
            if (target.microsemi)
            {
                SmartFusionFlash.verifyDevice(link, target.id);
            }
            return task.run(link);
        }, done);
    }

    /*! \brief Системный выбор документа. */
    @Override
    public void selectFile(String title, int maxBytes, FileResult callback)
    {
        documents.select(title, maxBytes, callback);
    }

    /*! \brief Сохранение файла по выбору пользователя. */
    @Override
    public void saveFile(String name, byte[] bytes)
    {
        documents.save(name, bytes);
    }

    /*! \brief Разрешать фоновый опрос только на видимой странице отладки. */
    @Override
    public boolean canPoll()
    {
        return foreground && hasWindowFocus() && page == DEBUG && !blocked && !documents.busy() && usb.authorized();
    }

    /*! \return Модель контроллера из выбранного профиля. */
    @Override
    public String targetId()
    {
        return store.target().id;
    }

    /*! \return Ключ локальных данных текущей платы. */
    @Override
    public String deviceKey()
    {
        return store.key();
    }

    /*! \return Начало ПЗУ в проекте. */
    @Override
    public int flashBase()
    {
        return store.target().flash.base;
    }

    /*! \return Размер ПЗУ в байтах. */
    @Override
    public int flashSize()
    {
        return store.target().flash.size;
    }

    /*! \return Начало первого банка ОЗУ. */
    @Override
    public int ramBase()
    {
        return store.target().ram.length == 0 ? 0 : store.target().ram[0].base;
    }

    /*! \return Размер первого банка ОЗУ. */
    @Override
    public int ramSize()
    {
        return store.target().ram.length == 0 ? 0 : store.target().ram[0].size;
    }

    /*! \brief Перед записью из панели отладки применить те же границы, что и на вкладке памяти. */
    @Override
    public void checkRam(int address, int length) throws IOException
    {
        store.target().checkRam(address, length);
    }

    /*! \brief Проверить подключение при возврате из фона. */
    @Override
    protected void onResume()
    {
        super.onResume();
        foreground = true;
        if (usb != null)
        {
            usb.refresh();
        }
    }

    /*! \brief При сворачивании приостановить автоматический опрос. */
    @Override
    protected void onPause()
    {
        foreground = false;
        super.onPause();
    }

    /*! \brief Сохранить только выбранную вкладку, без дампов и прошивок. */
    @Override
    protected void onSaveInstanceState(Bundle state)
    {
        super.onSaveInstanceState(state);
        state.putInt("page", Math.max(0, page));
    }

    /*! \brief Передать ответ системного диалога службе документов. */
    @SuppressWarnings("deprecation")
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent intent)
    {
        super.onActivityResult(requestCode, resultCode, intent);
        if (documents != null)
        {
            documents.result(requestCode, resultCode, intent);
        }
    }

    /*! \brief Не закрывать приложение обычным нажатием «Назад» во время программирования. */
    private void back()
    {
        if (blocked)
        {
            Toast.makeText(this, "Дождитесь завершения операции.", Toast.LENGTH_SHORT).show();
        }
        else if (page != FLASH)
        {
            open(FLASH);
        }
        else
        {
            changingDevice(this::finish);
        }
    }

    /*! \brief Обработка кнопки «Назад» на старых версиях Android. */
    @SuppressWarnings("deprecation")
    @Override
    public void onBackPressed()
    {
        back();
    }

    /*! \brief Не начинать новых операций после закрытия окна. */
    @Override
    protected void onDestroy()
    {
        if (debug != null)
        {
            debug.clear();
        }
        if (usb != null)
        {
            usb.close();
        }
        super.onDestroy();
    }
}
