/*!
 * \file FlashPane.java
 * \brief Простая прошивка BIN/HEX, проверка платы и чтение начала памяти.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.IOException;
import java.util.HashSet;
import java.util.Locale;
import java.util.Set;

/*! \brief Подготовка образа до запроса USB и подтверждение фактического диапазона изменения. */
final class FlashPane
{
    /*! \brief Частичный результат при успешном чтении ID и ошибке чтения ПЗУ. */
    private static final class Snapshot
    {
        String adapter;
        int id;
        byte[] bytes;
        String error;
    }

    private final MainActivity host;
    private final LinearLayout root;
    private final TextView chip;
    private final TextView fileInfo;
    private final TextView result;
    private final TextView count;
    private final ResultView preview;
    private final Button toggle;
    private final EditText base;
    private final CheckBox reset;
    private final CheckBox series;
    private final Button read;
    private final Button write;
    private final Button compare;
    private final Set<String> completed = new HashSet<>();
    private byte[] raw;
    private String name;
    private FirmwareImage parsed;

    /*! \brief Подготовить элементы простого режима для текущего проекта. */
    FlashPane(MainActivity host)
    {
        this.host = host;
        root = Ui.column(host);
        root.addView(Ui.title(host, "Прошивка"));
        LinearLayout connection = Ui.panel(host);
        chip = Ui.code(host, "");
        read = Ui.button(host, "Прочитать ID и Flash", this::readStart);
        connection.addView(read);
        connection.addView(chip);
        preview = new ResultView(host);
        toggle = Ui.button(host, "Показать дамп", () -> showDump(preview.view.getVisibility() != View.VISIBLE));
        connection.addView(toggle);
        connection.addView(preview.view);
        root.addView(connection);

        LinearLayout file = Ui.panel(host);
        file.addView(Ui.row(host, Ui.title(host, "Образ"), Ui.button(host, "Выбрать файл", this::choose)));
        fileInfo = Ui.body(host, "");
        file.addView(fileInfo);
        file.addView(Ui.body(host, "Начальный адрес BIN"));
        base = Ui.number(host, "", "Адрес в HEX");
        file.addView(base);
        file.addView(Ui.button(host, "Проверить образ без платы", () -> prepare(this::inspect)));
        reset = new CheckBox(host);
        reset.setText("Сброс после проверки записи");
        reset.setChecked(true);
        file.addView(reset);
        series = new CheckBox(host);
        series.setText("Учитывать прошитые UID в серии");
        file.addView(series);
        count = Ui.body(host, "");
        file.addView(count);
        series.setOnCheckedChangeListener((button, checked) -> updateCount());
        write = Ui.primary(host, "Прошить и проверить", () -> prepare(image -> program(image, reset.isChecked(), series.isChecked())));
        file.addView(write);
        compare = Ui.button(host, "Сравнить с платой", () -> prepare(this::compare));
        file.addView(compare);
        root.addView(file);
        result = Ui.body(host, "");
        root.addView(result);
        reset();
    }

    /*! \return Существующая форма с выбранным файлом. */
    View view()
    {
        return root;
    }

    /*! \brief Смена профиля сбрасывает образ и UID текущей серии. */
    void reset()
    {
        raw = null;
        name = null;
        parsed = null;
        completed.clear();
        disconnect();
        base.setEnabled(true);
        base.setText(host.store.device().optString("address", Region.hex(host.flashBase())));
        series.setChecked(false);
        series.setVisibility(supportsUid(host.store.target()) ? View.VISIBLE : View.GONE);
        updateCount();
        String reference = host.store.device().optString("file", "");
        fileInfo.setText(reference.isEmpty() ? "Выберите готовый BIN или Intel HEX." : "Файл из проекта ПК\n" + reference + "\nВыберите его на телефоне.");
        actions(false);
    }

    /*! \brief При физическом отключении сохранить файл для следующей платы серии без старого дампа. */
    void disconnect()
    {
        chip.setText("Связь с МК ещё не проверена");
        chip.setTextColor(host.getColor(R.color.muted));
        read.setText(host.store.target().microsemi ? "Прочитать ID и eNVM" : "Прочитать ID и Flash");
        result.setText("");
        preview.clear();
        toggle.setVisibility(View.GONE);
    }

