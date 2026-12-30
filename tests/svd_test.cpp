/*!
 * \file svd_test.cpp
 * \brief Самостоятельная проверка разбора SVD и расчёта параметров периферии.
 * \version 0.10.0
 * \date 2026-12-29
 */

#include "svd.h"
#include <QTextStream>

#ifdef QT_WIDGETS_LIB
#    include "peripherals.h"
#    include <QApplication>
#    include <QCryptographicHash>
#    include <QFile>
#    include <QJsonArray>
#    include <QTemporaryDir>
#    include <QTreeWidget>
#    include <QtEndian>
#    include <QtPlugin>

Q_IMPORT_PLUGIN (QOffscreenIntegrationPlugin)

/*! \brief Проверяет опрос панели с эмулятором шины без доступа к отладчику.
 * \return Признак корректного снимка и исключения побочных чтений. */
static bool
panelTest ()
{
    DebugLink channel;
    channel.target.insert ("id", "STM32F405RG");
    channel.online = true;
    bool unsafe = false;
    channel.read = [&unsafe] (quint32 address, int size, int width, DebugLink::Data done)
    {
        QByteArray data (size, 0);
        unsafe |= width != 32 || size % 4;
        for (int i = 0; i < size; i += 4)
        {
            const auto location = address + i;
            unsafe |= (location >= 0x40011000 && location < 0x40011008) || (location >= 0x40020018 && location < 0x40020020) ||
                      (location >= 0x40020400 && location < 0x40022400);
            if (location == 0x40023830)
            {
                qToLittleEndian<quint32> (1, data.data () + i);
            }
            if (location == 0x40023844)
            {
                qToLittleEndian<quint32> (16, data.data () + i);
            }
        }
        done (data, {});
    };
    Peripherals pane (&channel);
    pane.load ({{"hseHz", 8000000}});
    QJsonObject sample;
    pane.capture ([&sample] (QJsonObject result, QString error) { sample = error.isEmpty () ? result : QJsonObject (); });
    for (auto* tree : pane.findChildren<QTreeWidget*> ())
    {
        tree->expandAll ();
    }
    if (unsafe || sample != pane.snapshot () || !sample.contains ("USART1.BRR") || !sample.contains ("GPIOA.IDR.PA0") || sample.contains ("GPIOB.IDR.PB0") ||
        pane.save ().value ("hseHz") != 8000000)
    {
        return false;
    }
    DebugLink::Data response;
    channel.read = [&response] (quint32, int, int, DebugLink::Data done) { response = std::move (done); };
    QString failure;
    pane.capture (
        [&sample, &failure] (QJsonObject value, QString error)
        {
            sample = value;
            failure = error;
        });
    channel.online = false;
    pane.refresh ();
    if (!response)
    {
        return false;
    }
    response (QByteArray (12, 0), {});
    return !failure.isEmpty () && sample.isEmpty () && pane.snapshot ().isEmpty ();
}
#endif

namespace
{
    /*! \brief Описывает периферию с массивами регистров, полями, наследованием и ограниченным доступом. */
    const QByteArray example = R"(<device><name>Test</name><size>32</size><access>read-write</access><peripherals>
      <peripheral><name>A</name><baseAddress>0x40000000</baseAddress>
       <interrupt><name>TEST</name><value>22</value></interrupt>
       <registers>
        <cluster><name>CHANNEL</name><addressOffset>0x10</addressOffset>
         <register><dim>2</dim><dimIndex>1-2</dimIndex><dimIncrement>2</dimIncrement>
          <name>CTRL%s</name><size>16</size><addressOffset>0</addressOffset>
          <fields>
           <field><name>MODE</name><bitRange>[5:4]</bitRange>
            <enumeratedValues><enumeratedValue><name>RUN</name><value>#10</value></enumeratedValue></enumeratedValues>
           </field>
           <field><name>DONE</name><lsb>8</lsb><msb>8</msb><access>read-only</access></field>
          </fields>
         </register>
        </cluster>
        <register><name>POP</name><addressOffset>4</addressOffset><fields>
         <field><name>DATA</name><bitWidth>32</bitWidth><bitOffset>0</bitOffset><readAction>clear</readAction></field>
        </fields></register>
        <register><name>COMMAND</name><addressOffset>8</addressOffset><access>write-only</access></register>
        <register><name>FLAGS</name><addressOffset>12</addressOffset><modifiedWriteValues>oneToClear</modifiedWriteValues></register>
        <register><name>FIFO</name><addressOffset>20</addressOffset></register>
        <register><name>ALIAS</name><addressOffset>20</addressOffset></register>
       </registers>
      </peripheral>
      <peripheral derivedFrom="A"><name>B</name><baseAddress>0x40000100</baseAddress></peripheral>
      </peripherals></device>)";

