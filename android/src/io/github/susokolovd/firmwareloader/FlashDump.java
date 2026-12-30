/*!
 * \file FlashDump.java
 * \brief Адреса и байты Flash для просмотра на телефоне.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.util.Locale;

/*! \brief Формат шестнадцатеричного дампа с группировкой по четыре байта. */
final class FlashDump
{
    private static final String HEX = "0123456789ABCDEF";

    /*! \brief Вспомогательный класс со статическими методами. */
    private FlashDump()
    {
    }

    /*! \return Количество символов в строке с адресом и промежутками между словами. */
    static int lineLength(int columns)
    {
        return 10 + 3 * columns - 1 + (columns - 1) / 4;
    }

    /*! \return Число байтов в строке с учётом ширины экрана и масштаба системного шрифта. */
    static int columns(float available, float characterWidth)
    {
        if (available >= lineLength(16) * characterWidth)
        {
            return 16;
        }
        return available >= lineLength(8) * characterWidth ? 8 : 4;
    }

    /*! \brief Представить байты в порядке возрастания адресов без перестановки внутри слов. */
    static String format(byte[] data, int columns)
    {
        return format(data, columns, StLinkReader.FLASH_ADDRESS);
    }

    /*! \brief Представить содержимое текущего окна памяти с произвольного начального адреса. */
    static String format(byte[] data, int columns, int address)
    {
        StringBuilder text = new StringBuilder();
        for (int i = 0; i < data.length; ++i)
        {
            if (i % columns == 0)
            {
                if (i != 0)
                {
                    text.append('\n');
                }
                text.append(String.format(Locale.ROOT, "%08X  ", address + i));
            }
            else
            {
                text.append(i % 4 == 0 ? "  " : " ");
            }
            int value = data[i] & 0xFF;
            text.append(HEX.charAt(value >>> 4)).append(HEX.charAt(value & 15));
        }
        return text.toString();
    }
}
