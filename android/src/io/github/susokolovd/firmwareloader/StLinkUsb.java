/*!
 * \file StLinkUsb.java
 * \brief Транспорт ST-Link/V2, ST-Link/V2-1 и STLINK-V3 через Android USB Host.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;

import java.io.IOException;

/*! \brief Занимает только интерфейс отладки на время работы, не захватывая VCP и накопитель. */
final class StLinkUsb implements StLinkReader.Transport
{
    private static final int TIMEOUT_MS = 1800;
    private static final int ENDPOINT_REPLY = 0x81;
    private final int pid;

    private final UsbDeviceConnection connection;
    private final UsbInterface usbInterface;
    private final UsbEndpoint input;
    private final UsbEndpoint output;
    private boolean closed;
    private final UsbWriteGuard guard;

    /*! \return Принадлежит ли устройство поддерживаемому типу программаторов. */
    static boolean supports(UsbDevice device)
    {
        int pid = device.getProductId();
        return device.getVendorId() == 0x0483 && (pid == 0x3748 || StLinkProtocol.isV21(pid) || StLinkProtocol.isV3(pid));
    }

    /*! \return Есть ли команда JTAG в протоколе. Доступность физических линий зависит от разводки платы. */
    static boolean supportsJtag(UsbDevice device)
    {
        return supports(device);
    }

    /*!
     * \brief Подключить адаптер без сброса, с освобождением USB при сбое.
     * \param manager Служба USB Host.
     * \param device Выбранный пользователем адаптер.
     * \param transport Интерфейс swd или jtag.
     * \param speedKhz Предельная частота или ноль для штатной.
     * \param tapIndex Значение -1 или 0 для единственного видимого узла.
     * \return Открытый сеанс, принадлежащий вызывающему коду.
     */
    static ProbeLink open(UsbManager manager, UsbDevice device, String transport, int speedKhz, int tapIndex) throws IOException
    {
        StLinkProtocol session = new StLinkProtocol(new StLinkUsb(manager, device));
        try
        {
            session.connect(transport, speedKhz, tapIndex);
            return session;
        }
        catch (IOException | RuntimeException error)
        {
            try
            {
                session.close();
            }
            catch (IOException | RuntimeException release)
            {
                error.addSuppressed(release);
            }
            throw error;
        }
    }

    /*! \brief Открыть адаптер с выданным пользователем разрешением на USB. */
    StLinkUsb(UsbManager manager, UsbDevice device) throws IOException
    {
        if (!supports(device) || !manager.hasPermission(device))
        {
            throw new IOException("Нет доступа к ST-Link. Разрешите доступ к USB и повторите чтение.");
        }

        guard = new UsbWriteGuard(device.getDeviceName());
        pid = device.getProductId();
        int endpoint = pid == 0x3748 ? 0x02 : 0x01;
        for (int i = 0; i < device.getInterfaceCount(); ++i)
        {
            UsbInterface candidate = device.getInterface(i);
            if (candidate.getId() != 0)
            {
                continue;
            }

            UsbEndpoint reply = bulkEndpoint(candidate, ENDPOINT_REPLY);
            UsbEndpoint command = bulkEndpoint(candidate, endpoint);
            if (reply == null || command == null)
            {
                continue;
            }

            UsbDeviceConnection opened = manager.openDevice(device);
            if (opened == null)
            {
                throw new IOException("Не удалось открыть ST-Link. Проверьте OTG и подключение адаптера.");
            }
            boolean claimed = false;
            try
            {
                claimed = opened.claimInterface(candidate, false);
                if (!claimed)
                {
                    throw new IOException("Интерфейс ST-Link занят. Закройте другие программы для работы с USB.");
                }
            }
            finally
            {
                if (!claimed)
                {
                    opened.close();
                }
            }
            connection = opened;
            usbInterface = candidate;
            input = reply;
            output = command;
            return;
        }
        throw new IOException("Не найдены каналы команд и ответов ST-Link на интерфейсе USB 0.");
    }

    /*! \return PID для выбора формата версии и параметров транспорта. */
    @Override
    public int productId()
    {
        return pid;
    }

    /*! \brief Найти канал команд или ответов по адресу. Отдельный вход трассировки не используется. */
    private static UsbEndpoint bulkEndpoint(UsbInterface usbInterface, int address)
    {
        for (int i = 0; i < usbInterface.getEndpointCount(); ++i)
        {
            UsbEndpoint endpoint = usbInterface.getEndpoint(i);
            if (endpoint.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK && endpoint.getAddress() == address)
            {
                return endpoint;
            }
        }
        return null;
    }

    /*! \brief После сбоя OUT не отправлять даже запрос статуса или выхода. Адаптер может принять его за остаток данных WRITE_MEM. */
    private void transmit(byte[] command) throws IOException
    {
        if (closed)
        {
            throw new IOException("USB-сеанс завершён.");
        }
        guard.check();
        try
        {
            if (connection.bulkTransfer(output, command, command.length, TIMEOUT_MS) != command.length)
            {
                throw guard.fail(null);
            }
        }
        catch (RuntimeException error)
        {
            throw guard.fail(error);
        }
    }

    /*! \brief Передать 16-байтовую команду и данные отдельными USB-транзакциями. */
    @Override
    public void send(byte[] command, byte[] data) throws IOException
    {
        transmit(command);
        transmit(data);
    }

    /*! \brief Выполнить один обмен в рабочем потоке. У команд выхода из режима нет USB-ответа. */
    @Override
    public byte[] exchange(byte[] command, int length) throws IOException
    {
        transmit(command);
        byte[] response = new byte[length];
        if (length > 0)
        {
            int received = connection.bulkTransfer(input, response, length, TIMEOUT_MS);
            if (received < 0)
            {
                throw new IOException("Нет ответа от ST-Link. Проверьте кабель OTG и питание платы.");
            }
            if (received != length)
            {
                throw new IOException("USB передал " + received + " из " + length + " байт. Повторите чтение.");
            }
        }
        return response;
    }

    /*! \brief Освободить интерфейс при любом исходе операции. */
    @Override
    public void close()
    {
        if (closed)
        {
            return;
        }
        closed = true;
        try
        {
            connection.releaseInterface(usbInterface);
        }
        finally
        {
            connection.close();
        }
    }
}
