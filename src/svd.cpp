/*!
 * \file svd.cpp
 * \brief Безопасный разбор CMSIS-SVD и расшифровка регистров STM32F4.
 * \version 0.10.0
 * \date 2026-12-29
 */

#include "svd.h"

#include <QRegularExpression>
#include <QXmlStreamReader>
#include <algorithm>

namespace Svd
{
    quint32 Field::mask () const
    {
        return quint32 ((quint64 (1) << bits) - 1);
    }

    quint32 Field::get (quint32 word) const
    {
        return (word >> shift) & mask ();
    }

    QString Register::key () const
    {
        return group + "." + name;
    }

    /*! \brief Ограниченное представление узла исходного XML. */
    struct Element
    {
        QString tag; /*!< Имя элемента. */
        QString text; /*!< Текстовое значение. */
        QString base; /*!< Атрибут derivedFrom. */
        QList<Element> children; /*!< Вложенные узлы. */

        /*! \brief Ищет дочерний узел.
         * \param key Имя тега.
         * \return Найденный элемент или пустой. */
        Element child (const QString& key) const
        {
            for (const auto& item : children)
            {
                if (item.tag == key)
                {
                    return item;
                }
            }
            return {};
        }

        /*! \brief Возвращает текст дочернего элемента.
         * \param key Имя тега.
         * \param fallback Значение по умолчанию.
         * \return Строка без внешних пробелов. */
        QString value (const QString& key, const QString& fallback = {}) const
        {
            const auto node = child (key);
            return node.tag.isEmpty () ? fallback : node.text;
        }
    };

    /*! \brief Преобразует беззнаковое значение из CMSIS-SVD.
     * \param text Десятичное, двоичное либо шестнадцатеричное значение.
     * \return Число или минус один при ошибке. */
    static qint64 number (QString text)
    {
        if (text.startsWith ('#'))
        {
            text.replace (0, 1, "0b");
        }
        bool ok = false;
        const auto n = text.toUInt (&ok, text.startsWith ("0x", Qt::CaseInsensitive) || text.startsWith ("0b", Qt::CaseInsensitive) ? 0 : 10);
        return ok ? qint64 (n) : -1;
    }

    /*! \brief Применяет наследование однотипных узлов в текущей области.
     * \param node Определение объекта.
     * \param previous Ранее объявленные узлы этого уровня.
     * \return Объект с дополненными свойствами либо пустой при ошибке. */
    static Element inherit (Element node, QMap<QString, Element>& previous)
    {
        if (!node.base.isEmpty ())
        {
            const auto base = previous.value (node.base);
            if (base.tag != node.tag)
            {
                return {};
            }
            for (const auto& item : base.children)
            {
                if (node.child (item.tag).tag.isEmpty ())
                {
                    node.children.append (item);
                }
            }
        }
        previous.insert (node.value ("name"), node);
        return node;
    }

    /*! \brief Разворачивает массив регистра, блока или поля.
     * \param node Элемент, возможно содержащий dim.
     * \return Имена и смещения элементов массива. */
    static QList<QPair<QString, qint64>> expand (const Element& node)
    {
        const auto name = node.value ("name");
        const auto n = number (node.value ("dim", "1"));
        const auto step = number (node.value ("dimIncrement", "0"));
        if (name.isEmpty () || name.size () > 100 || n < 1 || n > 1024 || step < 0 || (n > 1 && (!step || !name.contains ("%s"))))
        {
            return {};
        }
        auto indexes = node.value ("dimIndex").split (',', Qt::SkipEmptyParts);
        if (indexes.size () == 1 && indexes.first ().contains ('-'))
        {
            const auto range = indexes.first ().split ('-');
            if (range.size () != 2)
            {
                return {};
            }
            const auto start = number (range.first ());
            const bool letters = start < 0 && range.first ().size () == 1 && range.last ().size () == 1;
            const auto first = letters ? range.first ().front ().unicode () : start;
            const auto last = letters ? range.last ().front ().unicode () : number (range.last ());
            if (first < 0 || last - first + 1 != n)
            {
                return {};
            }
            indexes.clear ();
            for (auto i = first; i <= last; ++i)
            {
                indexes.append (letters ? QString (QChar (ushort (i))) : QString::number (i));
            }
        }
        if (!indexes.isEmpty () && indexes.size () != n)
        {
            return {};
        }
        QList<QPair<QString, qint64>> result;
        for (int i = 0; i < n; ++i)
        {
            const auto index = indexes.isEmpty () ? QString::number (i) : indexes.at (i).trimmed ();
            if (index.size () > 50)
            {
                return {};
            }
            result.append ({QString (name).replace ("%s", index), step * i});
        }
        return result;
    }