#ifdef QT_WIDGETS_LIB
    /*! \brief Проверяет привязку списка регистров к содержимому локального файла.
     * \return Истина при отказе от опроса после изменения описания. */
    bool profileTest ()
    {
        QTemporaryDir directory;
        if (!directory.isValid ())
        {
            return false;
        }
        QFile file (directory.filePath ("test.svd"));
        if (!file.open (QIODevice::WriteOnly) || file.write (example) != example.size ())
        {
            return false;
        }
        file.close ();
        DebugLink channel;
        channel.online = true;
        QList<quint32> reads;
        channel.read = [&reads] (quint32 address, int size, int width, DebugLink::Data done)
        {
            reads.append (address);
            done (QByteArray (size, 0), size == 2 && width == 16 ? QString () : "unexpected read");
        };
        Peripherals pane (&channel);
        const QString digest = QString::fromLatin1 (QCryptographicHash::hash (example, QCryptographicHash::Sha256).toHex ());
        const QJsonObject options {{"svd", file.fileName ()}, {"sha256", digest}, {"watch", QJsonArray {"A.CHANNEL.CTRL1", "A.POP", "A.ALIAS", "A.COMMAND"}}};
        pane.load (options);
        pane.capture ();
        if (reads != QList<quint32> {0x40000010} || pane.save ().value ("watch").toArray () != QJsonArray {"A.CHANNEL.CTRL1"} ||
            !file.open (QIODevice::Append) || file.write ("\n") != 1)
        {
            return false;
        }
        file.close ();
        pane.load (options);
        pane.capture ();
        return reads.size () == 1 && pane.save ().value ("watch").toArray ().isEmpty () && pane.snapshot ().isEmpty ();
    }
