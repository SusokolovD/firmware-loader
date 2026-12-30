/*!
 * \file MemoryPane.java
 * \brief Расширенное чтение, редактирование буфера, запись и стирание по геометрии МК.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.AlertDialog;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/*! \brief Изменение буфера на телефоне и подтверждаемая запись на плату выполняются раздельно. */
final class MemoryPane
{
    private final MainActivity host;
    private final LinearLayout root;
    private final Button regionButton;
    private final TextView range;
    private final EditText address;
    private final EditText length;
    private final Button pages;
    private final Button write;
    private final Button erase;
    private final LinearLayout actions;
    private final TextView bufferState;
    private final Button writeBuffer;
    private final ResultView preview;
    private Region region;
    private byte[] buffer;
    private byte[] original;
    private int bufferStart;
    private int position;

    /*! \brief Создать форму выбора области и рабочий буфер. */
    MemoryPane(MainActivity host)
    {
        this.host = host;
        root = Ui.column(host);
        root.addView(Ui.title(host, "Память"));
        LinearLayout selection = Ui.panel(host);
        regionButton = Ui.button(host, "", this::chooseRegion);
        pages = Ui.button(host, "Страницы…", () -> choosePages(false));
        selection.addView(Ui.row(host, regionButton, pages));
        range = Ui.body(host, "");
        selection.addView(range);
        address = Ui.number(host, "", "Адрес в HEX");
        length = Ui.number(host, "", "Байты");
        selection.addView(Ui.row(host, Ui.body(host, "Адрес HEX"), Ui.body(host, "Длина, Б")));
        selection.addView(Ui.row(host, address, length));
        selection.addView(Ui.primary(host, "Прочитать", this::read));
        write = Ui.button(host, "Записать BIN", () -> chooseFile(true));
        selection.addView(Ui.row(host, Ui.button(host, "Сравнить BIN", () -> chooseFile(false)), write));
        erase = Ui.button(host, "Стереть секторы…", () -> choosePages(true));
        erase.setTextColor(host.getColor(R.color.warning));
        selection.addView(erase);
        root.addView(selection);

        actions = Ui.column(host);
        actions.addView(Ui.title(host, "Буфер"));
        bufferState = Ui.body(host, "");
        actions.addView(bufferState);
        actions.addView(Ui.row(host, Ui.button(host, "Найти HEX", () -> edit(false)), Ui.button(host, "Изменить HEX", () -> edit(true))));
        writeBuffer = Ui.button(host, "Записать буфер на плату", () -> writeData(bufferStart, buffer, "buffer.bin", original));
        actions.addView(writeBuffer);
        preview = new ResultView(host);
        actions.addView(preview.view);
        root.addView(actions);
        reset();
    }

    /*! \return Существующая форма с буфером. */
    View view()
    {
        return root;
    }

    /*! \brief После смены МК начать с первых байт ПЗУ. */
    void reset()
    {
        select(host.store.target().flash);
    }

    /*! \brief Удалить содержимое буфера при смене подключения. */
    void clear()
    {
        buffer = null;
        original = null;
        writeBuffer.setEnabled(false);
        writeBuffer.setAlpha(0.45f);
        position = 0;
        actions.setVisibility(View.GONE);
        preview.clear();
    }

    /*! \brief Выбрать Flash, один из банков ОЗУ или произвольное чтение. */
    private void chooseRegion()
    {
        TargetProfile target = host.store.target();
        List<String> options = new ArrayList<>();
        options.add(target.flash.name);
        for (Region bank : target.ram)
        {
            options.add(bank.name + " · " + Region.hex(bank.base));
        }
        options.add("Произвольный адрес · чтение");
        host.dialog(new AlertDialog.Builder(host).setTitle("Область памяти").setItems(options.toArray(new String[0]), (dialog, index) ->
        {
            if (index == 0)
            {
                select(target.flash);
            }
            else
            {
                select(index > target.ram.length ? null : target.ram[index - 1]);
            }
        }).create());
    }

    /*! \brief Назначить допустимые операции и адреса для области. */
    private void select(Region next)
    {
        clear();
        region = next;
        regionButton.setText((region == null ? "Адрес" : region.name) + "  ▾");
        range.setText(region == null ? "Только чтение. Обращение к регистрам периферии может изменить их состояние."
                                     : region.range() + "\n" + region.size + " Б · страниц " + region.pages);
        address.setText(Region.hex(region == null ? host.flashBase() : region.base));
        length.setText(String.valueOf(region == null ? 256 : Math.min(256, region.size)));
        pages.setVisibility(region == null ? View.GONE : View.VISIBLE);
        write.setVisibility(region == null ? View.GONE : View.VISIBLE);
        writeBuffer.setVisibility(region == null ? View.GONE : View.VISIBLE);
        erase.setVisibility(region == host.store.target().flash && host.store.target().stm32Writable() ? View.VISIBLE : View.GONE);
    }

