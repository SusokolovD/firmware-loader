/*!
 * \file main.cpp
 * \brief Запуск оконной версии Firmware Loader.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include <QApplication>
#include <QIcon>
#include "window.h"
#include <QFontDatabase>
#include <QDir>
#include <QtPlugin>

#if defined(Q_OS_WIN) && defined(QT_STATIC)
Q_IMPORT_PLUGIN (QWindowsIntegrationPlugin)
Q_IMPORT_PLUGIN (QOffscreenIntegrationPlugin)
#endif

/*!
 * \brief Устанавливает параметры оконной программы.
 * \param argc Число параметров запуска.
 * \param argv Аргументы процесса.
 * \return Код завершения программы.
 */
int
main (int argc, char** argv)
{
    QApplication app (argc, argv);
    app.setApplicationName ("Firmware Loader");
    app.setApplicationVersion (FW_VERSION);
    app.setWindowIcon (QIcon (":/assets/firmware.png"));
    app.setStyle ("Fusion");
    const auto args = app.arguments ();
#ifdef FW_UI_TEST
    if (args.contains ("--ui-test") && app.platformName () == "offscreen")
    {
        const QDir fonts (qEnvironmentVariable ("WINDIR") + "/Fonts");
        for (const auto& name : {"segoeui.ttf", "seguisb.ttf", "consola.ttf", "segoeuib.ttf"})
        {
            QFontDatabase::addApplicationFont (fonts.filePath (name));
        }
        return runWindowTest ();
    }
#endif
    LoaderWindow window (args.value (1));
    window.show ();
    return app.exec ();
}
