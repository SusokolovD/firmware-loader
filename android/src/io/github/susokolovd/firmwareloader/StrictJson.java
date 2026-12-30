/*!
 * \file StrictJson.java
 * \brief Чтение документа JSON с контролем вложенности, размера и уникальности ключей.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.util.JsonReader;
import android.util.JsonToken;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;

/*! \brief Потоковое чтение внешнего проекта, каталога или профиля до передачи данных прикладному валидатору. */
final class StrictJson
{
    private static final int MAX_BYTES = 2 * 1024 * 1024;
    private static final int MAX_DEPTH = 16;
    private static final int MAX_ARRAY = 65536;
    private static final int MAX_OBJECT = 1024;
    private int remaining = 131072;
    private final JsonReader reader;

    /*! \brief Ограничения действуют на один документ, включая значения во вложенных массивах. */
    private StrictJson(JsonReader reader)
    {
        this.reader = reader;
    }

    /*! \return Один объект UTF-8. После него недопустимы другие значения и команды. */
    static JSONObject parse(byte[] data) throws IOException
    {
        if (data.length == 0 || data.length > MAX_BYTES)
        {
            throw new IOException("Ожидается непустой документ JSON размером до 2 МиБ.");
        }
        try (JsonReader input = new JsonReader(new InputStreamReader(new ByteArrayInputStream(data), StandardCharsets.UTF_8.newDecoder())))
        {
            input.setLenient(false);
            if (input.peek() != JsonToken.BEGIN_OBJECT)
            {
                throw new IOException("Ожидается один объект JSON.");
            }
            JSONObject result = new StrictJson(input).object(1);
            if (input.peek() != JsonToken.END_DOCUMENT)
            {
                throw new IOException("После объекта JSON обнаружены лишние данные.");
            }
            return result;
        }
        catch (JSONException | IllegalStateException | IllegalArgumentException error)
        {
            throw new IOException("Проверьте синтаксис JSON и типы значений.", error);
        }
    }

    /*! \return Строка без оборванных пар UTF-16 и управляющих символов, повреждающих локальные настройки. */
    private static String text(String value, int limit) throws IOException
    {
        if (value.length() > limit)
        {
            throw new IOException("Слишком длинная строка JSON.");
        }
        for (int i = 0; i < value.length(); ++i)
        {
            char ch = value.charAt(i);
            if (Character.isHighSurrogate(ch) && i + 1 < value.length() && Character.isLowSurrogate(value.charAt(i + 1)))
            {
                ++i;
                continue;
            }
            if (Character.isSurrogate(ch) || ch >= 0xFFFE || (ch < 32 && ch != '\t' && ch != '\n' && ch != '\r'))
            {
                throw new IOException("Недопустимый символ в строке JSON.");
            }
        }
        return value;
    }

    /*! \return Объект без повторяющихся имён. Никогда не перезаписывать поле по второму вхождению. */
    private JSONObject object(int depth) throws IOException, JSONException
    {
        JSONObject row = new JSONObject();
        reader.beginObject();
        while (reader.hasNext())
        {
            if (row.length() >= MAX_OBJECT)
            {
                throw new IOException("Слишком много полей в объекте JSON.");
            }
            String key = text(reader.nextName(), 256);
            if (row.has(key))
            {
                throw new IOException("Поле JSON встречается дважды.");
            }
            row.put(key, value(depth));
        }
        reader.endObject();
        return row;
    }

    /*! \return Массив ограниченной длины, в том числе карта секторов ПЗУ. */
    private JSONArray array(int depth) throws IOException, JSONException
    {
        JSONArray values = new JSONArray();
        reader.beginArray();
        while (reader.hasNext())
        {
            if (values.length() >= MAX_ARRAY)
            {
                throw new IOException("В массиве JSON больше 65 536 элементов.");
            }
            values.put(value(depth));
        }
        reader.endArray();
        return values;
    }

    /*! \return Целые числа без промежуточного округления через double. */
    private static Number number(String token) throws IOException
    {
        if (token.length() > 64)
        {
            throw new IOException("Слишком длинное число в JSON.");
        }
        if (token.indexOf('.') < 0 && token.indexOf('e') < 0 && token.indexOf('E') < 0)
        {
            return Long.valueOf(token);
        }
        double value = Double.parseDouble(token);
        if (Double.isNaN(value) || Double.isInfinite(value))
        {
            throw new IOException("Число JSON вне допустимого диапазона.");
        }
        return value;
    }

    /*! \return Одно значение. Глубина проверяется до рекурсивного спуска и выделения вложенной структуры. */
    private Object value(int depth) throws IOException, JSONException
    {
        if (--remaining < 0)
        {
            throw new IOException("В документе JSON слишком много значений.");
        }
        JsonToken token = reader.peek();
        if (depth >= MAX_DEPTH && (token == JsonToken.BEGIN_ARRAY || token == JsonToken.BEGIN_OBJECT))
        {
            throw new IOException("Вложенность документа JSON превышает 16 уровней.");
        }
        switch (token)
        {
            case BEGIN_OBJECT:
                return object(depth + 1);
            case BEGIN_ARRAY:
                return array(depth + 1);
            case BOOLEAN:
                return reader.nextBoolean();
            case NUMBER:
                return number(reader.nextString());
            case STRING:
                return text(reader.nextString(), MAX_ARRAY);
            case NULL:
                reader.nextNull();
                return JSONObject.NULL;
            default:
                throw new IOException("Ожидается значение JSON.");
        }
    }
}