    /*! \brief Позволить свернуть прочитанные байты, оставив идентификатор рядом с выбором прошивки. */
    private void showDump(boolean visible)
    {
        toggle.setVisibility(View.VISIBLE);
        toggle.setText(visible ? "Свернуть дамп" : "Показать дамп");
        preview.view.setVisibility(visible ? View.VISIBLE : View.GONE);
    }

    /*! \brief Явно показать, доступно ли действие с выбранным файлом. */
    private void actions(boolean enabled)
    {
        for (Button button : new Button[] {write, compare})
        {
            button.setEnabled(enabled);
            button.setAlpha(enabled ? 1f : 0.45f);
        }
    }

    /*! \brief Работа с серией поддерживается только для моделей с известной картой UID. */
    private static boolean supportsUid(TargetProfile target)
    {
        return (target.chipId == TargetProfile.F4 && target.uidAddress == 0x1FFF7A10) ||
               (target.chipId == TargetProfile.F1 && target.uidAddress == 0x1FFFF7E8);
    }

    /*! \brief Вывести число уникальных прошитых устройств. Список живёт в пределах выбранного образа. */
    private void updateCount()
    {
        count.setVisibility(series.isChecked() ? View.VISIBLE : View.GONE);
        count.setText("Проверено плат с этим образом — " + completed.size() + ". Повторная запись одного UID исключена.");
    }

    /*! \brief Прочитать ID и 256 байт без остановки, записи памяти или сброса. */
    private void readStart()
    {
        disconnect();
        TargetProfile target = host.store.target();
        host.usb.run("Чтение ID и начала " + target.flash.name, false, (link, progress) ->
        {
            Snapshot snapshot = new Snapshot();
            snapshot.adapter = link.version();
            snapshot.id = target.identify(link);
            try
            {
                snapshot.bytes = MemoryJobs.read(link, target.flash, target.flash.base, Math.min(256, target.flash.size), progress);
            }
            catch (IOException error)
            {
                snapshot.error = error.getMessage();
            }
            return snapshot;
        }, snapshot ->
        {
            String description = target.chipId == 0 ? "CPUID " + Region.hex(snapshot.id) :
                String.format(Locale.ROOT, "IDCODE %s\nDEV_ID 0x%03X · REV_ID 0x%04X", Region.hex(snapshot.id), snapshot.id & 0xFFF, snapshot.id >>> 16);
            chip.setText(description + "\n" + snapshot.adapter);
            chip.setTextColor(host.getColor(R.color.accent));
            if (snapshot.bytes == null)
            {
                host.error("Прочитан только идентификатор.\n" + snapshot.error);
                return;
            }
            preview.display(target.flash.base, snapshot.bytes, 0);
            showDump(true);
            host.message(target.flash.name + " · прочитано " + snapshot.bytes.length + " Б");
        });
    }

    /*! \brief Выбрать образ через Android Storage Access Framework. */
    private void choose()
    {
        host.selectFile("Образ BIN или Intel HEX", Region.MAX_BYTES, (fileName, bytes) ->
        {
            raw = bytes;
            name = fileName;
            parsed = null;
            result.setText("");
            completed.clear();
            updateCount();
            base.setEnabled(!name.toLowerCase(Locale.ROOT).endsWith(".hex"));
            prepare(null);
        });
    }

    /*! \brief При каждом изменении адреса пересобрать план и повторить проверку диапазона. */
    private void prepare(DebugHost.Done<FirmwareImage> next)
    {
        if (raw == null)
        {
            host.error("Сначала выберите образ BIN или HEX.");
            return;
        }
        try
        {
            int address = base.isEnabled() ? Region.address(base.getText().toString()) : host.flashBase();
            if (parsed != null && (!base.isEnabled() || address == parsed.region.base + parsed.occupied.nextSetBit(0)))
            {
                if (next != null)
                {
                    next.accept(parsed);
                }
                return;
            }
            parsed = null;
            actions(false);
            result.setText("");
            fileInfo.setText(name + "\nОбраз не проверен. Сверьте файл и адрес.");
            host.documents.image(host.store.target().flash, name, address, raw, null, image ->
            {
                parsed = image;
                fileInfo.setText(image.summary());
                actions(true);
                if (next != null)
                {
                    next.accept(image);
                }
            });
        }
        catch (IOException failure)
        {
            parsed = null;
            actions(false);
            result.setText("");
            fileInfo.setText(name + "\n" + failure.getMessage() + "\nПосле исправления нажмите «Проверить образ без платы».");
            host.error(failure.getMessage());
        }
    }

