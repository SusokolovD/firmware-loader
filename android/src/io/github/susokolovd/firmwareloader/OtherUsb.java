/*!
 * \file OtherUsb.java
 * \brief Подключение J-Link, Olimex ARM-USB-TINY-H и Embedded FlashPro5 через Android USB Host.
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

/*! \brief Один выбранный пользователем USB-интерфейс J-Link либо канал A совместимого FTDI. */
final class OtherUsb implements AdiTransport
{
    private static final int TIMEOUT_MS = 1800;
    private static final int SEGGER = 0x1366;
    private static final int OLIMEX = 0x15BA;
    private static final int TINY_H = 0x002A;
    private static final int MICROSEMI = 0x1514;
    private static final int EMBEDDED_FP5 = 0x2008;
    private final UsbDeviceConnection connection;
    private final UsbInterface usbInterface;
    private final UsbEndpoint input;
    private final UsbEndpoint output;
    private final boolean ftdi;
    private final UsbWriteGuard guard;
    private boolean closed;

    /*! \return Есть ли автономный драйвер для этого USB ID. */
    static boolean supports(UsbDevice device)
    {
        int vid = device.getVendorId();
        int pid = device.getProductId();
        if (vid == OLIMEX)
        {
            return pid == TINY_H;
        }
        if (vid == MICROSEMI && pid == EMBEDDED_FP5)
        {
            return embeddedFlashPro(device);
        }
        return vid == SEGGER && ((pid >= 0x0101 && pid <= 0x0105) || pid == 0x0107 || pid == 0x0108 || (pid >= 0x1010 && pid <= 0x106F));
    }

    /*! \brief Требовать явное имя встроенной версии и четыре канала FT4232H с раздельными парами Bulk. */
    private static boolean embeddedFlashPro(UsbDevice device)
    {
        String product = device.getProductName();
        if (product == null || !"EmbeddedFlashPro5".equalsIgnoreCase(product.replace(" ", "")) || device.getInterfaceCount() != 4)
        {
            return false;
        }
        int mask = 0;
        for (int i = 0; i < 4; ++i)
        {
            UsbInterface channel = device.getInterface(i);
            int number = channel.getId();
            if (number < 0 || number > 3 || channel.getInterfaceClass() != UsbConstants.USB_CLASS_VENDOR_SPEC || channel.getAlternateSetting() != 0)
            {
                return false;
            }
            UsbEndpoint input = endpoint(channel, UsbConstants.USB_DIR_IN);
            UsbEndpoint output = endpoint(channel, UsbConstants.USB_DIR_OUT);
            if (input == null || output == null || input.getAddress() != 0x81 + 2 * number || output.getAddress() != 2 + 2 * number)
            {
                return false;
            }
            mask |= 1 << number;
        }
        return mask == 15;
    }

    /*! \brief Открыть DAP выбранного адаптера без установки драйверов ОС или доступа к другим USB-устройствам. */
    static ProbeLink open(UsbManager manager, UsbDevice device, String transport, int speedKhz, int tapIndex) throws IOException
    {
        boolean swd = "swd".equalsIgnoreCase(transport);
        if (!swd && !"jtag".equalsIgnoreCase(transport))
        {
            throw new IOException("Выберите транспорт SWD или JTAG.");
        }
        if (swd && device.getVendorId() != SEGGER)
        {
            throw new IOException("Для адаптеров FTDI поддерживается JTAG.");
        }
        JtagPort.Pins pins = connect(manager, device, swd, speedKhz);
        try
        {
            AdiMemory.Bus bus = swd ? new JayLinkSwd((JayLinkDevice)pins) : new JtagPort(pins, tapIndex);
            return new AdiMemory(bus, swd);
        }
        catch (IOException | RuntimeException error)
        {
            try
            {
                pins.close();
            }
            catch (IOException secondary)
            {
                error.addSuppressed(secondary);
            }
            throw error;
        }
    }

    /*! \brief Сканировать только цепочку JTAG. Выбор DAP и доступ к памяти не требуются. */
    static String[] scan(UsbManager manager, UsbDevice device, int speedKhz) throws IOException
    {
        try (JtagPort.Pins pins = connect(manager, device, false, speedKhz))
        {
            return JtagPort.scan(pins);
        }
    }

    /*! \brief Открыть совместимый USB-интерфейс и инициализировать контроллер JTAG или SWD. */
    private static JtagPort.Pins connect(UsbManager manager, UsbDevice device, boolean swd, int speedKhz) throws IOException
    {
        OtherUsb usb = new OtherUsb(manager, device);
        try
        {
            if (usb.ftdi)
            {
                return new FtdiMpsse(usb, speedKhz, device.getVendorId() == MICROSEMI);
            }
            return new JayLinkDevice(usb, swd, speedKhz);
        }
        catch (IOException | RuntimeException error)
        {
            usb.close();
            throw error;
        }
    }