    /*! \brief Проверяет наличие правил специальной записи.
     * \param node Регистр или поле.
     * \return Допустимая обычная запись без специальных масок. */
    static bool simpleWrite (const Element& node)
    {
        return node.child ("modifiedWriteValues").tag.isEmpty () && node.child ("writeConstraint").tag.isEmpty ();
    }

    /*! \brief Загружает поля с учётом альтернативных представлений битовых границ.
     * \param reg Заполняемый регистр.
     * \param node Определение регистра.
     * \param access Унаследованные права.
     * \return Корректность полей для редактирования. */
    static bool fields (Register& reg, const Element& node, const QString& access)
    {
        QMap<QString, Element> previous;
        quint32 used = 0;
        for (const auto& source : node.child ("fields").children)
        {
            const auto field = inherit (source, previous);
            qint64 shift = number (field.value ("bitOffset", field.value ("lsb")));
            qint64 width = number (field.value ("bitWidth", "1"));
            if (!field.value ("msb").isEmpty ())
            {
                width = number (field.value ("msb")) - shift + 1;
            }
            if (!field.value ("bitRange").isEmpty ())
            {
                static const QRegularExpression bounds (R"(^\[(\d+):(\d+)\]$)");
                const auto match = bounds.match (field.value ("bitRange"));
                shift = number (match.captured (2));
                width = number (match.captured (1)) - shift + 1;
            }
            const auto rights = field.value ("access", access);
            if (rights != "read-only" && rights != "read-write" && rights != "read-writeOnce")
            {
                reg.readable = false;
            }
            reg.risky |= !field.child ("readAction").tag.isEmpty ();
            reg.writable &= simpleWrite (field) && rights != "read-writeOnce";
            const auto parts = expand (field);
            if (parts.isEmpty () || shift < 0 || width < 1 || shift + width > reg.bits)
            {
                return false;
            }
            for (const auto& [name, delta] : parts)
            {
                if (shift + delta + width > reg.bits)
                {
                    return false;
                }
                Field f {name, int (shift + delta), int (width), rights == "read-write"};
                const quint32 mask = f.mask () << f.shift;
                if ((used & mask) != 0)
                {
                    reg.writable = false;
                }
                used |= mask;
                f.description = field.value ("description").simplified ().left (500);
                for (const auto& entry : field.child ("enumeratedValues").children)
                {
                    const auto value = number (entry.value ("value"));
                    if (value >= 0 && value <= f.mask () && f.choices.size () < 128)
                    {
                        f.choices.insert (quint32 (value), entry.value ("name").left (100));
                    }
                }
                reg.fields.append (f);
                if (reg.fields.size () > 64)
                {
                    return false;
                }
            }
        }
        return true;
    }

    /*! \brief Формирует линейную карту с проверкой границ и числа развернутых элементов. */
    struct Reader
    {
        Device device; /*!< Строящееся описание. */
        int budget = 120000; /*!< Предельное число элементов после разворачивания. */

