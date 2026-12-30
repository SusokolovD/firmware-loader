/*!
 * \file DebugSvd.java
 * \brief Чтение базовых регистров и полей CMSIS-SVD без разрешения внешних ссылок.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import org.xml.sax.Attributes;
import org.xml.sax.InputSource;
import org.xml.sax.SAXException;
import org.xml.sax.helpers.DefaultHandler;

import java.io.IOException;
import java.io.StringReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

import javax.xml.parsers.ParserConfigurationException;
import javax.xml.parsers.SAXParserFactory;

/*! \brief Импорт только прямых описаний 32-битных регистров из области периферии. */
final class DebugSvd extends DefaultHandler
{
    static final int LIMIT = 6 * 1024 * 1024;
    final List<Register> entries = new ArrayList<>();
    final String name;
    int skipped;
    private final String[] stack = new String[32];
    private final StringBuilder token = new StringBuilder();
    private int depth;
    private int elements;
    private int fields;
    private int deviceSize;
    private int peripheralSize;
    private int registerSize;
    private String peripheral;
    private long base;
    private long offset;
    private boolean deviceBlocked;
    private boolean peripheralBlocked;
    private boolean registerBlocked;
    private Register current;
    private String fieldName;
    private int lsb;
    private int msb;
    private int width;

    /*! \brief Битовое поле, проверенное на выход за пределы регистра. */
    private static final class Field
    {
        final String name;
        final int first;
        final int size;

        /*! \brief Сохранить положение поля в одном 32-битном слове. */
        Field(String name, int first, int size)
        {
            this.name = name;
            this.first = first;
            this.size = size;
        }
    }

    /*! \brief Описатель отдельного регистра. Произвольные адреса контроллера из XML не принимаются. */
    static final class Register
    {
        String name;
        int address;
        final List<Field> fields = new ArrayList<>();

        /*! \brief Выполнить один явно запрошенный доступ и получить представление полей из этого же слова. */
        String read(ProbeLink link) throws IOException
        {
            int value = link.read32(address);
            StringBuilder report = new StringBuilder(name).append("  ").append(DebugData.hex(address)).append('\n').append(DebugData.hex(value));
            for (Field field : fields)
            {
                long part = DebugData.u32(value >>> field.first) & ((1L << field.size) - 1);
                report.append("\n").append(field.name).append("  [").append(field.first + field.size - 1).append(':').append(field.first)
                    .append("]  ").append(part);
            }
            return report.toString();
        }
    }

    /*! \brief Принять XML в UTF-8. DTD и объявления сущностей исключаются до вызова парсера. */
    DebugSvd(String name, byte[] input) throws IOException
    {
        this.name = name;
        if (input.length == 0 || input.length > LIMIT)
        {
            throw new IOException("Ожидается SVD в UTF-8 до 6 МиБ.");
        }
        String text = new String(input, StandardCharsets.UTF_8);
        if (text.indexOf('\0') >= 0 || text.contains("<!DOCTYPE") || text.contains("<!ENTITY"))
        {
            throw new IOException("В SVD запрещены DTD, объявления сущностей и нулевые байты.");
        }
        if (text.charAt(0) == '\uFEFF')
        {
            text = text.substring(1);
        }
        try
        {
            SAXParserFactory factory = SAXParserFactory.newInstance();
            factory.setValidating(false);
            factory.newSAXParser().parse(new InputSource(new StringReader(text)), this);
        }
        catch (ParserConfigurationException | SAXException | RuntimeException error)
        {
            throw new IOException("Некорректный или слишком сложный файл SVD.", error);
        }
        if (entries.isEmpty())
        {
            throw new IOException("В SVD нет поддерживаемых регистров для чтения 32 бит.");
        }
    }

    /*! \brief Не обращаться к внешним источникам при любом поведении XML-парсера. */
    @Override
    public InputSource resolveEntity(String publicId, String systemId) throws SAXException
    {
        throw new SAXException("Внешние ссылки SVD запрещены.");
    }

    /*! \brief Проверить путь текущего тега от корня документа. */
    private boolean path(String... names)
    {
        if (depth < names.length)
        {
            return false;
        }
        for (int i = 0; i < names.length; ++i)
        {
            if (!names[i].equals(stack[i]))
            {
                return false;
            }
        }
        return true;
    }

    /*! \brief Начать описание прямого периферийного блока, регистра или поля. */
    @Override
    public void startElement(String uri, String localName, String tag, Attributes attributes) throws SAXException
    {
        if (depth == stack.length || ++elements > 250000)
        {
            throw new SAXException("Слишком много элементов.");
        }
        stack[depth++] = tag;
        token.setLength(0);
        if (!path("device", "peripherals", "peripheral"))
        {
            return;
        }
        if (depth == 3)
        {
            peripheral = "";
            base = -1;
            peripheralSize = deviceSize;
            peripheralBlocked = deviceBlocked || attributes.getValue("derivedFrom") != null;
        }
        else if (depth == 5 && tag.equals("register") && "registers".equals(stack[3]))
        {
            current = new Register();
            offset = -1;
            registerSize = peripheralSize;
            registerBlocked = peripheralBlocked || attributes.getValue("derivedFrom") != null;
        }
        else if (current != null && depth == 7 && tag.equals("field") && "fields".equals(stack[5]))
        {
            fieldName = null;
            lsb = msb = width = -1;
            registerBlocked |= attributes.getValue("derivedFrom") != null;
        }
        else if (depth == 5 && "cluster".equals(tag))
        {
            ++skipped;
        }
    }

