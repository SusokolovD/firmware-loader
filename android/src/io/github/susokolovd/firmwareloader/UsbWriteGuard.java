/*!
 * \file UsbWriteGuard.java
 * \brief Блокировка команд после прерванной передачи до физического отключения адаптера.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;
import java.util.HashSet;
import java.util.Set;

/*! \brief Сохраняет недостоверное состояние USB между действиями и при пересоздании окна. */
final class UsbWriteGuard
{
    private static final Set<String> BLOCKED = new HashSet<>();
    private static final String MESSAGE = "Передача USB прервана. Отсоедините и подключите адаптер заново. Проверьте содержимое памяти.";
    private final String path;
    private boolean failed;

    /*! \brief Открытие нового интерфейса на том же пути не завершает старую команду адаптера. */
    UsbWriteGuard(String path) throws IOException
    {
        this.path = path;
        check();
    }

    /*! \brief Разрешить повторное подключение только когда устройство исчезло из системного списка. */
    static void refresh(Set<String> devices)
    {
        synchronized (BLOCKED)
        {
            BLOCKED.retainAll(devices);
        }
    }

    /*! \brief Не передавать следующую команду или данные после первой неполной передачи. */
    void check() throws IOException
    {
        synchronized (BLOCKED)
        {
            if (failed || BLOCKED.contains(path))
            {
                throw new IOException(MESSAGE);
            }
        }
    }

    /*! \return Сообщение с исходной причиной сбоя, включая исключения системного драйвера. */
    IOException fail(Throwable cause)
    {
        synchronized (BLOCKED)
        {
            failed = true;
            BLOCKED.add(path);
        }
        return new IOException(MESSAGE, cause);
    }
}
