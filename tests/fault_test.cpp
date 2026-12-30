/*!
 * \file fault_test.cpp
 * \brief Автономные испытания разбора кода, адресов возврата и аппаратных кадров.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "fault.h"
#include "thumb.h"

#include <QJsonArray>
#include <QtEndian>

/*!
 * \brief Формирует массив слов в порядке байтов Cortex-M.
 * \param input Последовательность 32-битных слов.
 * \return Байты снимка.
 */
static QByteArray
words (std::initializer_list<quint32> input)
{
    QByteArray data;
    for (const auto word : input)
    {
        const auto little = qToLittleEndian (word);
        data.append (reinterpret_cast<const char*> (&little), sizeof (little));
    }
    return data;
}

/*!
 * \brief Проверяет границы автоматики, кадры ARMv7-M, недостоверные адреса и ошибки разбора.
 * \return Ноль при успешной проверке, иначе номер строки нарушения.
 */
int
main ()
{
    const auto call = QByteArray::fromHex ("06f037fa");
    if (!Cortex::directCall (0x080002a2, call, 0x08006714).contains ("BL 0x08006714") || !Cortex::directCall (0x080002a2, call, 0x08006716).isEmpty () ||
        !Cortex::directCall (0x080002a2, {}, 0).isEmpty () ||
        !Cortex::faultInstruction (0x08006714, QByteArray (4, char (0xff)), true).contains ("FF FF FF FF") ||
        !Cortex::faultInstruction (0x080002a2, call, true).contains ("bl "))
    {
        return __LINE__;
    }
    const auto flags = words ({0, 0x10000, 0x40000000, 0, 0x20001fe4, 0x20001fe4});
    const auto live = Cortex::liveFault (0x803, flags, true);
    if (!live.title.contains ("HardFault") || !live.causes.join (' ').contains ("UNDEFINSTR") || !live.causes.join (' ').contains ("FORCED") ||
        live.status.size () != 6 || live.status.last ().second.contains ("20001") || live.frameSize || live.inspect || !live.saved.isEmpty () ||
        Cortex::liveFault (0x800, flags, false).title.contains ("HardFault") || !Cortex::liveFault (3, {}, true).status.isEmpty () ||
        Cortex::faultName (6) != "UsageFault" || !Cortex::faultName (19).isEmpty ())
    {
        return __LINE__;
    }
    const auto thumb = QByteArray::fromHex ("10b500f031f800bf7047");
    const auto decoded = Cortex::instructions (thumbInstructions (0x08000081, thumb, 3));
    if (decoded.size () != 3 || decoded.first ().address != 0x08000080 || !decoded.first ().text.startsWith ("push") || decoded.at (1).opcode != "F000F831" ||
        !decoded.at (1).text.startsWith ("bl ") || decoded.last ().address != 0x08000086 || decoded.last ().text != "nop" ||
        !thumbInstructions (0, thumb, 0).isEmpty () || !thumbInstructions (0, thumb.left (1), 1).isEmpty () ||
        Cortex::instructions (thumbInstructions (0xfffffffe, thumb, 4)).size () != 1)
    {
        return __LINE__;
    }
    const QJsonObject bank {{"base", "0x20000000"}, {"size", 4096}};
    const QJsonObject target {{"base", "0x08000000"}, {"size", 65536}, {"ram", QJsonArray {bank}}};
    if (Cortex::available (target, 0x0800fffc) != 4 || Cortex::available (target, 0x08000000, true) || Cortex::available (target, 0x20000ff0, true) != 16 ||
        Cortex::available (target, 0x20001000) || Cortex::available (target, 0xe000ed00))
    {
        return __LINE__;
    }
    if (!Cortex::possibleReturn (target, 0x08000081) || Cortex::possibleReturn (target, 0x08000080) || Cortex::possibleReturn (target, 0x08010001) ||
        Cortex::possibleReturn (target, 0xfffffffd) || Cortex::possibleReturn (target, 0x20000001))
    {
        return __LINE__;
    }
    const auto code = Cortex::instructions ("Disassemble as Thumb\r\n0x08000080  0xb510  \tPUSH\t{r4, lr}\r\n"
                                            "0x08000082\t0xf000f831\tBL  0x080000e8\n08000086: bf00 nop\n0x08000087 0xb510 invalid\n"
                                            "0x08000086 0xbf00 nop\n");
    if (code.size () != 3 || code.first ().address != 0x08000080 || code.first ().text != "PUSH {r4, lr}" || code.at (1).opcode != "F000F831" ||
        code.last ().text != "nop")
    {
        return __LINE__;
    }
    QMap<QString, quint32> regs {{"xpsr", 0x01000003}, {"lr", 0xfffffffd}, {"msp", 0x20000080}, {"psp", 0x20000900}};
    const auto scb = words ({0, 0x8200, 0x40000000, 0, 0x12345678, 0x60000310});
    const auto frame = words ({0, 1, 2, 3, 12, 0x08000021, 0x08000080, 0x01000200});
    auto fault = Cortex::analyze (target, regs, scb, {}, true);
    if (fault.address != 0x20000900 || fault.frameSize != 32 || !fault.saved.isEmpty () || fault.inspect || !fault.causes.join (' ').contains ("PRECISERR") ||
        !fault.causes.join (' ').contains ("FORCED") || fault.status.at (4).second.contains ("12345678") || fault.status.at (5).second != "0x60000310")
    {
        return __LINE__;
    }
    fault = Cortex::analyze (target, regs, scb, frame, true);
    if (!fault.inspect || fault.pc != 0x08000080 || fault.saved.size () != 9 || fault.saved.at (5).second != 0x08000021 ||
        fault.saved.last ().second != 0x20000924)
    {
        return __LINE__;
    }
    regs["lr"] = 0xffffffe9;
    auto extended = frame;
    extended.append (QByteArray (72, char (0xab)));
    const auto mpu = words ({0, 0x82, 0, 0, 0x40001100, 0x60000310});
    fault = Cortex::analyze (target, regs, mpu, extended, false);
    if (!fault.inspect || fault.pc != 0x08000080 || fault.frameSize != 104 || fault.address != 0x20000080 || fault.saved.size () != 9 ||
        fault.saved.last ().second != 0x200000ec || fault.status.at (4).second != "0x40001100" || fault.status.at (5).second.contains ("60000310"))
    {
        return __LINE__;
    }
    if (Cortex::analyze (target, regs, scb, frame, false).inspect || Cortex::analyze (target, regs, scb.left (20), extended, false).frameSize)
    {
        return __LINE__;
    }
    regs["lr"] = 0xfffffff9;
    const auto imprecise = words ({0, 0x0400, 0x40000000, 0, 0, 0});
    fault = Cortex::analyze (target, regs, imprecise, frame, false);
    if (!fault.causes.join (' ').contains ("IMPRECISERR") || !fault.notes.join (' ').contains ("Low confidence"))
    {
        return __LINE__;
    }
    for (const quint32 bits : {0x1000, 0x10})
    {
        const auto failed = words ({0, bits, 0, 0, 0, 0});
        if (Cortex::analyze (target, regs, failed, frame, true).frameSize != 0)
        {
            return __LINE__;
        }
    }
    for (const quint32 pc : {0x08000081u, 0x40000000u, 0xfffffffcu})
    {
        if (Cortex::analyze (target, regs, scb, words ({0, 1, 2, 3, 12, 0, pc, 0x01000000}), true).inspect)
        {
            return __LINE__;
        }
    }
    regs["msp"] = 0x20000ff0;
    if (Cortex::analyze (target, regs, scb, frame, false).frameSize)
    {
        return __LINE__;
    }
    regs["msp"] = 0x20000080;
    regs["xpsr"] = 0x01000000;
    if (Cortex::analyze (target, regs, scb, frame, false).frameSize)
    {
        return __LINE__;
    }
    regs["xpsr"] = 0x01000006;
    regs["lr"] = 0x08000123;
    fault = Cortex::analyze (target, regs, words ({0, 0x02010000, 0, 0, 0, 0}), frame, true);
    if (fault.frameSize || !fault.title.contains ("UsageFault") || !fault.causes.join (' ').contains ("DIVBYZERO") ||
        !fault.causes.join (' ').contains ("UNDEFINSTR"))
    {
        return __LINE__;
    }
    return 0;
}