        /*! \brief Обходит вложенные регистры и кластеры.
         * \param nodes Список дочерних узлов.
         * \param prefix Название периферии с путём кластера.
         * \param base Базовый адрес группы.
         * \param size Унаследованная ширина.
         * \param rights Унаследованный доступ.
         * \return Не превышены ли ограничения размера. */
        bool visit (const QList<Element>& nodes, const QString& prefix, qint64 base, qint64 size, const QString& rights)
        {
            QMap<QString, Element> previous;
            for (const auto& source : nodes)
            {
                if (source.tag != "register" && source.tag != "cluster" && source.tag != "peripheral")
                {
                    continue;
                }
                const auto node = inherit (source, previous);
                const bool group = node.tag == "peripheral";
                const auto offset = number (node.value (group ? "baseAddress" : "addressOffset"));
                const auto width = node.value ("size").isNull () ? size : number (node.value ("size"));
                const auto access = node.value ("access", rights);
                const auto parts = expand (node);
                if (parts.isEmpty () || offset < 0)
                {
                    ++device.skipped;
                    continue;
                }
                for (const auto& [name, delta] : parts)
                {
                    if (--budget < 0 || device.regs.size () >= 16000)
                    {
                        return false;
                    }
                    const auto address = base + offset + delta;
                    if (address > 0xffffffffLL)
                    {
                        ++device.skipped;
                        continue;
                    }
                    if (node.tag != "register")
                    {
                        if (group)
                        {
                            for (const auto& child : node.children)
                            {
                                if (child.tag == "interrupt")
                                {
                                    const auto irq = number (child.value ("value"));
                                    if (irq >= 0 && irq < 496)
                                    {
                                        device.irqs.insert (int (irq), child.value ("name").left (100));
                                    }
                                }
                            }
                        }
                        if (!visit (group ? node.child ("registers").children : node.children, group ? name : prefix + "." + name, address, width, access))
                        {
                            return false;
                        }
                        continue;
                    }
                    if ((width != 8 && width != 16 && width != 32) || address % (width / 8) != 0)
                    {
                        ++device.skipped;
                        continue;
                    }
                    Register reg {prefix, name, quint32 (address)};
                    reg.bits = int (width);
                    reg.readable = access == "read-only" || access == "read-write" || access == "read-writeOnce";
                    reg.writable = access == "read-write" && simpleWrite (node) && address >= 0x40000000 && address < 0x60000000;
                    reg.description = node.value ("description").simplified ().left (500);
                    static const QRegularExpression unsafe (R"((^|_)([RT]?DR|[RT]X?DATA|SR|FIFO\d*|DATA\d*|RBR|CTRL_STK)$|FIFO)",
                                                            QRegularExpression::CaseInsensitiveOption);
                    reg.risky = !node.child ("readAction").tag.isEmpty () || unsafe.match (name).hasMatch () || address < 0x40000000 || address >= 0x60000000;
                    if (!fields (reg, node, access))
                    {
                        reg.risky = true;
                        reg.fields.clear ();
                        ++device.skipped;
                    }
                    reg.writable &= reg.readable && !reg.risky;
                    budget -= int (reg.fields.size ());
                    if (budget < 0)
                    {
                        return false;
                    }
                    device.regs.append (reg);
                }
            }
            return true;
        }
    };

