/*!
 * \file DebugUi.java
 * \brief Компактные элементы мобильной вкладки отладки.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.text.InputFilter;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.Spinner;
import android.widget.TextView;

import java.io.IOException;

/*! \brief Элементы управления в цветах текущей темы без вложенной вертикальной прокрутки. */
class DebugUi
{
    static final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
    static final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
    final Activity activity;
    final DebugHost host;

    /*! \brief Привязка к текущему окну. */
    DebugUi(Activity activity, DebugHost host)
    {
        this.activity = activity;
        this.host = host;
    }

    /*! \brief Действие, которое может отклонить неверные пользовательские данные. */
    interface Action
    {
        /*! \brief Проверить поля и запустить запрошенное действие. */
        void run() throws IOException;
    }

    /*! \brief Обработчик выбора пункта из списка. */
    interface Selection
    {
        /*! \brief Передать индекс пункта. */
        void select(int index);
    }

    /*! \brief Обработчик текстового ввода. */
    interface Input
    {
        /*! \brief Проверить введённый текст и принять значение. */
        void submit(String value) throws IOException;
    }

    /*! \return Размер в физических пикселях. */
    int dp(int value)
    {
        return Ui.dp(activity, value);
    }

    /*! \brief Добавить элемент с интервалом между соседними элементами. */
    void add(LinearLayout parent, View child, int margin)
    {
        boolean row = parent.getOrientation() == LinearLayout.HORIZONTAL;
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(row ? 0 : MATCH, WRAP, row ? 1 : 0);
        if (row && parent.getChildCount() != 0)
        {
            params.setMarginStart(dp(6));
        }
        else if (!row)
        {
            params.topMargin = dp(margin);
        }
        parent.addView(child, params);
    }

    /*! \return Вертикальный блок или компактная строка. */
    LinearLayout group(LinearLayout parent, boolean row)
    {
        LinearLayout result = row ? Ui.row(activity) : Ui.column(activity);
        if (parent != null)
        {
            add(parent, result, 8);
        }
        return result;
    }

    /*! \brief Вывести пояснение или заголовок текущего раздела. */
    TextView text(LinearLayout parent, String value, boolean title)
    {
        TextView view = title ? Ui.title(activity, value) : Ui.body(activity, value);
        add(parent, view, title ? 12 : 7);
        return view;
    }

    /*! \brief Показать моноширинные данные с горизонтальной прокруткой, без переноса адресов. */
    TextView result(LinearLayout parent, String value)
    {
        HorizontalScrollView area = new HorizontalScrollView(activity);
        area.setBackgroundResource(R.drawable.panel);
        area.setPadding(dp(12), dp(12), dp(12), dp(12));
        area.setHorizontalScrollBarEnabled(true);
        TextView view = Ui.code(activity, value);
        view.setTextSize(13);
        view.setTextColor(activity.getColor(R.color.text));
        view.setLineSpacing(dp(4), 1f);
        view.setGravity(Gravity.START);
        area.addView(view, new ViewGroup.LayoutParams(WRAP, WRAP));
        add(parent, area, 10);
        return view;
    }

    /*! \brief Выполнить локальную проверку ввода с единым отображением ошибок. */
    void run(Action action)
    {
        try
        {
            action.run();
        }
        catch (IOException | NumberFormatException error)
        {
            host.message(error instanceof IOException ? error.getMessage() : "Проверьте числовое значение.");
        }
    }

    /*! \return Кнопка с минимальной высотой зоны нажатия 48 dp. */
    Button button(LinearLayout parent, String label, boolean primary, Action action)
    {
        Runnable click = () -> run(action);
        Button button = primary ? Ui.primary(activity, label, click) : Ui.button(activity, label, click);
        button.setMinWidth(0);
        button.setMinimumWidth(0);
        button.setPadding(dp(5), dp(7), dp(5), dp(7));
        if (!primary)
        {
            button.setTextSize(14);
            GradientDrawable shape = new GradientDrawable();
            shape.setColor(activity.getColor(R.color.surface));
            shape.setCornerRadius(dp(10));
            shape.setStroke(dp(1), activity.getColor(R.color.border));
            button.setBackground(new RippleDrawable(ColorStateList.valueOf(0x305FDEDA), shape, null));
        }
        add(parent, button, 10);
        return button;
    }

    /*! \return Однострочный ввод без автозамены и автокоррекции. */
    EditText field(LinearLayout parent, String hint, String initial)
    {
        EditText edit = Ui.number(activity, initial, hint);
        edit.setFilters(new InputFilter[] {new InputFilter.LengthFilter(128)});
        edit.setSelectAllOnFocus(true);
        add(parent, edit, 4);
        return edit;
    }

    /*! \return Список выбора с начальным значением. */
    Spinner select(LinearLayout parent, String[] choices, int current, String label)
    {
        Spinner spinner = Ui.list(activity, choices, current);
        spinner.setContentDescription(label);
        add(parent, spinner, 4);
        return spinner;
    }

    /*! \brief Открыть список без двусмысленного автоматического выбора. */
    void choose(String title, String[] items, Selection selected)
    {
        if (items.length == 0)
        {
            host.message("Список пуст.");
            return;
        }
        new AlertDialog.Builder(activity).setTitle(title).setItems(items, (dialog, index) -> selected.select(index))
            .setNegativeButton("Отмена", null).show();
    }

    /*! \brief Запросить текстовое значение в отдельном диалоге. */
    void prompt(String title, String value, Input input)
    {
        LinearLayout box = group(null, false);
        box.setPadding(dp(20), 0, dp(20), 0);
        EditText edit = field(box, title, value);
        new AlertDialog.Builder(activity).setTitle(title).setView(box).setPositiveButton("Далее", (dialog, which) ->
            run(() -> input.submit(edit.getText().toString().trim()))).setNegativeButton("Отмена", null).show();
    }
}
