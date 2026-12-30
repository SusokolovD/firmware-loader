/*!
 * \file Ui.java
 * \brief Элементы одноколоночной компоновки мобильного приложения.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;

/*! \brief Единые размеры, стили и компоновки для всех разделов. */
final class Ui
{
    /*! \brief Все методы статические. */
    private Ui()
    {
    }

    /*! \return Размер в физических пикселях. */
    static int dp(Context context, int value)
    {
        return Math.round(context.getResources().getDisplayMetrics().density * value);
    }

    /*! \return Компоновка по ширине родителя с заданным отступом сверху. */
    private static LinearLayout.LayoutParams full(Context context, int margin)
    {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        params.topMargin = dp(context, margin);
        return params;
    }

    /*! \return Вертикальная компоновка без фона. */
    static LinearLayout column(Context context)
    {
        LinearLayout column = new LinearLayout(context);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setLayoutParams(full(context, 0));
        return column;
    }

    /*! \return Группа связанных полей. */
    static LinearLayout panel(Context context)
    {
        LinearLayout group = column(context);
        group.setLayoutParams(full(context, 14));
        group.setBackgroundResource(R.drawable.panel);
        int padding = dp(context, 14);
        group.setPadding(padding, padding, padding, padding);
        return group;
    }

    /*! \return Строка равных столбцов с промежутками между ними. */
    static LinearLayout row(Context context, View... items)
    {
        LinearLayout row = new LinearLayout(context);
        row.setLayoutParams(full(context, 6));
        row.setGravity(Gravity.CENTER_VERTICAL);
        for (int i = 0; i < items.length; ++i)
        {
            LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            if (i > 0)
            {
                params.setMarginStart(dp(context, 6));
            }
            row.addView(items[i], params);
        }
        return row;
    }

    /*! \return Прокручиваемая форма с полями для диалога. */
    static ScrollView scroll(LinearLayout form)
    {
        ScrollView scroll = new ScrollView(form.getContext());
        int inset = dp(form.getContext(), 18);
        scroll.setPadding(inset, inset / 2, inset, inset / 2);
        scroll.addView(form);
        return scroll;
    }

    /*! \return Заголовок раздела. */
    static TextView title(Context context, String text)
    {
        TextView label = new TextView(context, null, 0, R.style.Title);
        label.setText(text);
        label.setLayoutParams(full(context, 2));
        return label;
    }

    /*! \return Многострочное пояснение. */
    static TextView body(Context context, String text)
    {
        TextView label = new TextView(context, null, 0, R.style.Body);
        label.setText(text);
        label.setLayoutParams(full(context, 5));
        return label;
    }

    /*! \return Выделяемая моноширинная строка. */
    static TextView code(Context context, String text)
    {
        TextView label = new TextView(context, null, 0, R.style.Code);
        label.setTextIsSelectable(true);
        label.setText(text);
        label.setLayoutParams(full(context, 6));
        return label;
    }

    /*! \return Кнопка основной операции панели. */
    static Button primary(Context context, String text, Runnable click)
    {
        Button button = new Button(context, null, 0, R.style.Action);
        button.setLayoutParams(full(context, 12));
        button.setText(text);
        button.setOnClickListener(view -> click.run());
        return button;
    }

    /*! \return Второстепенная кнопка с областью касания не меньше 48 dp. */
    static Button button(Context context, String text, Runnable click)
    {
        Button button = new Button(context, null, android.R.attr.borderlessButtonStyle);
        button.setLayoutParams(full(context, 5));
        button.setAllCaps(false);
        button.setTextColor(context.getColor(R.color.accent));
        button.setTextSize(15);
        button.setLetterSpacing(0);
        button.setMinimumHeight(dp(context, 48));
        button.setPadding(dp(context, 4), dp(context, 4), dp(context, 4), dp(context, 4));
        button.setText(text);
        button.setOnClickListener(view -> click.run());
        return button;
    }

    /*! \return Текстовое поле с подсказкой и доступным именем. */
    static EditText field(Context context, String value, String hint)
    {
        EditText edit = new EditText(context);
        edit.setLayoutParams(full(context, 2));
        edit.setSingleLine(true);
        edit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        edit.setTextSize(16);
        edit.setHint(hint);
        edit.setContentDescription(hint);
        edit.setText(value);
        edit.setMinimumHeight(dp(context, 48));
        return edit;
    }

    /*! \return Поле адреса или размера без замены символов клавиатурой. */
    static EditText number(Context context, String value, String hint)
    {
        EditText edit = field(context, value, hint);
        edit.setTypeface(Typeface.MONOSPACE);
        edit.setTextSize(15);
        return edit;
    }

    /*! \return Список с выбором одного элемента. */
    static Spinner list(Context context, String[] choices, int index)
    {
        Spinner control = new Spinner(context);
        control.setLayoutParams(full(context, 3));
        ArrayAdapter<String> adapter = new ArrayAdapter<>(context, android.R.layout.simple_spinner_item, choices);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        control.setAdapter(adapter);
        control.setMinimumHeight(dp(context, 48));
        control.setSelection(Math.max(0, index));
        return control;
    }

    /*! \brief Добавить значок и цвет активного раздела. */
    static void navigation(Button button, int icon, boolean selected, boolean compact)
    {
        Context context = button.getContext();
        int color = context.getColor(selected ? R.color.accent : R.color.muted);
        Drawable drawable = context.getDrawable(icon).mutate();
        drawable.setTint(color);
        int edge = dp(context, compact ? 18 : 22);
        drawable.setBounds(0, 0, edge, edge);
        button.setCompoundDrawablesRelative(compact ? drawable : null, compact ? null : drawable, null, null);
        button.setCompoundDrawablePadding(dp(context, 4));
        button.setTextColor(color);
        button.setTextSize(11);
        button.setMinWidth(0);
        button.setMinimumWidth(0);
        button.setGravity(Gravity.CENTER);
        int side = dp(context, compact ? 6 : 0);
        button.setPadding(side, dp(context, compact ? 4 : 9), side, dp(context, compact ? 4 : 8));
        button.setSelected(selected);
    }
}
