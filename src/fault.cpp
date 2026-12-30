/*!
 * \file fault.cpp
 * \brief Декодирование состояния исключений Cortex-M3/M4 без доступа к оборудованию.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "fault.h"
#include "thumb.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QtEndian>

namespace Cortex
{
    /*!
     * \brief Вычисляет остаток диапазона в 32-битном адресном пространстве.
     * \param region Область памяти из каталога.
     * \param address Проверяемый адрес.
     * \return Количество доступных байтов.
     */
    static quint64 remaining (const QJsonObject& region, quint32 address)
    {
        bool ok = false;
        const quint32 base = region["base"].toString ().toUInt (&ok, 16);
        const auto size = region["size"].toInteger ();
        const auto end = qint64 (base) + size;
        return ok && size > 0 && end <= 0x100000000LL && address >= base && address < end ? end - address : 0;
    }

    quint64 available (const QJsonObject& target, quint32 address, bool ramOnly)
    {
        if (!ramOnly)
        {
            if (const auto count = remaining (target, address))
            {
                return count;
            }
        }
        for (const auto& bank : target["ram"].toArray ())
        {
            if (const auto count = remaining (bank.toObject (), address))
            {
                return count;
            }
        }
        return 0;
    }

    bool possibleReturn (const QJsonObject& target, quint32 word)
    {
        return (word & 1u) && word < 0xffffffe0u && remaining (target, word & ~1u) >= 2;
    }

    QList<Instruction> instructions (const QString& output)
    {
        static const QRegularExpression row (R"(^\s*(?:0x)?([0-9a-f]{8})\s*:?\s+(?:0x)?([0-9a-f]{8}|[0-9a-f]{4})\s+(.+)$)",
                                             QRegularExpression::CaseInsensitiveOption);
        QList<Instruction> result;
        for (const QString& line : output.split ('\n'))
        {
            const auto match = row.match (line);
            if (match.hasMatch ())
            {
                const quint32 address = match.captured (1).toUInt (nullptr, 16);
                if (!(address & 1) && (result.isEmpty () || result.constLast ().address < address))
                {
                    result.append (Instruction {address, match.captured (2).toUpper (), match.captured (3).simplified ()});
                }
            }
        }
        return result;
    }

    /*!
     * \brief Форматирует 32-битное значение для отчёта.
     * \param word Значение регистра.
     * \return Шестнадцатеричное представление с ведущими нулями.
     */
    static QString hex (quint32 word)
    {
        return "0x" + QString::number (word, 16).rightJustified (8, '0').toUpper ();
    }

    /*!
     * \brief Читает одну ячейку проверенного массива из памяти целевого МК.
     * \param data Байты снимка.
     * \param index Номер слова с нуля.
     * \return Число без знака.
     */
    static quint32 value (const QByteArray& data, int index)
    {
        return qFromLittleEndian<quint32> (data.constData () + 4 * index);
    }

    /*!
     * \brief Объясняет отдельные и совместно установленные признаки отказа.
     * \param report Дополняемый отчёт.
     * \param scb Регистры управления исключениями.
     * \param ru Выбор русского языка.
     */
    static void describe (Fault& report, const QByteArray& scb, bool ru)
    {
        const auto cfsr = value (scb, 1);
        const auto hfsr = value (scb, 2);
        const QString invalid = ru ? "адрес недостоверен" : "address not valid";
        report.status = {{"SHCSR", hex (value (scb, 0))},
                         {"CFSR", hex (cfsr)},
                         {"HFSR", hex (hfsr)},
                         {"DFSR", hex (value (scb, 3))},
                         {"MMFAR", cfsr & 0x80 ? hex (value (scb, 4)) : invalid},
                         {"BFAR", cfsr & 0x8000 ? hex (value (scb, 5)) : invalid}};
        const auto flag = [&] (quint32 bits, int position, const QString& name, const QString& russian, const QString& english)
        {
            if (bits & (1u << position))
            {
                report.causes << name + " — " + (ru ? russian : english);
            }
        };
        flag (hfsr, 30, "FORCED", "Ошибка другого типа перешла в HardFault. Проверьте CFSR и разрешения в SHCSR.",
              "Another fault escalated to HardFault. Check CFSR and the SHCSR enable bits.");
        flag (hfsr, 1, "VECTTBL", "Не удалось прочитать вектор исключения. Проверьте VTOR и таблицу векторов.",
              "Vector fetch failed. Check VTOR and the vector table.");
        flag (hfsr, 31, "DEBUGEVT", "Событие отладки. Проверьте DFSR и инструкции BKPT.", "Debug event. Check DFSR and BKPT instructions.");
        flag (cfsr, 0, "IACCVIOL", "Запрещено исполнение по этому адресу. Проверьте MPU и указатель функции.",
              "Execution denied. Check MPU and function pointer.");
        flag (cfsr, 1, "DACCVIOL", "Доступ к данным запрещён. Проверьте права MPU.", "Data access denied. Check MPU permissions.");
        flag (cfsr, 3, "MUNSTKERR", "Защита памяти заблокировала возврат из исключения.", "Memory protection blocked exception unstacking.");
        flag (cfsr, 4, "MSTKERR", "Защита памяти заблокировала сохранение кадра.", "Memory protection blocked exception stacking.");
        flag (cfsr, 5, "MLSPERR", "Защита памяти заблокировала отложенное сохранение FPU.", "Memory protection blocked lazy FPU state preservation.");
        flag (cfsr, 8, "IBUSERR", "Ошибка шины при выборке инструкции. Проверьте адрес перехода.", "Instruction fetch failed. Check the branch target.");
        flag (cfsr, 9, "PRECISERR", "Синхронная ошибка шины данных. Проверьте операнды по сохранённому PC.",
              "Synchronous data bus error. Inspect operands at the stacked PC.");
        flag (cfsr, 10, "IMPRECISERR", "Асинхронная ошибка шины. Ищите более раннюю запись.", "Asynchronous bus fault. Check earlier stores.");
        flag (cfsr, 11, "UNSTKERR", "Ошибка шины при восстановлении кадра.", "Bus error on exception unstacking.");
        flag (cfsr, 12, "STKERR", "Ошибка шины при сохранении кадра. Проверьте границы стека.", "Bus error on exception stacking. Check stack bounds.");
        flag (cfsr, 13, "LSPERR", "Ошибка шины при отложенном сохранении FPU.", "Bus error during lazy FPU state preservation.");
        flag (cfsr, 16, "UNDEFINSTR", "Неизвестная инструкция. Проверьте адрес и образ программы.", "Undefined instruction. Check the address and image.");
        flag (cfsr, 17, "INVSTATE", "Недопустимое состояние. Проверьте бит Thumb в адресе перехода.",
              "Invalid state. Check the Thumb bit on the branch target.");
        flag (cfsr, 18, "INVPC", "Некорректный возврат из исключения. Проверьте LR и кадр.", "Invalid exception return. Check LR and the frame.");
        flag (cfsr, 19, "NOCP", "Сопроцессор недоступен. Проверьте наличие и разрешение FPU.", "Coprocessor unavailable. Check FPU support and access.");
        flag (cfsr, 24, "UNALIGNED", "Невыровненный доступ к данным. Проверьте указатель.", "Unaligned data access. Check pointer alignment.");
        flag (cfsr, 25, "DIVBYZERO", "Целочисленное деление на ноль. Проверьте делитель.", "Integer division by zero. Check the divisor.");
        if (report.causes.isEmpty ())
        {
            report.causes << (ru ? "В CFSR и HFSR нет известных признаков отказа." : "No known fault flags in CFSR or HFSR.");
        }
    }

    QString faultInstruction (quint32 pc, const QByteArray& bytes, bool ru)
    {
        if (bytes.size () != 4)
        {
            return ru ? "Нет данных по сохранённому PC." : "No data at the stacked PC.";
        }
        const auto prefix = hex (pc) + "   ";
        if (bytes == QByteArray (4, char (0xff)))
        {
            return prefix + "FF FF FF FF   " +
                   (ru ? "Возможно, область не запрограммирована. Сверьте образ и границы записи."
                       : "Possibly unprogrammed memory. Check the image and programmed range.");
        }
        const auto decoded = instructions (thumbInstructions (pc, bytes, 1));
        if (decoded.isEmpty ())
        {
            return prefix + QString::fromLatin1 (bytes.toHex (' ').toUpper ()) + (ru ? "   Неизвестная инструкция Thumb" : "   Unknown Thumb instruction");
        }
        return prefix + decoded.first ().opcode + "   " + decoded.first ().text;
    }

    QString directCall (quint32 address, const QByteArray& bytes, quint32 pc)
    {
        if (bytes.size () != 4 || (address & 1))
        {
            return {};
        }
        const auto decoded = instructions (thumbInstructions (address, bytes, 1));
        if (decoded.isEmpty () || decoded.first ().opcode.size () != 8 || !decoded.first ().text.startsWith ("bl #"))
        {
            return {};
        }
        bool ok = false;
        const auto target = decoded.first ().text.mid (4).toUInt (&ok, 0);
        return ok && target == pc ? hex (address) + "   BL " + hex (pc) : QString ();
    }

    QString faultName (quint32 number)
    {
        static const QStringList faults {"HardFault", "MemManage", "BusFault", "UsageFault"};
        return number >= 3 && number <= 6 ? faults.at (number - 3) : QString ();
    }

    Fault liveFault (quint32 icsr, const QByteArray& scb, bool ru)
    {
        Fault result;
        const auto number = icsr & 0x1ffu;
        const auto name = faultName (number);
        result.title = name.isEmpty () ? (ru ? "Нет активного обработчика отказа" : "No active fault handler") : name;
        result.title += "  ·  VECTACTIVE " + QString::number (number);
        if (scb.size () < 24)
        {
            result.notes << (ru ? "Неполный снимок SCB." : "Incomplete SCB snapshot.");
            return result;
        }
        describe (result, scb, ru);
        result.notes << (ru ? "Регистры прочитаны по очереди. Флаги могут сохраниться после предыдущих ошибок."
                            : "Registers were sampled sequentially. Flags may persist from previous faults.");
        if (!name.isEmpty ())
        {
            result.notes << (ru ? "Чтобы проверить сохранённый PC и стек, нажмите «Пауза»." : "Halt the core to inspect the stacked PC and stack.");
        }
        return result;
    }

    Fault analyze (const QJsonObject& target, const QMap<QString, quint32>& regs, const QByteArray& scb, const QByteArray& frame, bool ru)
    {
        Fault result;
        const auto exception = regs.value ("xpsr") & 0x1ffu;
        const auto nameOfFault = faultName (exception);
        const bool active = !nameOfFault.isEmpty ();
        result.title = active ? nameOfFault : (ru ? "Нет активного обработчика отказа" : "No active fault handler");
        if (regs.contains ("xpsr"))
        {
            result.title += "  ·  IPSR " + QString::number (exception);
        }
        else
        {
            result.title = ru ? "Нет значения xPSR" : "xPSR unavailable";
        }
        if (scb.size () < 24)
        {
            result.notes << (ru ? "Неполный снимок SCB." : "Incomplete SCB snapshot.");
            return result;
        }
        describe (result, scb, ru);
        if (!active)
        {
            result.notes << (ru ? "Флаги могут относиться к прошлому отказу. Для анализа кадра остановитесь на входе в обработчик."
                                : "Flags may be left over from an earlier fault. Halt on entry to the handler to inspect the frame.");
            return result;
        }
        const auto cfsr = value (scb, 1);
        const auto hfsr = value (scb, 2);
        const auto lr = regs.value ("lr");
        if (lr != 0xfffffff1 && lr != 0xfffffff9 && lr != 0xfffffffd && lr != 0xffffffe1 && lr != 0xffffffe9 && lr != 0xffffffed)
        {
            result.notes << (ru ? "LR не содержит EXC_RETURN ARMv7-M. Возможно, обработчик уже вызвал другую функцию."
                                : "LR does not hold an ARMv7-M EXC_RETURN. The handler may already have called another function.");
            return result;
        }
        const bool psp = lr & 4;
        const bool extended = !(lr & 16);
        const QString name = psp ? "psp" : "msp";
        result.address = regs.value (name, psp ? 0u : regs.value ("sp"));
        result.notes << QString ("EXC_RETURN %1  ·  %2 %3  ·  %4")
                            .arg (hex (lr), name.toUpper (), hex (result.address),
                                  extended ? (ru ? "кадр с FPU" : "extended FPU frame") : (ru ? "базовый кадр" : "basic frame"));
        if (cfsr & 0x1010u)
        {
            result.notes << (ru ? "Ошибка сохранения стека. Содержимое кадра недостоверно." : "Stacking failed. Frame contents are unreliable.");
            return result;
        }
        const int length = extended ? 104 : 32;
        const quint64 room = available (target, result.address, true);
        if ((result.address & 3) || room < quint64 (length))
        {
            result.notes << (ru ? "Кадр не выровнен или выходит за пределы ОЗУ профиля." : "Frame is unaligned or outside the profile RAM.");
            return result;
        }
        result.frameSize = length;
        if (frame.isEmpty ())
        {
            return result;
        }
        if (frame.size () < length)
        {
            result.notes << (ru ? "Считана только часть кадра." : "Only part of the frame was read.");
            return result;
        }
        /* В обоих форматах Cortex-M4 слова R0…xPSR идут перед сохранённым состоянием FPU. */
        const QStringList names {"R0", "R1", "R2", "R3", "R12", "LR", "PC", "xPSR"};
        for (int i = 0; i < names.size (); ++i)
        {
            result.saved.append ({names.at (i), value (frame, i)});
        }
        result.pc = value (frame, 6);
        const auto xpsr = value (frame, 7);
        const auto used = quint64 (length + ((xpsr & 0x200u) ? 4 : 0));
        if (!(xpsr & 0x01000000u) || bool (xpsr & 0x1ffu) == bool (lr & 8) || (result.pc & 1) || used > room)
        {
            result.notes << (ru ? "Низкая достоверность. Проверьте PC, xPSR, выравнивание и изменение SP в обработчике."
                                : "Low confidence. Check PC, xPSR, alignment and any handler changes to SP.");
            return result;
        }
        if (quint64 (result.address) + used <= 0xffffffffu)
        {
            result.saved.append ({"SP", quint32 (result.address + used)});
        }
        if ((cfsr & 0x2c28u) || (hfsr & 0x80000002u))
        {
            result.notes << (ru ? "Низкая достоверность. Сохранённый PC может не указывать на причину отказа."
                                : "Low confidence. The stacked PC may not identify the faulting instruction.");
        }
        else
        {
            result.notes << (ru ? "Кадр согласован с EXC_RETURN. Проверьте, не изменился ли SP с момента входа в обработчик."
                                : "Frame consistent with EXC_RETURN. Check that SP has not changed since handler entry.");
        }
        result.inspect = available (target, result.pc) >= 4;
        if (!result.inspect)
        {
            result.notes << (ru ? "По адресу PC нет четырёх байтов в карте памяти профиля." : "Four bytes at PC are not available in the profile memory map.");
        }
        return result;
    }
}
