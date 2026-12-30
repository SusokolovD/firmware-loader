/*!
 * \file AdiTransport.java
 * \brief USB-обмен с отладочными адаптерами J-Link и FTDI.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.Closeable;
import java.io.IOException;

/*! \brief Синхронный канал USB выбранного экземпляра программатора. */
interface AdiTransport extends Closeable
{
    /*! \brief Передать всю команду либо сообщить об ошибке. */
    void send(byte[] data) throws IOException;

    /*! \return Количество принятых байтов одного USB-обмена, включая служебные байты FTDI. */
    int receive(byte[] buffer, int offset, int count) throws IOException;

    /*! \brief Выполнить управляющий запрос для выбранного канала FTDI. */
    void control(int request, int value) throws IOException;

    /*! \return Размер USB-пакета входного канала. */
    int packetSize();
}