    /*! \brief Выбрать непрерывный диапазон страниц с предварительным расчётом фактических адресов. */
    private void choosePages(boolean eraseOnly)
    {
        Region bank = region;
        int suggested = 0;
        try
        {
            suggested = bank.page(bank.offset(Region.address(address.getText().toString()), 1));
        }
        catch (IOException ignored)
        {
            /* При невалидном поле пользователь начнёт выбор с первой страницы. */
        }
        LinearLayout form = Ui.column(host);
        EditText first = Ui.number(host, String.valueOf(suggested), "Первая");
        EditText last = Ui.number(host, String.valueOf(suggested), "Последняя");
        form.addView(Ui.body(host, "Первая и последняя включительно. Номера от 0 до " + (bank.pages - 1) + "."));
        form.addView(Ui.row(host, first, last));
        if (bank.pageSize > 0)
        {
            form.addView(Ui.body(host, "Страница — " + bank.pageSize + " Б"));
        }
        else
        {
            StringBuilder table = new StringBuilder();
            for (int i = 0; i < Math.min(bank.pages, 64); ++i)
            {
                table.append(String.format(Locale.ROOT, "%2d  %s  %d Б\n", i, Region.hex(bank.base + bank.start(i)), bank.start(i + 1) - bank.start(i)));
            }
            form.addView(Ui.code(host, table.toString()));
        }
        host.dialog(new AlertDialog.Builder(host).setTitle(eraseOnly ? "Выберите секторы для стирания" : "Диапазон страниц")
            .setView(Ui.scroll(form)).setNegativeButton("Отмена", null).setPositiveButton("Выбрать", (dialog, which) ->
            {
                try
                {
                    int begin = Region.number(first.getText().toString(), 0, bank.pages - 1, "Первая страница");
                    int end = Region.number(last.getText().toString(), begin, bank.pages - 1, "Последняя страница");
                    int start = bank.base + bank.start(begin);
                    int size = bank.start(end + 1) - bank.start(begin);
                    address.setText(Region.hex(start));
                    length.setText(String.valueOf(size));
                    if (eraseOnly)
                    {
                        erase(begin, end, start, size);
                    }
                }
                catch (IOException failure)
                {
                    host.error(failure.getMessage());
                }
            }).create());
    }

    /*! \brief Разрешить отдельное стирание только полных секторов STM32. */
    private void erase(int first, int last, int start, int size)
    {
        if (!host.usb.ready())
        {
            host.error(host.usb.description());
            return;
        }
        TargetProfile target = host.store.target();
        String detail = target.name + "\n" + host.usb.description() + "\n№ " + first + " – " + last + " · " + size + " Б\n"
            + Region.hex(start) + " – " + Region.hex(start + size - 1) + "\n\nДанные в секторах будут потеряны. Ядро останется остановленным.";
        host.confirm("Стереть выбранные секторы?", detail, () ->
        {
            host.invalidateFlash();
            host.usb.run("Стирание и проверка", true, (link, progress) ->
                MemoryJobs.erase(link, target, first, last, progress), host::message);
        });
    }

