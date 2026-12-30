/*!
 * \file UsbHub.java
 * \brief Перечисление адаптеров Android USB Host, разрешения и последовательная очередь доступа к плате.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;

import org.json.JSONObject;

import java.io.IOException;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/*! \brief Выбор одной физической сессии. Права на USB запрашиваются после действия пользователя. */
final class UsbHub
{
    /*! \brief Операция с уже открытым адаптером. */
    interface Job<T>
    {
        /*! \brief Выполнить операцию в единственном рабочем потоке. */
        T run(ProbeLink link, Progress progress) throws IOException;
    }

    /*! \brief Настройки подключения фиксируются до открытия системного запроса разрешения. */
    private interface ConnectionTask<T>
    {
        /*! \brief Получить результат выбранного протокола. */
        T run(UsbDevice device, Progress progress) throws IOException;
    }

    private static final ExecutorService QUEUE = Executors.newSingleThreadExecutor();
    private final MainActivity host;
    private final UsbManager usb;
    private final String action;
    private final Handler timer = new Handler(Looper.getMainLooper());
    private final List<UsbDevice> devices = new ArrayList<>();
    private UsbDevice selected;
    private String chosen = "";
    private String reason = "";
    private String usbSerial = "";
    private PendingIntent pending;
    private String requestId;
    private Runnable approved;
    private boolean running;
    private boolean requireChoice;
    private long enumeration;
    private volatile boolean closed;
    private volatile int generation;

