/*!
 * \file probes.cpp
 * \brief Поиск подключённых USB-программаторов без открытия отладочных интерфейсов.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "core.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <utility>

#ifdef Q_OS_WIN
#    include <qt_windows.h>
#    include <cfgmgr32.h>
#    include <setupapi.h>
#endif

/*!
 * \struct UsbDevice
 * \brief Физическое устройство USB без дочерних интерфейсов.
 */
struct UsbDevice
{
    QString id; /*!< Пара VID:PID в нижнем регистре. */
    QString serial; /*!< Серийный номер, если доступен. */
    QString path; /*!< Путь порта или экземпляра устройства в ОС. */
};

#ifdef Q_OS_WIN
/*!
 * \brief Возвращает первый физический путь подключения из списка Windows.
 * \param devices Список присутствующих устройств.
 * \param info Текущий узел дерева PnP.
 * \return Путь для отображения или пустая строка.
 */
static QString
locationPath (HDEVINFO devices, SP_DEVINFO_DATA& info)
{
    WCHAR paths[1024] = {};
    if (SetupDiGetDeviceRegistryPropertyW (devices, &info, SPDRP_LOCATION_PATHS, nullptr, reinterpret_cast<PBYTE> (paths), sizeof (paths), nullptr))
    {
        return QString::fromWCharArray (paths);
    }
    return {};
}

/*!
 * \brief Читает родительские узлы USB через SetupAPI.
 * \return Список подключённых устройств с аппаратными идентификаторами.
 */
static QList<UsbDevice>
usbDevices ()
{
    QList<UsbDevice> result;
    HDEVINFO devices = SetupDiGetClassDevsW (nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (devices == INVALID_HANDLE_VALUE)
    {
        return result;
    }

    /* Строгая граница после PID исключает дочерние интерфейсы составных устройств с суффиксом &MI_XX. */
    const QRegularExpression pattern (R"(^USB\\VID_([0-9A-F]{4})&PID_([0-9A-F]{4})\\([^\\]+)$)", QRegularExpression::CaseInsensitiveOption);
    SP_DEVINFO_DATA info = {};
    info.cbSize = sizeof (info);
    for (DWORD index = 0; SetupDiEnumDeviceInfo (devices, index, &info); ++index)
    {
        WCHAR buffer[MAX_DEVICE_ID_LEN] = {};
        if (!SetupDiGetDeviceInstanceIdW (devices, &info, buffer, MAX_DEVICE_ID_LEN, nullptr))
        {
            continue;
        }
        const QString instance = QString::fromWCharArray (buffer);
        const auto match = pattern.match (instance);
        if (!match.hasMatch ())
        {
            continue;
        }

        /* При отсутствии заводского номера Windows формирует идентификатор из топологии шины. */
        DWORD caps = 0;
        QString serial;
        if (SetupDiGetDeviceRegistryPropertyW (devices, &info, SPDRP_CAPABILITIES, nullptr, reinterpret_cast<PBYTE> (&caps), sizeof (caps), nullptr) &&
            (caps & CM_DEVCAP_UNIQUEID) && !match.captured (3).contains ('&'))
        {
            serial = match.captured (3);
        }
        const QString path = locationPath (devices, info);
        result.append (UsbDevice {(match.captured (1) + ':' + match.captured (2)).toLower (), serial, path.isEmpty () ? instance : path});
    }
    SetupDiDestroyDeviceInfoList (devices);
    return result;
}
#elif defined(Q_OS_LINUX)
/*!
 * \brief Читает строку из атрибута USB в sysfs.
 * \param path Путь к файлу атрибута.
 * \return Значение атрибута или пустая строка.
 */
static QString
usbAttribute (const QString& path)
{
    QFile file (path);
    return file.open (QIODevice::ReadOnly) ? QString::fromUtf8 (file.readLine ()).trimmed () : QString ();
}

/*!
 * \brief Перечисляет физические порты USB в sysfs.
 * \return Устройства с путями в формате шина-порт.порт.
 */
static QList<UsbDevice>
usbDevices ()
{
    QList<UsbDevice> result;
    const QDir root ("/sys/bus/usb/devices");
    const QRegularExpression port (R"(^\d+-\d+(\.\d+)*$)");
    const QStringList paths = root.entryList (QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& path : paths)
    {
        if (!port.match (path).hasMatch ())
        {
            continue;
        }
        const QString base = root.filePath (path) + '/';
        const QString vid = usbAttribute (base + "idVendor");
        const QString pid = usbAttribute (base + "idProduct");
        if (vid.size () == 4 && pid.size () == 4)
        {
            result.append (UsbDevice {(vid + ':' + pid).toLower (), usbAttribute (base + "serial"), path});
        }
    }
    return result;
}
#else
/*!
 * \brief Обрабатывает платформы без реализованного поиска USB.
 * \return Пустой список.
 */
static QList<UsbDevice>
usbDevices ()
{
    return {};
}
#endif

/*!
 * \brief Подбирает устройства по профилям и отмечает неоднозначные привязки.
 * \param profiles Описания программаторов с парами VID:PID и масками VID:*.
 * \return Найденные программаторы с идентификатором профиля и признаком неоднозначности.
 */
QJsonArray
discoverProbes (const QJsonArray& profiles)
{
    const QList<UsbDevice> devices = usbDevices ();
    /* В комплектной сборке Microsemi обе модели используют общий драйвер без выбора через adapter serial. */
    int flashProCount = 0;
    for (const auto& device : devices)
    {
        if (device.id == "1514:2006" || device.id == "1514:2007" || device.id == "1514:2008")
        {
            ++flashProCount;
        }
    }

    QJsonArray result;
    for (const auto& value : profiles)
    {
        const auto profile = value.toObject ();
        const QString id = profile.value ("id").toString ();
        const auto usb = profile.value ("usb").toArray ();
        QStringList patterns;
        for (const auto& item : usb)
        {
            patterns.append (item.toString ().toLower ());
        }
        QList<UsbDevice> matches;
        QHash<QString, int> counts;
        for (auto device : devices)
        {
            if (!patterns.contains (device.id) && !patterns.contains (device.id.left (5) + '*'))
            {
                continue;
            }
            if (device.id.startsWith ("1366:"))
            {
                bool ok = false;
                const uint number = device.serial.toUInt (&ok);
                device.serial = ok && number ? QString::number (number) : QString ();
            }
            else if (id == "stlink")
            {
                /* У старых ST-Link строковый дескриптор мог содержать двоичные данные вместо серийного номера. */
                static const QRegularExpression valid (R"(^[A-Fa-f0-9]{24}$)");
                if (!valid.match (device.serial).hasMatch ())
                {
                    device.serial.clear ();
                }
            }
            ++counts[device.serial.toCaseFolded ()];
            matches.append (device);
        }
        for (const auto& device : std::as_const (matches))
        {
            const bool flashPro = profile.value ("flashPro").toBool ();
            const bool duplicate = counts.value (device.serial.toCaseFolded ()) > 1 || (matches.size () > 1 && counts.contains (QString ()));
            const bool ambiguous = duplicate || (flashPro && flashProCount > 1);
            result.append (QJsonObject {{"probe", id},
                                        {"name", profile.value ("name").toString (id)},
                                        {"usb", device.id},
                                        {"serial", device.serial},
                                        {"path", device.path},
                                        {"ambiguous", ambiguous}});
        }
    }
    return result;
}