#endif

    /*! \brief Проверяет импорт и ограничения доступа.
     * \return Истина при корректном разборе тестовых данных. */
    bool importTest ()
    {
        QString error;
        const auto device = Svd::parse (example, error);
        if (!error.isEmpty () || device.regs.size () != 14 || device.irqs.value (22) != "TEST")
        {
            return false;
        }
        const auto& ctrl = device.regs.at (8);
        if (ctrl.address != 0x40000112 || ctrl.bits != 16 || ctrl.key () != "B.CHANNEL.CTRL2" || ctrl.fields.size () != 2 || !ctrl.writable ||
            !ctrl.fields.first ().writable || ctrl.fields.last ().writable || ctrl.fields.first ().choices.value (2) != "RUN")
        {
            return false;
        }
        const auto& pop = device.regs.at (2);
        const auto& command = device.regs.at (3);
        const auto& alias = device.regs.at (6);
        if (!pop.risky || pop.writable || pop.fields.first ().mask () != 0xffffffffu || command.readable || device.regs.at (4).writable || !alias.risky)
        {
            return false;
        }
        const auto missingAccess = Svd::parse (QByteArray (example).replace ("<access>read-write</access>", ""), error);
        if (!error.isEmpty () || missingAccess.regs.isEmpty () || missingAccess.regs.first ().writable)
        {
            return false;
        }
        const Svd::Values values {{ctrl.address, 0x120}, {pop.address, 1}, {command.address, 2}, {alias.address, 3}};
        const auto decoded = Svd::decode (device, values, 0, {ctrl.key (), pop.key (), command.key (), alias.key ()});
        if (!Svd::decode (device, values, 0).isEmpty () || decoded.size () != 3 || decoded.value ("B.CHANNEL.CTRL2.MODE") != 2 ||
            decoded.value ("B.CHANNEL.CTRL2.DONE") != 1)
        {
            return false;
        }
        for (const auto& malformed : {QByteArray ("<device>"), "<!DOCTYPE device>" + example, QByteArray (example).replace ("<dim>2", "<dim>9000000"),
                                      QByteArray (example).replace ("<size>32", "<size>64").replace ("<size>16", "<size>64")})
        {
            const auto result = Svd::parse (malformed, error);
            if (error.isEmpty () && (result.skipped == 0 || result.regs.size () >= device.regs.size ()))
            {
                return false;
            }
        }
        return true;
    }

    /*! \brief Проверяет расчёт шин, тактирование GPIO, активные IRQ и передискретизацию UART.
     * \return Истина при совпадении с ожидаемыми частотами. */
    bool clocksTest ()
    {
        const auto device = Svd::stm32f4 ("STM32F405RG");
        if (device.irqs.value (81) != "FPU" || device.irqs.value (37) != "USART1" || device.irqs.contains (61) ||
            Svd::stm32f4 ("STM32F407VG").irqs.value (61) != "ETH" || !Svd::stm32f4 ("STM32F103").regs.isEmpty ())
        {
            return false;
        }
        Svd::Values values {{0x40023804, (1u << 22) | (336u << 6) | 8u},
                            {0x40023808, (4u << 13) | (5u << 10) | 8u},
                            {0x40023830, 1},
                            {0x40023840, 1u << 17},
                            {0x40023844, 1u << 4},
                            {0x40020000, 1},
                            {0x40020400, 1},
                            {0x40011008, 729},
                            {0x4001100c, 1u << 13},
                            {0x40004408, (45u << 4) | 5u},
                            {0x4000440c, (1u << 15) | (1u << 13)},
                            {0xe000e300, 0},
                            {0xe000e304, 1u << 5},
                            {0xe000e308, 0}};
        const auto decoded = Svd::decode (device, values, 8000000);
        if (decoded.value ("Clock.SYSCLK") != 168000000 || decoded.value ("Clock.AHB") != 168000000 || decoded.value ("Clock.APB1") != 42000000 ||
            decoded.value ("Clock.APB2") != 84000000 || decoded.value ("GPIOA.MODER.PA0") != 1 || decoded.contains ("GPIOB.MODER") ||
            decoded.value ("USART1.Baud") != 115226 || decoded.value ("USART2.Baud") != 115068 || decoded.value ("IRQ.Active") != "37 USART1" ||
            Svd::decode (device, values, 0).contains ("Clock.SYSCLK"))
        {
            return false;
        }
        values[0x40023808] = 8u << 4;
        values[0x40023840] = 0;
        const auto hsi = Svd::decode (device, values, 0);
        return hsi.value ("Clock.AHB") == 8000000 && !hsi.contains ("USART2.Baud") && !hsi.contains ("USART2.BRR");
    }
}

/*! \brief Запускает проверки без оборудования.
 * \param argc Число параметров запуска.
 * \param argv Параметры запуска Qt.
 * \return Ноль при успешной проверке. */
int
main (int argc, char** argv)
{
#ifdef QT_WIDGETS_LIB
    QApplication app (argc, argv);
    if (!panelTest () || !profileTest ())
    {
        return 2;
    }
#else
    Q_UNUSED (argc)
    Q_UNUSED (argv)
#endif
    const bool imports = importTest ();
    const bool clocks = clocksTest ();
    QTextStream (stdout) << "SVD " << imports << " / STM32F4 " << clocks << Qt::endl;
    return imports && clocks ? 0 : 1;
}
