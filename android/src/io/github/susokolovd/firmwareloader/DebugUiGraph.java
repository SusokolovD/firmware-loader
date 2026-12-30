/*!
 * \file DebugUiGraph.java
 * \brief График последних измерений наблюдаемой переменной.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.view.View;

import java.util.Locale;

/*! \brief Линия по последним отсчётам. Разрывы соответствуют нечисловым значениям float. */
final class DebugUiGraph extends View
{
    private final Paint pen = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path curve = new Path();
    private double[] samples = new double[0];

    /*! \brief Использовать служебные цвета темы приложения. */
    DebugUiGraph(Context context)
    {
        super(context);
        pen.setTextSize(12 * getResources().getDisplayMetrics().density);
        pen.setStrokeJoin(Paint.Join.ROUND);
    }

    /*! \brief Получить независимые значения в хронологическом порядке. */
    void update(DebugWatch item)
    {
        samples = item.series(256);
        setContentDescription(DebugData.hex(item.address) + ". Отсчётов на графике — " + samples.length + ".");
        invalidate();
    }

    /*! \brief Подобрать масштаб по конечным значениям и нарисовать общую сетку. */
    @Override
    protected void onDraw(Canvas canvas)
    {
        super.onDraw(canvas);
        float density = getResources().getDisplayMetrics().density;
        float top = 26 * density;
        float bottom = getHeight() - 10 * density;
        float width = getWidth() - 4 * density;
        double min = Double.POSITIVE_INFINITY;
        double max = Double.NEGATIVE_INFINITY;
        for (double sample : samples)
        {
            if (Double.isFinite(sample))
            {
                min = Math.min(min, sample);
                max = Math.max(max, sample);
            }
        }
        pen.setColor(getContext().getColor(R.color.border));
        pen.setStrokeWidth(density);
        for (int i = 0; i <= 4; ++i)
        {
            float y = top + (bottom - top) * i / 4;
            canvas.drawLine(0, y, getWidth(), y, pen);
        }
        pen.setStyle(Paint.Style.FILL);
        pen.setColor(getContext().getColor(R.color.muted));
        if (min > max)
        {
            canvas.drawText("Пока нет числовых отсчётов", 0, top, pen);
            return;
        }
        String label = String.format(Locale.ROOT, "Мин. %.6g     Макс. %.6g", min, max);
        canvas.drawText(label, 0, 15 * density, pen);
        pen.setColor(getContext().getColor(R.color.accent));
        pen.setStrokeWidth(1.7f * density);
        curve.reset();
        boolean active = false;
        for (int i = 0; i < samples.length; ++i)
        {
            if (!Double.isFinite(samples[i]))
            {
                active = false;
                continue;
            }

            float x = 2 * density + i * width / Math.max(1, samples.length - 1);
            float y = min == max ? (top + bottom) / 2 : bottom - (float)((samples[i] - min) / (max - min)) * (bottom - top);
            if (active)
            {
                curve.lineTo(x, y);
            }
            else
            {
                curve.moveTo(x, y);
                canvas.drawCircle(x, y, density * 2, pen);
                active = true;
            }
        }
        pen.setStyle(Paint.Style.STROKE);
        canvas.drawPath(curve, pen);
    }
}
