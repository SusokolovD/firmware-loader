/*!
 * \file DebugHost.java
 * \brief Службы экрана отладки в приложении Android.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import java.io.IOException;

/*! \brief Операции, доступные отладчику для выбранной платы. */
interface DebugHost
{
    /*! \brief Действие в рабочем потоке на уже проверенном соединении. */
    interface Task<T>
    {
        /*! \brief Получить результат действия. */
        T run(ProbeLink link) throws IOException;
    }

    /*! \brief Обработчик успешного завершения на экране. */
    interface Done<T>
    {
        /*! \brief Показать результат, пока активна та же плата. */
        void accept(T result);
    }

    /*! \brief Обработчик выбранного документа Android. */
    interface FileResult
    {
        /*! \brief Передать имя и проверенный по размеру файл. */
        void accept(String name, byte[] data);
    }

    /*! \brief Запланировать одну операцию через USB. */
    <T> void execute(String title, Task<T> task, Done<T> done);

    /*! \brief Прочитать файл через системное окно. */
    void selectFile(String title, int maxBytes, FileResult callback);

    /*! \brief Сохранить результат в выбранный документ. */
    void saveFile(String name, byte[] bytes);

    /*! \brief Получить явное подтверждение пользователя. */
    void confirm(String title, String message, Runnable accepted);

    /*! \brief Показать сообщение на экране. */
    void message(String text);

    /*! \return Разрешён ли очередной запрос включённого пользователем опроса. */
    boolean canPoll();

    /*! \return Идентификатор выбранного профиля. */
    String targetId();

    /*! \return Уникальный ключ устройства проекта для локальных наблюдений. */
    String deviceKey();

    /*! \return Начало ПЗУ. */
    int flashBase();

    /*! \return Объём ПЗУ в байтах. */
    int flashSize();

    /*! \return Начало основной области ОЗУ. */
    int ramBase();

    /*! \return Объём основной области ОЗУ в байтах. */
    int ramSize();

    /*! \brief Проверить адрес до подтверждения изменения значения наблюдения. */
    void checkRam(int address, int length) throws IOException;
}
