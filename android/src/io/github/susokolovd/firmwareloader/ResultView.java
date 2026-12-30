/*!
 * \file ResultView.java
 * \brief Перелистываемый просмотр 256-байтных фрагментов без форматирования всего дампа в строку.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.text.Spannable;
import android.text.SpannableString;
import android.text.style.ForegroundColorSpan;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Arrays;
import java.util.Locale;

/*! \brief Один буфер в порядке адресов. Навигация внутри него не обращается к контроллеру. */
final class ResultView
{
    private final MainActivity host;
    final LinearLayout view;
    private final TextView label;
    private final TextView dump;
    private final View paging;
    private final Button previous;
    private final Button next;
    private final HorizontalScrollView body;
    private int address;
    private int offset;
    private int columns;
    private byte[] bytes;

    /*! \brief Создать панель просмотра, навигации и сохранения выбранного буфера. */
    ResultView(MainActivity host)
    {
        this.host = host;
        view = Ui.column(host);
        label = Ui.body(host, "");
        view.addView(label);
        previous = Ui.button(host, "‹ Назад", () -> render(offset - 256));
        next = Ui.button(host, "Далее ›", () -> render(offset + 256));
        paging = Ui.row(host, previous, next);
        view.addView(paging);
        view.addView(Ui.button(host, "Сохранить BIN", () ->
        {
            if (bytes != null)
            {
                host.saveFile(String.format(Locale.ROOT, "%s-%08X.bin", host.targetId(), address), bytes);
            }
        }));
        body = new HorizontalScrollView(host);
        dump = Ui.code(host, "");
        dump.setTextSize(13);
        dump.setTextColor(host.getColor(R.color.text));
        dump.setLineSpacing(Ui.dp(host, 5), 1);
        body.addView(dump, new HorizontalScrollView.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        view.addView(body);
        body.addOnLayoutChangeListener((widget, l, t, r, b, oldL, oldT, oldR, oldB) ->
        {
            if (r - l != oldR - oldL)
            {
                render(offset);
            }
        });
        clear();
    }

    /*! \brief Скрыть старый результат. */
    void clear()
    {
        view.setVisibility(View.GONE);
        bytes = null;
        offset = 0;
        columns = 0;
        dump.setText(null);
    }

    /*! \brief Открыть буфер, прокрутив к указанному адресу. */
    void display(int base, byte[] data, int position)
    {
        address = base;
        bytes = data;
        columns = 0;
        view.setVisibility(View.VISIBLE);
        paging.setVisibility(data.length > 256 ? View.VISIBLE : View.GONE);
        render((position / 256) * 256);
    }

    /*! \brief Выделить адреса строк и подстроить число столбцов под ширину экрана. */
    private void render(int position)
    {
        if (bytes == null || position < 0 || position >= bytes.length)
        {
            return;
        }
        int count = FlashDump.columns(body.getWidth(), dump.getPaint().measureText("0"));
        if (offset == position && columns == count)
        {
            return;
        }
        offset = position;
        columns = count;
        int end = Math.min(bytes.length, offset + 256);
        label.setText(Region.hex(address + offset) + " – " + Region.hex(address + end - 1) + "  ·  " + bytes.length + " Б");
        previous.setEnabled(offset != 0);
        next.setEnabled(end < bytes.length);
        previous.setAlpha(previous.isEnabled() ? 1f : 0.4f);
        next.setAlpha(next.isEnabled() ? 1f : 0.4f);
        String formatted = FlashDump.format(Arrays.copyOfRange(bytes, offset, end), columns, address + offset);
        SpannableString text = new SpannableString(formatted);
        for (int i = 0; i + 8 <= text.length(); i += FlashDump.lineLength(columns) + 1)
        {
            text.setSpan(new ForegroundColorSpan(host.getColor(R.color.accent)), i, i + 8, Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        }
        dump.setText(text);
        body.scrollTo(0, 0);
    }
}
