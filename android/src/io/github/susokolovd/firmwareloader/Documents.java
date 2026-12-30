/*!
 * \file Documents.java
 * \brief Получение и сохранение файлов через системный диалог Android без доступа ко всему накопителю.
 * \version 0.10.0
 * \date 2026-12-30
 */
package io.github.susokolovd.firmwareloader;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/*! \brief Не сохраняет разрешения на документы. За один раз активен ровно один диалог. */
final class Documents
{
    private static final ExecutorService FILES = Executors.newSingleThreadExecutor();
    private static final int OPEN = 11;
    private static final int SAVE = 12;
    private final MainActivity host;
    private DebugHost.FileResult callback;
    private int limit;
    private byte[] snapshot;
    private boolean transferring;

    /*! \brief Привязать запросы документов к окну. */
    Documents(MainActivity host)
    {
        this.host = host;
    }

    /*! \return Есть ли незаконченная операция с документом. */
    boolean busy()
    {
        return transferring || callback != null || snapshot != null;
    }

    /*! \brief Выбрать один доступный для чтения файл. */
    void select(String title, int maxBytes, DebugHost.FileResult result)
    {
        if (busy())
        {
            return;
        }
        limit = maxBytes;
        callback = result;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        open(Intent.createChooser(intent, title), OPEN);
    }

    /*! \brief Предложить пользователю создать файл с копией текущего буфера. */
    void save(String name, byte[] bytes)
    {
        if (busy())
        {
            return;
        }
        snapshot = bytes.clone();
        String type = name.endsWith(".json") ? "application/json" : name.endsWith(".csv") ? "text/csv" : "application/octet-stream";
        open(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(type).putExtra(Intent.EXTRA_TITLE, name), SAVE);
    }

    /*! \brief Проверить формат, контрольные суммы и карту в том же рабочем потоке, где читаются большие файлы. */
    void image(Region area, String name, int address, byte[] raw, byte[] original, DebugHost.Done<FirmwareImage> next)
    {
        if (busy())
        {
            return;
        }
        int token = host.usb.token();
        transferring = true;
        host.progress("Проверка образа", 0, 0);
        FILES.execute(() ->
        {
            try
            {
                FirmwareImage result = original == null ? FirmwareImage.parse(area, name, address, raw) : FirmwareImage.edited(area, address, original, raw);
                finish(() ->
                {
                    if (token != host.usb.token())
                    {
                        host.error("Подключение изменилось при разборе файла. Проверьте плату и повторите действие.");
                        return;
                    }
                    next.accept(result);
                });
            }
            catch (IOException | RuntimeException error)
            {
                finish(() -> host.error("Проверка образа не пройдена. " + error.getMessage()));
            }
        });
    }

    /*! \brief Вызвать системный поставщик документов с возможностью отмены. */
    @SuppressWarnings("deprecation")
    private void open(Intent intent, int code)
    {
        try
        {
            host.startActivityForResult(intent, code);
        }
        catch (RuntimeException error)
        {
            snapshot = null;
            callback = null;
            host.error("На телефоне нет доступного приложения для выбора файлов.");
        }
    }

    /*! \brief Получить отображаемое имя без попыток преобразовать URI в путь локального диска. */
    private static String displayName(ContentResolver resolver, Uri uri) throws IOException
    {
        try (Cursor cursor = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null))
        {
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0))
            {
                return cursor.getString(0);
            }
        }
        String last = uri.getLastPathSegment();
        if (last == null)
        {
            throw new IOException("Не удалось определить имя файла.");
        }
        return last.substring(last.lastIndexOf('/') + 1);
    }

    /*! \brief Обработать ответ только для ранее запрошенного документа. */
    void result(int request, int code, Intent data)
    {
        if (request != OPEN && request != SAVE)
        {
            return;
        }
        DebugHost.FileResult receiver = callback;
        byte[] source = snapshot;
        snapshot = null;
        callback = null;
        if (code != Activity.RESULT_OK)
        {
            return;
        }
        Uri uri = data == null ? null : data.getData();
        if (uri == null || !"content".equals(uri.getScheme()) || (request == OPEN ? receiver == null : source == null))
        {
            host.error("Нет доступа к документу. Выберите его ещё раз.");
            return;
        }
        transferring = true;
        host.progress(request == OPEN ? "Чтение файла" : "Сохранение файла", 0, 0);
        FILES.execute(() ->
        {
            ContentResolver resolver = host.getContentResolver();
            try
            {
                if (request == OPEN)
                {
                    String name = displayName(resolver, uri);
                    if (name == null || name.trim().isEmpty() || name.length() > 255 || name.matches("(?s).*[\\p{Cntrl}\\u202A-\\u202E\\u2066-\\u2069].*"))
                    {
                        throw new IOException("Недопустимое имя файла.");
                    }
                    byte[] bytes;
                    try (InputStream input = resolver.openInputStream(uri))
                    {
                        bytes = BoardStore.readAll(input, limit);
                    }
                    finish(() -> receiver.accept(name, bytes));
                }
                else
                {
                    try (OutputStream output = resolver.openOutputStream(uri, "wt"))
                    {
                        if (output == null)
                        {
                            throw new IOException("Не удалось открыть выбранный документ для записи.");
                        }
                        output.write(source);
                    }
                    finish(() -> host.message("Сохранено " + source.length + " Б"));
                }
            }
            catch (IOException | RuntimeException exception)
            {
                finish(() -> host.error("Ошибка работы с документом. " + exception.getMessage()));
            }
        });
    }

    /*! \brief Вернуть результат в работающее окно приложения. */
    private void finish(Runnable result)
    {
        host.runOnUiThread(() ->
        {
            if (!host.isDestroyed() && !host.isFinishing())
            {
                transferring = false;
                host.idle();
                result.run();
            }
        });
    }
}