    /*! \brief Считать текущую область. Для произвольного адреса отдельно предупредить о побочных эффектах. */
    private void read()
    {
        try
        {
            int start = Region.address(address.getText().toString());
            int size = Region.number(length.getText().toString(), 1, Region.MAX_BYTES, "Длина в байтах");
            Region bank = region == null ? new Region("памяти", start, size, size, null) : region;
            bank.offset(start, size);
            Runnable run = () ->
            {
                clear();
                host.usb.run("Чтение памяти", true, (link, progress) -> MemoryJobs.read(link, bank, start, size, progress), data ->
                {
                    buffer = data;
                    bufferStart = start;
                    bufferState.setText("Получено " + data.length + " Б с " + Region.hex(start));
                    preview.display(start, data, 0);
                    actions.setVisibility(View.VISIBLE);
                    host.message("Прочитано " + size + " Б");
                });
            };
            if (region == null)
            {
                host.confirm("Чтение по произвольному адресу", Region.hex(start) + " · " + size +
                    " Б. Чтение регистров периферии может очищать флаги и данные FIFO. Продолжить?", run);
            }
            else
            {
                run.run();
            }
        }
        catch (IOException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \brief Проверить адрес, расширение и фактическую длину выбранного бинарного файла. */
    private void chooseFile(boolean programming)
    {
        host.selectFile("Выберите BIN", Region.MAX_BYTES, (name, data) ->
        {
            try
            {
                if (!name.toLowerCase(Locale.ROOT).endsWith(".bin"))
                {
                    throw new IOException("Для этой операции нужен BIN.");
                }
                int start = Region.address(address.getText().toString());
                if (programming)
                {
                    writeData(start, data, name, null);
                    return;
                }
                Region bank = region == null ? new Region("памяти", start, data.length, data.length, null) : region;
                Runnable run = () -> host.documents.image(bank, name, start, data, null, image ->
                    host.usb.run("Сравнение BIN", true, (link, progress) ->
                {
                    MemoryJobs.compare(link, image, progress);
                    return "Совпадает " + data.length + " Б";
                }, host::message));
                if (region == null)
                {
                    host.confirm("Сравнить с памятью?", Region.hex(start) + " · " + data.length +
                        " Б. Чтение периферии может изменить состояние регистров.", run);
                }
                else
                {
                    run.run();
                }
            }
            catch (IOException error)
            {
                host.error(error.getMessage());
            }
        });
    }

    /*! \brief Записать в исходный диапазон буфера или по адресу BIN после отдельного подтверждения. */
    private void writeData(int start, byte[] bytes, String name, byte[] snapshot)
    {
        Region bank = region;
        TargetProfile target = host.store.target();
        if (bank == null || bytes == null)
        {
            return;
        }
        if (!host.usb.ready())
        {
            host.error(host.usb.description());
            return;
        }
        try
        {
            bank.offset(start, bytes.length);
            if (bank == target.flash)
            {
                host.documents.image(bank, name, start, bytes, snapshot, image -> host.flash.program(image, false, false));
                return;
            }
            target.checkRam(start, bytes.length);
            String detail = host.usb.description() + "\n" + target.name + " · " + bank.name + "\n" + Region.hex(start)
                + " · " + bytes.length + " Б.\nСодержимое ОЗУ будет заменено. Требуется остановленное ядро."
                + (target.microsemi ? "\nПодтверждаю точную модель SmartFusion по маркировке и адреса банка eSRAM." : "");
            host.confirm("Записать в ОЗУ?", detail, () ->
            {
                host.invalidateRam();
                host.usb.run("Запись ОЗУ", true, (link, progress) ->
                {
                    MemoryJobs.writeRam(link, target, bank, start, bytes, snapshot, progress);
                    return "Записано и проверено " + bytes.length + " Б";
                }, host::message);
            });
        }
        catch (IOException error)
        {
            host.error(error.getMessage());
        }
    }

    /*! \brief Найти последовательность или заменить байты только в локальном буфере. */
    private void edit(boolean change)
    {
        if (buffer == null)
        {
            return;
        }
        LinearLayout form = Ui.column(host);
        EditText at = Ui.number(host, Region.hex(bufferStart + position), "Адрес начала");
        EditText sequence = Ui.number(host, "", "Байты HEX, например 01 FF 80");
        form.addView(Ui.body(host, "Буфер " + Region.hex(bufferStart) + " – " + Region.hex(bufferStart + buffer.length - 1)));
        form.addView(at);
        form.addView(sequence);
        host.dialog(new AlertDialog.Builder(host).setTitle(change ? "Изменить буфер" : "Найти с адреса")
            .setView(Ui.scroll(form)).setNegativeButton("Отмена", null).setPositiveButton(change ? "Применить" : "Найти", (dialog, which) ->
            {
                if (buffer == null)
                {
                    return;
                }
                try
                {
                    String hex = sequence.getText().toString().replaceAll("\\s", "");
                    if (hex.isEmpty() || (hex.length() & 1) != 0 || hex.length() > 512 || !hex.matches("[A-Fa-f0-9]+"))
                    {
                        throw new IOException("Введите от 1 до 256 полных байт в HEX.");
                    }
                    byte[] data = new byte[hex.length() / 2];
                    for (int i = 0; i < data.length; ++i)
                    {
                        data[i] = (byte)Integer.parseInt(hex.substring(i * 2, i * 2 + 2), 16);
                    }
                    Region area = new Region("буфера", bufferStart, buffer.length, buffer.length, null);
                    int begin = area.offset(Region.address(at.getText().toString()), data.length);
                    if (change)
                    {
                        if (original == null && region != null)
                        {
                            original = buffer.clone();
                        }
                        System.arraycopy(data, 0, buffer, begin, data.length);
                        writeBuffer.setEnabled(original != null);
                        writeBuffer.setAlpha(original == null ? 0.45f : 1f);
                        position = begin;
                        bufferState.setText("Изменено в буфере с " + Region.hex(bufferStart + position) + ". На плату ещё не записано.");
                    }
                    else
                    {
                        position = find(buffer, data, begin);
                        bufferState.setText("Найдено по адресу " + Region.hex(bufferStart + position));
                    }
                    preview.display(bufferStart, buffer, position);
                }
                catch (IOException error)
                {
                    host.error(error.getMessage());
                }
            }).create());
    }

    /*! \brief Найти первое совпадение за линейное время, включая повторяющиеся байты. */
    private static int find(byte[] data, byte[] pattern, int first) throws IOException
    {
        int[] prefix = new int[pattern.length];
        for (int i = 1, k = 0; i < pattern.length; ++i)
        {
            while (k > 0 && pattern[k] != pattern[i])
            {
                k = prefix[k - 1];
            }
            prefix[i] = pattern[k] == pattern[i] ? ++k : 0;
        }
        for (int i = first, k = 0; i < data.length; ++i)
        {
            while (k > 0 && data[i] != pattern[k])
            {
                k = prefix[k - 1];
            }
            if (data[i] == pattern[k] && ++k == pattern.length)
            {
                return i - k + 1;
            }
        }
        throw new IOException("Последовательность не найдена в буфере.");
    }
}
