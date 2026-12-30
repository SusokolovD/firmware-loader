/*!
 * \file thumb.cpp
 * \brief Статически подключённый декодер инструкций ARM M-профиля.
 * \version 0.10.0
 * \date 2026-12-29
 */
#include "thumb.h"

#include <QtEndian>
#include <capstone/capstone.h>

QString
thumbInstructions (quint32 address, QByteArray bytes, int count)
{
    address &= ~1u;
    if (count < 1 || count > 256 || bytes.size () < 2)
    {
        return {};
    }
    const auto length = qMin<quint64> (qMin<qsizetype> (bytes.size (), count * 4), 0x100000000ULL - address);
    csh handle = 0;
    if (cs_open (CS_ARCH_ARM, static_cast<cs_mode> (CS_MODE_THUMB | CS_MODE_MCLASS), &handle) != CS_ERR_OK)
    {
        return {};
    }
    cs_insn* rows = nullptr;
    const auto decoded = cs_disasm (handle, reinterpret_cast<const uint8_t*> (bytes.constData ()), size_t (length), address, size_t (count), &rows);
    QString result;
    for (size_t i = 0; i < decoded; ++i)
    {
        const auto& row = rows[i];
        if (row.size != 2 && row.size != 4)
        {
            break;
        }
        /* В Thumb-2 первое полуслово расположено по меньшему адресу. */
        quint32 opcode = qFromLittleEndian<quint16> (row.bytes);
        if (row.size == 4)
        {
            opcode = (opcode << 16) | qFromLittleEndian<quint16> (row.bytes + 2);
        }
        result += QString ("0x%1  0x%2  %3")
                      .arg (row.address, 8, 16, QChar ('0'))
                      .arg (opcode, row.size * 2, 16, QChar ('0'))
                      .arg (QString::fromLatin1 (row.mnemonic));
        if (row.op_str[0])
        {
            result += " " + QString::fromLatin1 (row.op_str);
        }
        result += '\n';
    }
    if (rows)
    {
        cs_free (rows, decoded);
    }
    cs_close (&handle);
    return result;
}
