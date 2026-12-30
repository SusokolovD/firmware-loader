/*!
 * \file StLinkReader.java
 * \brief Контрольный сценарий чтения STM32F405 и векторов Flash без записи и сброса.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.Closeable;
import java.io.IOException;
import java.util.Locale;

/*! \brief Проверенный сценарий SWD для чтения 256 байт и проверки ID семейства. */
final class StLinkReader
{
    static final int FLASH_ADDRESS = 0x08000000;
    static final int FLASH_SIZE = 256;
    static final int DEVICE_ID = 0x413;

    /*! \brief Командный канал ST-Link, не зависящий от Android. */
    interface Transport extends Closeable
    {
        /*!
         * \brief Передать 16-байтовый пакет и принять ответ.
         * \param command Пакет с нулевым заполнением.
         * \param length Ожидаемая длина. Ноль означает команду без ответа.
         * \return Принятые байты.
         */
        byte[] exchange(byte[] command, int length) throws IOException;

        /*!
         * \brief Передать команду записи и данные двумя отдельными пакетами.
         * \param command 16-байтовая команда.
         * \param data Полезная нагрузка в порядке адресов.
         */
        default void send(byte[] command, byte[] data) throws IOException
        {
            throw new IOException("Этот транспорт ST-Link допускает только чтение.");
        }

        /*! \return USB PID, для проверочного транспорта по умолчанию выбран ST-Link/V2. */
        default int productId()
        {
            return 0x3748;
        }

        /*! \brief Освободить ресурсы канала. */
        @Override
        default void close() throws IOException
        {
        }
    }

    private final Transport transport;
    private String firmware;
    private Integer idCode;

    /*! \brief Создать сеанс с открытым транспортом программатора. */
    StLinkReader(Transport transport)
    {
        this.transport = transport;
    }

    /*! \return Версия программатора или null до получения ответа. */
    String firmware()
    {
        return firmware;
    }

    /*! \return Полный DBGMCU_IDCODE, если чтение регистра прошло успешно. */
    Integer idCode()
    {
        return idCode;
    }

    /*!
     * \brief Определить семейство и при совпадении прочитать начало Flash.
     * \return Ровно 256 байт в порядке адресов.
     */
    byte[] read() throws IOException
    {
        idCode = null;
        StLinkProtocol protocol = new StLinkProtocol(transport);
        try (StLinkProtocol session = protocol)
        {
            session.connect("swd", 0, -1);
            idCode = session.read32(0xE0042000);
            int device = idCode & 0xFFF;
            if (device != DEVICE_ID)
            {
                throw new IOException(String.format(Locale.ROOT,
                    "Получен DEV_ID 0x%03X, ожидался 0x%03X. Чтение Flash отменено.", device, DEVICE_ID));
            }
            return session.read(FLASH_ADDRESS, FLASH_SIZE);
        }
        finally
        {
            firmware = protocol.version();
        }
    }
}