    /*! \brief Показать план операции, который не обращается к USB. */
    private void inspect(FirmwareImage image)
    {
        StringBuilder ranges = new StringBuilder();
        int shown = 0;
        for (int page = image.pages.nextSetBit(0); page >= 0; page = image.pages.nextSetBit(page + 1))
        {
            if (++shown > 16)
            {
                ranges.append("\n…");
                break;
            }
            ranges.append("\n№ ").append(page).append("  ·  ").append(Region.hex(image.region.base + image.region.start(page)))
                  .append("  ·  ").append(image.region.start(page + 1) - image.region.start(page)).append(" Б");
        }
        host.message("Адреса проверены для " + host.targetId() + ". Команды на плату не отправлялись.\n" + image.summary() + ranges);
    }

    /*! \brief Сверить указанные байты с контроллером без записи. */
    private void compare(FirmwareImage image)
    {
        result.setText("");
        host.usb.run("Сравнение с платой", true, (link, progress) ->
        {
            MemoryJobs.compare(link, image, progress);
            return image.occupied.cardinality();
        }, size ->
        {
            result.setText("Совпадает " + size + " Б");
            host.message(result.getText().toString());
        });
    }

    /*! \brief Прочитать и проверить 96-битный UID только в явно включённом режиме серии. */
    private static String uid(ProbeLink link, TargetProfile target) throws IOException
    {
        if (!supportsUid(target))
        {
            throw new IOException("UID недоступен для этого профиля.");
        }
        byte[] data = link.read(target.uidAddress, 12);
        StringBuilder text = new StringBuilder();
        for (byte value : data)
        {
            text.append(String.format(Locale.ROOT, "%02X", value & 0xFF));
        }
        if (data.length != 12 || text.toString().matches("0{24}|F{24}"))
        {
            throw new IOException("Недостоверный UID. Операция отменена.");
        }
        return text.toString();
    }

    /*! \brief Общее подтверждение и проверка для обычного режима, записи BIN и изменённого буфера. */
    void program(FirmwareImage image, boolean restart, boolean trackUid)
    {
        TargetProfile target = host.store.target();
        boolean mss = target.microsemi;
        int writable = host.store.device().optInt("writableSize", 0);
        boolean words = target.chipId == TargetProfile.F4 && host.store.preferences.getBoolean("wordProgramming", false);
        if (!host.usb.ready())
        {
            host.error(host.usb.description());
            return;
        }
        try
        {
            if (mss)
            {
                MemoryJobs.validateMss(target, image, writable);
            }
            else if (!target.stm32Writable())
            {
                throw new IOException("Геометрия не соответствует поддерживаемому драйверу Flash.");
            }
        }
        catch (IOException error)
        {
            host.error(error.getMessage());
            return;
        }
        String confirmation = host.store.device().optString("name") + " · " + target.id + "\n" + host.usb.description()
            + "\n\n" + image.summary() + "\n\nЯдро будет остановлено. "
            + (mss ? "Разрешено страниц eNVM из Libero — " + writable / 128 + ". Подтверждаю модель A2F и отсутствие доступа FPGA и DMA к eNVM. "
                   + "Несохранённые данные страничного буфера eNVM будут отброшены."
                   : "Изменяемые секторы будут стёрты и записаны с сохранением соседних данных.")
            + (words ? "\nРежим x32. Подтверждаю стабильное питание 2,7–3,6 В." : "")
            + (restart ? "\nПосле проверки — системный сброс." : "\nПосле проверки ядро останется остановленным.")
            + "\nНе отключайте питание или USB до конца операции.";
        host.confirm("Записать " + target.flash.name + "?", confirmation, () ->
        {
            host.invalidateFlash();
            Set<String> history = new HashSet<>(completed);
            host.usb.run("Запись и проверка " + target.flash.name, true, (link, progress) ->
            {
                String serial = trackUid ? uid(link, target) : "";
                if (history.contains(serial))
                {
                    throw new IOException("Этот UID уже прошит в текущей серии.");
                }
                String report = mss ? MemoryJobs.programMss(link, target, image, writable, restart, progress)
                                    : MemoryJobs.program(link, target, image, words, restart, progress);
                return new String[] {serial, report};
            }, response ->
            {
                if (trackUid)
                {
                    completed.add(response[0]);
                    updateCount();
                }
                result.setText("Прошито. " + response[1]);
                host.message(result.getText().toString());
            });
        });
    }
}