    /*! \brief Захватить только подтверждённый интерфейс, не затрагивая VCOM, накопитель или канал B FTDI. */
    private OtherUsb(UsbManager manager, UsbDevice device) throws IOException
    {
        if (!supports(device))
        {
            throw new IOException("Дескрипторы USB не соответствуют поддерживаемому J-Link, Tiny-H или Embedded FlashPro5.");
        }
        if (!manager.hasPermission(device))
        {
            throw new IOException("Нет разрешения Android на работу с программатором.");
        }

        guard = new UsbWriteGuard(device.getDeviceName());
        ftdi = device.getVendorId() != SEGGER;
        UsbInterface selected = null;
        UsbEndpoint rx = null;
        UsbEndpoint tx = null;
        for (int i = 0; i < device.getInterfaceCount(); ++i)
        {
            UsbInterface candidate = device.getInterface(i);
            if (candidate.getInterfaceClass() != UsbConstants.USB_CLASS_VENDOR_SPEC || candidate.getAlternateSetting() != 0)
            {
                continue;
            }
            if (ftdi ? candidate.getId() != 0 : candidate.getInterfaceSubclass() != 0xFF)
            {
                continue;
            }
            UsbEndpoint in = endpoint(candidate, UsbConstants.USB_DIR_IN);
            UsbEndpoint out = endpoint(candidate, UsbConstants.USB_DIR_OUT);
            if (in == null || out == null || (ftdi && (in.getAddress() != 0x81 || out.getAddress() != 0x02)))
            {
                continue;
            }
            if (selected != null)
            {
                throw new IOException("У программатора несколько подходящих интерфейсов. Автовыбор заблокирован.");
            }
            selected = candidate;
            rx = in;
            tx = out;
        }
        if (selected == null)
        {
            throw new IOException("Не найдена подходящая пара каналов USB Bulk.");
        }

        connection = manager.openDevice(device);
        usbInterface = selected;
        input = rx;
        output = tx;
        if (connection == null)
        {
            throw new IOException("Android не открыл программатор. Проверьте OTG и разрешение USB.");
        }
        boolean claimed = false;
        try
        {
            claimed = connection.claimInterface(usbInterface, false);
            if (!claimed)
            {
                throw new IOException("USB-интерфейс занят. Закройте другие программы отладки.");
            }
        }
        finally
        {
            if (!claimed)
            {
                connection.close();
            }
        }
    }

    /*! \return Единственный канал Bulk в указанном направлении либо null при неизвестной топологии. */
    private static UsbEndpoint endpoint(UsbInterface usbInterface, int direction)
    {
        UsbEndpoint candidate = null;
        for (int i = 0; i < usbInterface.getEndpointCount(); ++i)
        {
            UsbEndpoint endpoint = usbInterface.getEndpoint(i);
            if (endpoint.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK && endpoint.getDirection() == direction)
            {
                if (candidate != null)
                {
                    return null;
                }
                candidate = endpoint;
            }
        }
        return candidate;
    }

    /*! \brief Не повторять команду с неизвестным результатом короткой записи USB. */
    @Override
    public void send(byte[] data) throws IOException
    {
        AdiMemory.checkCancellation();
        guard.check();
        try
        {
            if (connection.bulkTransfer(output, data, data.length, TIMEOUT_MS) != data.length)
            {
                throw guard.fail(null);
            }
        }
        catch (RuntimeException error)
        {
            throw guard.fail(error);
        }
    }

    /*! \return Фактическое число принятых байтов, включая короткие ответы. */
    @Override
    public int receive(byte[] buffer, int offset, int count) throws IOException
    {
        AdiMemory.checkCancellation();
        guard.check();
        int result = connection.bulkTransfer(input, buffer, offset, count, TIMEOUT_MS);
        if (result < 0)
        {
            throw new IOException("Программатор не ответил по USB. Проверьте OTG и питание.");
        }
        return result;
    }

    /*! \brief Настроить только канал A FTDI через vendor-запрос USB. */
    @Override
    public void control(int request, int value) throws IOException
    {
        AdiMemory.checkCancellation();
        guard.check();
        if (!ftdi || connection.controlTransfer(0x40, request, value, 1, null, 0, TIMEOUT_MS) != 0)
        {
            throw new IOException("Не удалось настроить канал A FTDI.");
        }
    }

    /*! \return Максимальный размер входного USB-пакета данного адаптера. */
    @Override
    public int packetSize()
    {
        return input.getMaxPacketSize();
    }

    /*! \brief Освободить ресурсы при штатном завершении и при обрыве связи. */
    @Override
    public void close()
    {
        if (!closed)
        {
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
}