    /*! \brief Ограничить длину текста отдельного элемента. */
    @Override
    public void characters(char[] buffer, int start, int count) throws SAXException
    {
        if (token.length() + count > 32768)
        {
            throw new SAXException("Слишком длинное значение.");
        }
        token.append(buffer, start, count);
    }

    /*! \brief Разобрать число в десятичной записи или с префиксом 0x. */
    private static long number(String text)
    {
        try
        {
            long value = text.startsWith("0x") || text.startsWith("0X") ? Long.parseLong(text.substring(2), 16) : Long.parseLong(text);
            return value >= 0 && value <= 0xFFFFFFFFL ? value : -1;
        }
        catch (NumberFormatException ignored)
        {
            return -1;
        }
    }

    /*! \brief Не импортировать регистры с побочными эффектами и не учитывать поля наружных элементов. */
    @Override
    public void endElement(String uri, String localName, String tag) throws SAXException
    {
        String text = token.toString().trim();
        boolean blocked = tag.equals("dim") || tag.equals("readAction") || (tag.equals("access")
            && !(text.equals("read-only") || text.equals("read-write") || text.equals("read-writeOnce")));
        if (depth == 2 && path("device"))
        {
            deviceBlocked |= blocked;
            if (tag.equals("size"))
            {
                deviceSize = (int)number(text);
            }
        }
        if (path("device", "peripherals", "peripheral"))
        {
            if (depth == 4)
            {
                peripheralBlocked |= blocked;
                if (tag.equals("name"))
                {
                    peripheral = text;
                }
                else if (tag.equals("baseAddress"))
                {
                    base = number(text);
                }
                else if (tag.equals("size"))
                {
                    peripheralSize = (int)number(text);
                }
            }
            if (current != null)
            {
                registerBlocked |= blocked;
                if (depth == 6)
                {
                    if (tag.equals("name"))
                    {
                        current.name = text;
                    }
                    else if (tag.equals("addressOffset"))
                    {
                        offset = number(text);
                    }
                    else if (tag.equals("size"))
                    {
                        registerSize = (int)number(text);
                    }
                }
                if (depth == 8 && "field".equals(stack[6]))
                {
                    fieldValue(tag, text);
                }
                if (depth == 7 && "field".equals(tag) && fieldName != null && fieldName.length() <= 80 && lsb >= 0 && lsb < 32)
                {
                    int bits = width > 0 ? width : msb - lsb + 1;
                    if (bits > 0 && bits <= 32 - lsb && current.fields.size() < 64)
                    {
                        if (++fields > 50000)
                        {
                            throw new SAXException("Слишком много полей.");
                        }
                        current.fields.add(new Field(fieldName, lsb, bits));
                    }
                }
                if (depth == 5 && "register".equals(tag))
                {
                    finishRegister();
                }
            }
        }
        --depth;
        token.setLength(0);
    }

    /*! \brief Принять bitOffset/bitWidth, lsb/msb или bitRange. */
    private void fieldValue(String tag, String text)
    {
        switch (tag)
        {
            case "name":
                fieldName = text;
                break;
            case "lsb":
            case "bitOffset":
                lsb = (int)number(text);
                break;
            case "msb":
                msb = (int)number(text);
                break;
            case "bitWidth":
                width = (int)number(text);
                break;
            case "bitRange":
                if (text.matches("\\[[0-9]{1,2}:[0-9]{1,2}\\]"))
                {
                    int split = text.indexOf(':');
                    msb = (int)number(text.substring(1, split));
                    lsb = (int)number(text.substring(split + 1, text.length() - 1));
                }
                break;
            default:
                break;
        }
    }

    /*! \brief Принимать только целые слова в аппаратном диапазоне периферии. */
    private void finishRegister() throws SAXException
    {
        long address = base + offset;
        if (!registerBlocked && !peripheral.isEmpty() && peripheral.length() <= 80 && current.name != null && !current.name.isEmpty()
            && current.name.length() <= 80 && registerSize == 32 && base >= 0x40000000L && offset >= 0 && address < 0x60000000L && (address & 3) == 0)
        {
            if (entries.size() >= 10000)
            {
                throw new SAXException("Слишком много регистров.");
            }
            current.name = peripheral + "." + current.name;
            current.address = (int)address;
            entries.add(current);
        }
        else
        {
            ++skipped;
        }
        current = null;
    }
}
