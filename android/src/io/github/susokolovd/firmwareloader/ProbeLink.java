/*!
 * \file ProbeLink.java
 * \brief Единый сеанс доступа к памяти Cortex-M поверх автономных драйверов USB.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.Closeable;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/*! \brief Сеанс с единственным выбранным контроллером, принадлежащий рабочему потоку. */
interface ProbeLink extends Closeable
{
    /*! \brief Прочитать ровно length байт в порядке адресов либо сообщить об ошибке. */
    byte[] read(int address, int length) throws IOException;

    /*! \brief Записать блок без обращения к соседним байтам. Для отдельных значений соблюдается ширина доступа. */
    void write(int address, byte[] data) throws IOException;

    /*! \brief Прочитать одно выровненное 32-битное слово ARM. */
    default int read32(int address) throws IOException
    {
        if ((address & 3) != 0)
        {
            throw new IOException("Адрес слова не выровнен.");
        }
        byte[] bytes = read(address, 4);
        if (bytes.length != 4)
        {
            throw new IOException("Неполный ответ при чтении слова.");
        }
        return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).getInt();
    }

    /*! \brief Записать одно выровненное 32-битное слово ARM. */
    default void write32(int address, int value) throws IOException
    {
        if ((address & 3) != 0)
        {
            throw new IOException("Адрес слова не выровнен.");
        }
        write(address, ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(value).array());
    }

    /*! \return Есть ли поддержка однобайтной записи. */
    default boolean supportsByteWrite()
    {
        return true;
    }

    /*! \return Поддерживает ли адаптер атомарную запись полуслова. */
    default boolean supportsHalfwordWrite()
    {
        return false;
    }

    /*! \brief Записать каждый байт отдельной транзакцией на целевой шине. */
    default void writeBytes(int address, byte[] data) throws IOException
    {
        if (!supportsByteWrite())
        {
            throw new IOException("Программатор не поддерживает побайтовую запись.");
        }
        for (int i = 0; i < data.length; ++i)
        {
            write(address + i, new byte[] {data[i]});
        }
    }

    /*! \return Читаемая версия программатора или пустая строка. */
    default String version()
    {
        return "";
    }

    /*! \return Устройства фактически обнаруженной цепочки JTAG. */
    default String[] taps()
    {
        return new String[0];
    }
}