    Device parse (const QByteArray& xml, QString& error)
    {
        error = "Invalid or unsupported CMSIS-SVD";
        if (xml.size () > 16 * 1024 * 1024)
        {
            return {};
        }
        QXmlStreamReader stream (xml);
        QList<Element> stack (1);
        int limit = 500000;
        while (!stream.atEnd ())
        {
            const auto token = stream.readNext ();
            if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::EntityReference)
            {
                return {};
            }
            if (token == QXmlStreamReader::StartElement)
            {
                if (--limit < 0 || stack.size () > 24)
                {
                    return {};
                }
                stack.append (Element {stream.name ().toString (), {}, stream.attributes ().value ("derivedFrom").toString ()});
            }
            else if (token == QXmlStreamReader::Characters && !stream.isWhitespace ())
            {
                stack.last ().text += stream.text ();
            }
            else if (token == QXmlStreamReader::EndElement)
            {
                auto child = stack.takeLast ();
                child.text = child.text.trimmed ();
                stack.last ().children.append (std::move (child));
            }
        }
        if (stream.hasError ())
        {
            error = stream.errorString () + " (" + QString::number (stream.lineNumber ()) + ")";
            return {};
        }
        const auto root = stack.first ().child ("device");
        Reader reader;
        reader.device.name = root.value ("name").left (100);
        if (reader.device.name.isEmpty () || number (root.value ("addressUnitBits", "8")) != 8 ||
            !reader.visit (root.child ("peripherals").children, {}, 0, number (root.value ("size", root.value ("width", "32"))),
                           root.value ("access", "read-only")) ||
            reader.device.regs.isEmpty ())
        {
            return {};
        }
        /* Альтернативные представления одного адреса нельзя обрабатывать независимо. */
        QSet<quint32> bytes;
        QSet<quint32> shared;
        QSet<QString> keys;
        for (const auto& reg : std::as_const (reader.device.regs))
        {
            if (keys.contains (reg.key ()))
            {
                return {};
            }
            keys.insert (reg.key ());
            for (int i = 0; i < reg.bits / 8; ++i)
            {
                if (bytes.contains (reg.address + i))
                {
                    shared.insert (reg.address + i);
                }
                bytes.insert (reg.address + i);
            }
        }
        for (auto& reg : reader.device.regs)
        {
            for (int i = 0; i < reg.bits / 8; ++i)
            {
                if (shared.contains (reg.address + i))
                {
                    reg.risky = true;
                    reg.writable = false;
                }
            }
        }
        error.clear ();
        return reader.device;
    }

    constexpr quint32 rcc = 0x40023800; /*!< Контроллер тактирования. */
    constexpr quint32 ahb = rcc + 0x30; /*!< Разрешения AHB1. */
    constexpr quint32 apb1 = rcc + 0x40; /*!< Разрешения APB1. */
    constexpr quint32 apb2 = rcc + 0x44; /*!< Разрешения APB2. */
    constexpr quint32 iabr = 0xe000e300; /*!< Активные прерывания NVIC. */
    constexpr quint32 icsr = 0xe000ed04; /*!< Активное исключение ядра. */

    /*! \brief Связывает последовательный порт с его тактированием. */
    struct SerialPort
    {
        QString name; /*!< Название блока. */
        quint32 base; /*!< Базовый адрес. */
        quint32 enable; /*!< Адрес разрешений APB. */
        int bit; /*!< Бит тактирования. */
    };
    static const SerialPort ports[] = {{"USART1", 0x40011000, apb2, 4}, {"USART2", 0x40004400, apb1, 17}, {"USART3", 0x40004800, apb1, 18},
                                       {"UART4", 0x40004c00, apb1, 19}, {"UART5", 0x40005000, apb1, 20},  {"USART6", 0x40011400, apb2, 5}};

    Device stm32f4 (const QString& id)
    {
        if (!id.startsWith ("STM32F405") && !id.startsWith ("STM32F407"))
        {
            return {};
        }
        Device device;
        device.name = id;
        device.builtin = true;
        auto& regs = device.regs;
        regs.append ({"RCC", "CR", rcc, {{"HSION", 0}, {"HSIRDY", 1}, {"HSEON", 16}, {"HSERDY", 17}, {"PLLON", 24}, {"PLLRDY", 25}}});
        regs.append ({"RCC",
                      "PLLCFGR",
                      rcc + 4,
                      {{"PLLM", 0, 6}, {"PLLN", 6, 9}, {"PLLP", 16, 2}, {"PLLSRC", 22, 1, false, {{0, "HSI"}, {1, "HSE"}}}, {"PLLQ", 24, 4}}});
        regs.append (
            {"RCC", "CFGR", rcc + 8, {{"SWS", 2, 2, false, {{0, "HSI"}, {1, "HSE"}, {2, "PLL"}}}, {"HPRE", 4, 4}, {"PPRE1", 10, 3}, {"PPRE2", 13, 3}}});
        regs.append ({"RCC", "AHB1ENR", ahb});
        regs.append ({"RCC", "APB1ENR", apb1});
        regs.append ({"RCC", "APB2ENR", apb2});
        const QChar package = id.size () > 9 ? id.at (9) : QChar ();
        for (int port = 0; port < 9; ++port)
        {
            if ((package == 'R' && port > 3 && port != 7) || (package == 'V' && port > 4 && port != 7))
            {
                continue;
            }
            const auto group = "GPIO" + QString (QChar ('A' + port));
            const quint32 base = 0x40020000 + 0x400 * port;
            regs[3].fields.append ({group + "EN", port});
            const QStringList names {"MODER", "OTYPER", "OSPEEDR", "PUPDR", "IDR", "ODR", "", "", "AFRL", "AFRH"};
            for (int n : {0, 1, 2, 3, 4, 5, 8, 9})
            {
                const int width = n >= 8 ? 4 : (n == 1 || n == 4 || n == 5 ? 1 : 2);
                Register reg {group, names[n], base + quint32 (4 * n)};
                reg.gate = ahb;
                reg.enableBit = port;
                reg.writable = n != 4;
                for (int pin = 0; pin < 16; ++pin)
                {
                    if ((n == 8 && pin >= 8) || (n == 9 && pin < 8) || (package == 'R' && port == 3 && pin != 2) ||
                        ((package == 'R' || package == 'V') && port == 7 && pin >= 2) || (port == 8 && pin >= 12))
                    {
                        continue;
                    }
                    Field f {"P" + group.right (1) + QString::number (pin), (pin * width) % 32, width, n != 4};
                    if (n == 0)
                    {
                        f.choices = {{0, "IN"}, {1, "OUT"}, {2, "AF"}, {3, "Analog"}};
                    }
                    if (n == 1)
                    {
                        f.choices = {{0, "Push-pull"}, {1, "Open drain"}};
                    }
                    if (n == 3)
                    {
                        f.choices = {{0, "—"}, {1, "Pull-up"}, {2, "Pull-down"}, {3, "Reserved"}};
                    }
                    reg.fields.append (f);
                }
                if (!reg.fields.isEmpty ())
                {
                    regs.append (reg);
                }
            }
        }
        for (const auto& port : ports)
        {
            regs[port.enable == apb1 ? 4 : 5].fields.append ({port.name + "EN", port.bit});
            const int start = int (regs.size ());
            regs.append ({port.name, "BRR", port.base + 8, {{"DIV_Mantissa", 4, 12, true}, {"DIV_Fraction", 0, 4, true}}});
            regs.append ({port.name,
                          "CR1",
                          port.base + 12,
                          {{"RE", 2, 1, true},
                           {"TE", 3, 1, true},
                           {"PS", 9, 1, true},
                           {"PCE", 10, 1, true},
                           {"M", 12, 1, true},
                           {"UE", 13, 1, true},
                           {"OVER8", 15, 1, true}}});
            regs.append ({port.name, "CR2", port.base + 16, {{"STOP", 12, 2, true, {{0, "1"}, {1, "0.5"}, {2, "2"}, {3, "1.5"}}}}});
            for (int i = start; i < regs.size (); ++i)
            {
                regs[i].gate = port.enable;
                regs[i].enableBit = port.bit;
                regs[i].writable = true;
            }
        }
        const auto irqNames =
            QStringLiteral ("WWDG PVD TAMP_STAMP RTC_WKUP FLASH RCC EXTI0 EXTI1 EXTI2 EXTI3 EXTI4 DMA1_Stream0 DMA1_Stream1 DMA1_Stream2 "
                            "DMA1_Stream3 DMA1_Stream4 DMA1_Stream5 DMA1_Stream6 ADC CAN1_TX CAN1_RX0 CAN1_RX1 CAN1_SCE EXTI9_5 TIM1_BRK_TIM9 "
                            "TIM1_UP_TIM10 TIM1_TRG_COM_TIM11 TIM1_CC TIM2 TIM3 TIM4 I2C1_EV I2C1_ER I2C2_EV I2C2_ER SPI1 SPI2 USART1 USART2 "
                            "USART3 EXTI15_10 RTC_Alarm OTG_FS_WKUP TIM8_BRK_TIM12 TIM8_UP_TIM13 TIM8_TRG_COM_TIM14 TIM8_CC DMA1_Stream7 FSMC "
                            "SDIO TIM5 SPI3 UART4 UART5 TIM6_DAC TIM7 DMA2_Stream0 DMA2_Stream1 DMA2_Stream2 DMA2_Stream3 DMA2_Stream4 ETH ETH_WKUP "
                            "CAN2_TX CAN2_RX0 CAN2_RX1 CAN2_SCE OTG_FS DMA2_Stream5 DMA2_Stream6 DMA2_Stream7 USART6 I2C3_EV I2C3_ER OTG_HS_EP1_OUT "
                            "OTG_HS_EP1_IN OTG_HS_WKUP OTG_HS DCMI Reserved RNG FPU")
                .split (' ');
        regs.append ({"SCB", "ICSR", icsr, {{"VECTACTIVE", 0, 9}, {"VECTPENDING", 12, 9}}});
        for (int bank = 0; bank < 3; ++bank)
        {
            Register reg {"NVIC", "IABR" + QString::number (bank), iabr + 4u * bank};
            for (int irq = bank * 32; irq < std::min (32 * (bank + 1), int (irqNames.size ())); ++irq)
            {
                if (irq == 79 || (id.startsWith ("STM32F405") && (irq == 61 || irq == 62 || irq == 78)))
                {
                    continue;
                }
                device.irqs.insert (irq, irqNames[irq]);
                reg.fields.append ({irqNames[irq], irq % 32});
            }
            regs.append (reg);
        }
        return device;
    }

    bool pollable (const Register& reg, bool preset, const QSet<QString>& selected, const Values& values)
    {
        return reg.readable && !reg.risky && (preset || selected.contains (reg.key ())) && (!reg.gate || (values.value (reg.gate) & (1u << reg.enableBit)));
    }

    QJsonObject decode (const Device& device, const Values& values, int hseHz, const QSet<QString>& selected)
    {
        QJsonObject out;
        for (const auto& reg : device.regs)
        {
            if (!values.contains (reg.address) || !pollable (reg, device.builtin, selected, values))
            {
                continue;
            }
            const auto word = values.value (reg.address);
            out.insert (reg.key (), double (word));
            for (const auto& field : reg.fields)
            {
                out.insert (reg.key () + "." + field.name, double (field.get (word)));
            }
        }
        if (!device.builtin)
        {
            return out;
        }
        QStringList active;
        for (auto it = device.irqs.cbegin (); it != device.irqs.cend (); ++it)
        {
            if (values.value (iabr + 4u * (it.key () / 32)) & (1u << (it.key () % 32)))
            {
                active << QString::number (it.key ()) + " " + it.value ();
            }
        }
        if (values.contains (iabr) && values.contains (iabr + 4) && values.contains (iabr + 8))
        {
            out.insert ("IRQ.Active", active.join (", "));
        }
        if (!values.contains (rcc + 8))
        {
            return out;
        }
        const auto cfgr = values.value (rcc + 8);
        const auto source = (cfgr >> 2) & 3;
        const auto pll = values.value (rcc + 4);
        const int m = pll & 63;
        const int n = (pll >> 6) & 511;
        const int p = 2 * (1 + ((pll >> 16) & 3));
        const int input = pll & (1u << 22) ? hseHz : 16000000;
        const double pllHz = m >= 2 && n >= 50 && n <= 432 ? double (input) * n / (m * p) : 0;
        const double sys = source == 0 ? 16000000 : source == 1 ? hseHz : source == 2 ? pllHz : 0;
        if (sys <= 0)
        {
            return out;
        }
        constexpr int ahbDiv[] = {1, 1, 1, 1, 1, 1, 1, 1, 2, 4, 8, 16, 64, 128, 256, 512};
        constexpr int apbDiv[] = {1, 1, 1, 1, 2, 4, 8, 16};
        const auto hclk = sys / ahbDiv[(cfgr >> 4) & 15];
        const auto pclk1 = hclk / apbDiv[(cfgr >> 10) & 7];
        const auto pclk2 = hclk / apbDiv[(cfgr >> 13) & 7];
        out.insert ("Clock.SYSCLK", qRound64 (sys));
        out.insert ("Clock.AHB", qRound64 (hclk));
        out.insert ("Clock.APB1", qRound64 (pclk1));
        out.insert ("Clock.APB2", qRound64 (pclk2));
        for (const auto& port : ports)
        {
            if (!out.value (port.name + ".CR1.UE").toInt ())
            {
                continue;
            }
            const auto brr = values.value (port.base + 8) & 0xffff;
            const bool over8 = values.value (port.base + 12) & (1u << 15);
            const auto divisor = over8 ? ((brr >> 4) * 8 + (brr & 7)) : brr;
            if (brr >= 16 && !(over8 && (brr & 8)))
            {
                out.insert (port.name + ".Baud", qRound64 ((port.enable == apb1 ? pclk1 : pclk2) / divisor));
            }
        }
        return out;
    }
}