    /*! \brief Повторно запросить состояние у системы, не доверяя входящим полям Intent. */
    private final BroadcastReceiver receiver = new BroadcastReceiver()
    {
        @Override
        @SuppressWarnings("deprecation")
        public void onReceive(Context context, Intent intent)
        {
            if (action.equals(intent.getAction()) && (pending == null || !requestId.equals(intent.getStringExtra("requestId"))))
            {
                return;
            }
            boolean detached = false;
            if (UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(intent.getAction()) || UsbManager.ACTION_USB_DEVICE_DETACHED.equals(intent.getAction()))
            {
                ++enumeration;
            }
            if (selected != null && UsbManager.ACTION_USB_DEVICE_DETACHED.equals(intent.getAction()))
            {
                UsbDevice previous = Build.VERSION.SDK_INT >= 33 ? intent.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice.class)
                                                                 : intent.getParcelableExtra(UsbManager.EXTRA_DEVICE);
                detached = previous == null || selected.getDeviceName().equals(previous.getDeviceName());
            }
            refresh(detached);
            if (action.equals(intent.getAction()) && pending != null)
            {
                Runnable request = approved;
                timer.removeCallbacksAndMessages(null);
                pending = null;
                requestId = null;
                approved = null;
                if (selected == null || !usb.hasPermission(selected))
                {
                    host.idle();
                    host.error("Доступ к USB не предоставлен. Повторите действие и разрешите доступ к выбранному адаптеру.");
                    return;
                }
                request.run();
            }
        }
    };

    /*! \brief Подписаться на подключение и отключение устройств USB. */
    UsbHub(MainActivity host)
    {
        this.host = host;
        usb = host.getSystemService(UsbManager.class);
        action = host.getPackageName() + ".USB_PERMISSION";
        IntentFilter filter = new IntentFilter(action);
        filter.addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED);
        filter.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
        if (Build.VERSION.SDK_INT >= 33)
        {
            host.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        }
        else
        {
            host.registerReceiver(receiver, filter);
        }
    }

    /*! \return Идентификатор адаптера из каталога, без обращения к недоступным дескрипторам. */
    static String type(UsbDevice device)
    {
        int vid = device.getVendorId();
        int pid = device.getProductId();
        if (vid == 0x0483 && (StLinkUsb.supports(device) || pid == 0x3744 || pid == 0x374D || pid == 0x3755))
        {
            return "stlink";
        }
        if (vid == 0x1366)
        {
            return "jlink";
        }
        if (vid == 0x15BA && pid == 0x002A)
        {
            return "tiny-h";
        }
        if (vid == 0x1514)
        {
            if (pid == 0x2008)
            {
                return "flashpro5";
            }
            if (pid == 0x2006 || pid == 0x2007)
            {
                return "flashpro4";
            }
        }
        return "";
    }

    /*! \return Адрес шины и серийный номер, если доступ уже был разрешён. */
    private String describe(UsbDevice device)
    {
        String name = host.store.probeNames.get(type(device));
        String sn = serial(device);
        return (name == null ? "USB" : name)
            + String.format(Locale.ROOT, " · %04X:%04X · #%d", device.getVendorId(), device.getProductId(), device.getDeviceId())
            + (sn.isEmpty() ? "" : "\n" + sn);
    }

    /*! \brief Запрашивать серийный номер только при выданном разрешении. */
    private String serial(UsbDevice device)
    {
        try
        {
            if (usb.hasPermission(device))
            {
                String value = device.getSerialNumber();
                if (value != null && value.trim().matches("[ -~]{1,128}"))
                {
                    return value.trim();
                }
            }
        }
        catch (SecurityException | IllegalStateException ignored)
        {
            /* Разрешение исчезает вместе с физическим подключением. */
        }
        return "";
    }

    /*! \return Отображаемое состояние USB без утверждения о доступности МК. */
    String description()
    {
        if (selected == null)
        {
            return reason;
        }
        return describe(selected).replace('\n', ' ') + " · " + host.store.device().optString("transport").toUpperCase(Locale.ROOT);
    }

    /*! \return Доступный серийный номер для явного закрепления адаптера в проекте. */
    String currentSerial()
    {
        return usbSerial;
    }

    /*! \return Текущий токен физической привязки для проверки отложенных подтверждений. */
    int token()
    {
        return generation;
    }

    /*! \return Идёт запрос доступа или обмен с адаптером. */
    boolean busy()
    {
        return running || pending != null;
    }

    /*! \return Выбран единственный поддерживаемый адаптер. */
    boolean ready()
    {
        return selected != null;
    }

    /*! \return Опрос разрешён без системного диалога. */
    boolean authorized()
    {
        String pinned = host.store.device().optString("serial");
        return !busy() && selected != null && usb.hasPermission(selected) && !host.store.hasDesktopBinding()
            && (pinned.isEmpty() || pinned.equalsIgnoreCase(usbSerial));
    }

    /*! \brief Показать выбор физического подключения с учётом устройств одного типа. */
    void choose()
    {
        if (closed || busy())
        {
            return;
        }
        refresh();
        if (devices.isEmpty())
        {
            host.error(reason);
            return;
        }
        String[] labels = new String[devices.size()];
        String[] numbers = new String[devices.size()];
        List<UsbDevice> snapshot = new ArrayList<>(devices);
        int token = generation;
        long sequence = enumeration;
        for (int i = 0; i < snapshot.size(); ++i)
        {
            numbers[i] = serial(snapshot.get(i));
            labels[i] = describe(snapshot.get(i));
        }
        host.dialog(new AlertDialog.Builder(host).setTitle("Программаторы USB").setItems(labels, (dialog, index) ->
        {
            UsbDevice next = snapshot.get(index);
            UsbDevice current = usb.getDeviceList().get(next.getDeviceName());
            if (token != generation || enumeration != sequence || !sameDevice(next, current) || !numbers[index].equalsIgnoreCase(serial(current)))
            {
                host.error("Список USB изменился. Откройте его ещё раз.");
                return;
            }
            if (!type(next).equals(host.store.device().optString("probe")))
            {
                host.error("В проекте выбран другой тип программатора. Откройте «Проект» и измените устройство.");
                return;
            }
            requireChoice = false;
            chosen = next.getDeviceName();
            refresh();
            if (!ready())
            {
                host.error(reason);
            }
            else if (!usb.hasPermission(selected))
            {
                UsbDevice adapter = selected;
                requestAccess(adapter, () ->
                {
                    host.idle();
                    String number = serial(adapter);
                    host.message(number.isEmpty() ? "USB доступен. Читаемый серийный номер не предоставлен." : "Серийный номер USB · " + number);
                });
            }
        }).setNegativeButton("Закрыть", null).create());
    }

    /*! \brief Сбросить привязку к старому проекту при смене устройства. */
    void rebind()
    {
        chosen = "";
        selected = null;
        requireChoice = false;
        usbSerial = "";
        invalidate();
        refresh();
    }

    /*! \return Путь USB сам по себе не подтверждает, что адаптер не был заменён. */
    private static boolean sameDevice(UsbDevice expected, UsbDevice actual)
    {
        return expected != null && actual != null && expected.getDeviceName().equals(actual.getDeviceName())
            && expected.getVendorId() == actual.getVendorId() && expected.getProductId() == actual.getProductId()
            && expected.getInterfaceCount() == actual.getInterfaceCount();
    }

    /*! \brief Обновить список при возврате приложения на экран и до отправки задания. */
    void refresh()
    {
        refresh(false);
    }

    /*! \brief При исчезновении ранее выбранного адаптера не переключаться на другой автоматически. */
    private void refresh(boolean detached)
    {
        if (closed)
        {
            return;
        }
        String kind = host.store.device().optString("probe");
        String label = host.store.probeNames.get(kind);
        devices.clear();
        UsbDevice next = null;
        reason = "Подключите " + label + " через OTG";
        if (usb == null || !host.getPackageManager().hasSystemFeature(PackageManager.FEATURE_USB_HOST))
        {
            reason = "Телефон не поддерживает USB Host.";
        }
        else
        {
            Map<String, UsbDevice> connected = usb.getDeviceList();
            UsbWriteGuard.refresh(connected.keySet());
            devices.addAll(connected.values());
            devices.sort(Comparator.comparing(UsbDevice::getDeviceName));
            List<UsbDevice> matching = new ArrayList<>();
            boolean present = selected == null;
            for (UsbDevice item : devices)
            {
                if (sameDevice(selected, item))
                {
                    present = usbSerial.isEmpty() || usbSerial.equalsIgnoreCase(serial(item));
                }
                if (kind.equals(type(item)))
                {
                    matching.add(item);
                    if (item.getDeviceName().equals(chosen))
                    {
                        next = item;
                    }
                }
            }
            if (detached || !present)
            {
                chosen = "";
                requireChoice = true;
                next = null;
            }
            if (next == null)
            {
                chosen = "";
                if (matching.size() == 1 && !requireChoice)
                {
                    next = matching.get(0);
                }
                else if (!matching.isEmpty())
                {
                    requireChoice = true;
                    reason = "Выберите " + label + " через «USB OTG»";
                }
            }
            if (next != null && !StLinkUsb.supports(next) && !OtherUsb.supports(next))
            {
                reason = "Для " + describe(next) + " нет совместимого автономного драйвера Android.";
                next = null;
            }
            else if (kind.equals("flashpro4"))
            {
                reason = "FlashPro 4 требует фирменного драйвера. Автономный доступ Android недоступен.";
            }
        }
        boolean changed = next == null ? selected != null : !sameDevice(selected, next);
        selected = next;
        usbSerial = selected == null ? "" : serial(selected);
        if (changed)
        {
            invalidate();
        }
        host.connectionChanged(changed);
    }

    /*! \brief Отменить ожидание разрешения и игнорировать поздние результаты старой сессии. */
    private void invalidate()
    {
        ++generation;
        timer.removeCallbacksAndMessages(null);
        if (pending != null)
        {
            pending.cancel();
            pending = null;
            requestId = null;
            approved = null;
            host.idle();
        }
    }

    /*! \brief Передать явный запрос перечисления JTAG TAP без чтения памяти неподтверждённого МК. */
    void scan(DebugHost.Done<String[]> done)
    {
        JSONObject board = host.store.device();
        int speed = board.optInt("speed", 0);
        if (!"jtag".equals(board.optString("transport")))
        {
            host.error("Для сканирования цепочки выберите JTAG в проекте.");
            return;
        }
        submit("Сканирование JTAG", (device, progress) ->
        {
            if (StLinkUsb.supports(device))
            {
                try (ProbeLink link = StLinkUsb.open(usb, device, "jtag", speed, -1))
                {
                    return link.taps();
                }
            }
            return OtherUsb.scan(usb, device, speed);
        }, done);
    }

    /*! \brief Открыть сеанс выбранного транспорта и по умолчанию сверить идентификатор перед любой операцией. */
    <T> void run(String title, boolean check, Job<T> job, DebugHost.Done<T> done)
    {
        JSONObject board = host.store.device();
        TargetProfile target = host.store.target();
        String kind = board.optString("probe");
        String protocol = board.optString("transport");
        int speed = board.optInt("speed", 0);
        int tap = board.optInt("tap", -1);
        if (!target.accepts(kind, protocol))
        {
            host.error("Этот профиль не поддерживает выбранный программатор или протокол.");
            return;
        }
        submit(title, (device, progress) ->
        {
            try (ProbeLink link = kind.equals("stlink") ? StLinkUsb.open(usb, device, protocol, speed, tap)
                                                        : OtherUsb.open(usb, device, protocol, speed, tap))
            {
                if (check)
                {
                    target.identify(link);
                }
                return job.run(link, progress);
            }
        }, done);
    }

    /*! \brief Запросить доступ к конкретному USB без команд контроллеру и отменить зависший запрос. */
    private void requestAccess(UsbDevice device, Runnable begin)
    {
        try
        {
            if (usb.hasPermission(device))
            {
                begin.run();
                return;
            }
            approved = begin;
            requestId = UUID.randomUUID().toString();
            Intent intent = new Intent(action).setPackage(host.getPackageName()).putExtra("requestId", requestId);
            pending = PendingIntent.getBroadcast(host, generation, intent,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_ONE_SHOT | PendingIntent.FLAG_CANCEL_CURRENT);
            host.progress("Разрешите доступ к USB", 0, 0);
            timer.postDelayed(() ->
            {
                if (pending != null && !closed)
                {
                    invalidate();
                    host.error("Не получен ответ на запрос USB. Проверьте подключение и повторите действие.");
                }
            }, 120000);
            usb.requestPermission(device, pending);
        }
        catch (SecurityException | IllegalArgumentException error)
        {
            invalidate();
            host.error("Запрос USB отклонён системой. Проверьте OTG и подключение программатора.");
        }
    }

    /*! \brief Зафиксировать адаптер и проверить привязку к серийному номеру до первого пакета USB. */
    private <T> void submit(String title, ConnectionTask<T> task, DebugHost.Done<T> done)
    {
        if (busy() || closed)
        {
            return;
        }
        if (host.store.hasDesktopBinding())
        {
            host.error("В проекте указан порт ПК. Откройте «Проект» → «Изменить», снимите привязку к порту ПК и выберите адаптер для OTG.");
            return;
        }
        int before = generation;
        refresh();
        if (selected == null || generation != before)
        {
            host.error(selected == null ? reason : "Изменилось подключение USB. Проверьте устройство и повторите действие.");
            return;
        }
        final UsbDevice device = selected;
        final int token = generation;
        final String expected = host.store.device().optString("serial", "").trim();
        Runnable begin = () ->
        {
            if (closed || token != generation)
            {
                return;
            }
            String actual = serial(device);
            if (!expected.isEmpty() && !expected.equalsIgnoreCase(actual))
            {
                host.idle();
                host.error("Серийный номер адаптера не совпадает с проектом или недоступен. Проверьте привязку в редакторе устройства.");
                return;
            }
            running = true;
            host.progress(title, 0, 0);
            QUEUE.execute(() -> perform(title, token, device, actual, task, done));
        };
        requestAccess(device, begin);
    }

    /*! \brief Ограничить частоту обновления прогресса и вернуть управление только после закрытия интерфейса. */
    private <T> void perform(String title, int token, UsbDevice device, String serial, ConnectionTask<T> task, DebugHost.Done<T> done)
    {
        long[] last = {0};
        T result = null;
        String error = null;
        try
        {
            UsbDevice current = usb.getDeviceList().get(device.getDeviceName());
            if (!sameDevice(device, current) || !usb.hasPermission(current) || !serial.equalsIgnoreCase(serial(current))
                || closed || token != generation)
            {
                throw new IOException("USB изменился до начала операции. Повторно выберите адаптер.");
            }
            result = task.run(current, (n, total, text) ->
            {
                long time = SystemClock.elapsedRealtime();
                if (time - last[0] >= 100)
                {
                    last[0] = time;
                    host.runOnUiThread(() ->
                    {
                        if (!closed && token == generation && running)
                        {
                            host.progress(text, n, total);
                        }
                    });
                }
            });
        }
        catch (IOException | RuntimeException failure)
        {
            error = failure.getMessage() == null ? "Ошибка соединения с программатором." : failure.getMessage();
        }
        final T value = result;
        final String failure = error;
        host.runOnUiThread(() ->
        {
            running = false;
            if (closed)
            {
                return;
            }
            host.idle();
            refresh();
            if (token != generation)
            {
                host.error("Подключение изменилось во время операции. Перепроверьте плату и содержимое памяти.");
            }
            else if (failure != null)
            {
                host.error(title + "\n" + failure);
            }
            else
            {
                host.log(title + " · выполнено");
                done.accept(value);
            }
        });
    }

    /*! \brief Снять подписку. Уже начатую операцию с Flash не прерывать закрытием окна. */
    void close()
    {
        closed = true;
        invalidate();
        host.unregisterReceiver(receiver);
    }
}
