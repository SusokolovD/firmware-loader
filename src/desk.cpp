/*!
 * \file desk.cpp
 * \brief Оформление окон, элементов управления и пиктограмм.
 * \version 0.9.0
 * \date 2026-12-29
 */

#include "desk.h"

#include <QApplication>
#include <QPainter>
#include <QSvgRenderer>

namespace UiKit
{
    bool ru = true;
    bool night = false;

    QString txt (const QString& russian, const QString& english)
    {
        return ru ? russian : english;
    }

    QString hexAddress (quint64 address)
    {
        return "0x" + QString::number (address, 16).toUpper ().rightJustified (8, '0');
    }

    QString amount (qint64 count)
    {
        if (count > 0 && count % 1024 == 0)
        {
            return QString::number (count / 1024) + txt (" КиБ", " KiB");
        }
        return QString::number (count) + txt (" Б", " B");
    }

    QJsonObject byId (const QJsonArray& rows, const QString& key)
    {
        for (const auto& entry : rows)
        {
            if (entry.toObject ().value ("id") == key)
            {
                return entry.toObject ();
            }
        }
        return {};
    }

    QIcon glyph (const QString& name, const QString& color)
    {
        static const QMap<QString, QString> paths {
            {"chip", "M5 5h14v14H5z M9 9h6v6H9z M9 2v3m6-3v3M9 19v3m6-3v3M2 9h3m-3 6h3M19 9h3m-3 6h3"},
            {"file", "M13 3H5v18h14V9z M13 3v6h6M9 13h6m-6 4h4"},
            {"open", "M3 19V5h7l2 3h8v2M3 19l3-8h16l-3 8z"},
            {"save", "M4 3h13l4 4v14H4z M8 3v6h8V3M8 21v-8h9v8"},
            {"add", "M5 12h14M12 5v14"},
            {"folder", "M3 6h7l2 2h9v12H3z M9 14h6m-3-3v6"},
            {"edit", "M4 16L17 3l4 4L8 20l-5 1z M14 6l4 4"},
            {"erase", "M3 14l11-11 7 7-10 10H9z M8 9l8 8m-7 3h12"},
            {"scan", "M3 9V4h5m8 0h5v5M3 15v5h5m8 0h5v-5M2 12h20M8 8h8m-8 8h8"},
            {"run", "M12 2v13m-5-5 5 5 5-5M4 15v5h16v-5"},
            {"ram", "M2 6h20v11H2zM5 10v3m5-3v3m4-3v3m5-3v3M5 17v2m4-2v2m6-2v2m4-2v2"},
            {"usb", "M12 18V3m-3 3 3-3 3 3M5 10v3l7 4m7-8v3l-7 3M3.5 9a1.5 1.5 0 1 0 3 0a1.5 1.5 0 1 0-3 0M18 7h2v2h-2zM10 20a2 2 0 1 0 4 0a2 2 0 1 0-4 0"},
            {"copy", "M9 9h12v12H9zM15 5V3H3v12h2"},
            {"close", "M5 5l14 14m0-14L5 19"},
            {"stop", "M5 5h14v14H5z"},
            {"check", "M4 13l5 5L20 6"},
            {"link", "M2 13h5l3-9 4 16 3-8h5"},
            {"play", "M6 4l14 8-14 8z"},
            {"pause", "M8 5v14M16 5v14"},
            {"step", "M4 5l11 7-11 7zM19 5v14"},
            {"expand", "M9 4H4v5m11-5h5v5M4 15v5h5m6 0h5v-5"},
            {"collapse", "M4 9h5V4m11 5h-5V4M4 15h5v5m11-5h-5v5"},
            {"moon", "M21 13A9 9 0 1 1 11 3a8 8 0 0 0 10 10z"},
            {"sun", "M8 12a4 4 0 1 0 8 0a4 4 0 1 0-8 0M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1 1m12 12 1 1M5 19l1-1M18 6l1-1"},
            {"settings", "M3 6h7m4 0h7M3 12h12m4 0h2M3 18h3m4 0h11M10 4h4v4h-4zM15 10h4v4h-4zM6 16h4v4H6z"},
            {"help", "M3 12a9 9 0 1 0 18 0a9 9 0 1 0-18 0M9 9a3 3 0 0 1 6 0c0 3-3 2-3 5m0 3v.2"},
            {"clear", "M4 6h16M9 3h6M6 6l1 15h10l1-15M10 10v7m4-7v7"},
            {"compare", "M3 8h17l-5-5m6 13H4l5 5"},
            {"read", "M4 3h16v18H4zM8 8h8m-8 4h8m-8 4h5"},
            {"log", "M4 6l6 6-6 6m9 0h7"},
            {"more", "M4 12h1m6.5 0h1m6.5 0h1"},
            {"cycle", "M20 10a8 8 0 0 0-14-4L3 9m0-6v6h6M4 14a8 8 0 0 0 14 4l3-3m0 6v-6h-6"}};
        QIcon icon;
        if (!paths.contains (name))
        {
            return icon;
        }
        const QString stroke = color.isEmpty () ? (night ? "#c0ccda" : "#476078") : color;
        const QString svg = QStringLiteral ("<svg viewBox='0 0 24 24'><path d='%1' fill='none' stroke='%2' stroke-width='1.8' "
                                            "stroke-linecap='round' stroke-linejoin='round'/></svg>")
                                .arg (paths.value (name), stroke);
        QSvgRenderer renderer (svg.toUtf8 ());
        for (int size : {16, 20, 24, 32, 48, 64})
        {
            QPixmap pixels (size, size);
            pixels.fill (Qt::transparent);
            QPainter painter (&pixels);
            renderer.render (&painter);
            painter.end ();
            icon.addPixmap (pixels);
        }
        return icon;
    }

    QPushButton* button (const QString& text, const QString& icon, const QString& role)
    {
        auto* item = new QPushButton (text);
        item->setObjectName (role);
        item->setCursor (Qt::PointingHandCursor);
        item->setAutoDefault (false);
        if (!icon.isEmpty ())
        {
            item->setIcon (glyph (icon, role == "primary" ? "#ffffff" : role == "danger" ? "#dd6053" : QString ()));
            item->setIconSize (QSize (17, 17));
        }
        if (text.isEmpty ())
        {
            item->setFixedWidth (32);
        }
        return item;
    }

    QLabel* label (const QString& text, const QString& role)
    {
        auto* item = new QLabel (text);
        item->setTextFormat (Qt::PlainText);
        item->setObjectName (role);
        return item;
    }

    QWidget* field (const QString& caption, QWidget* widget)
    {
        auto* box = new QWidget;
        auto* layout = new QVBoxLayout (box);
        layout->setContentsMargins (0, 0, 0, 0);
        layout->setSpacing (5);
        auto* title = label (caption, "caption");
        title->setBuddy (widget);
        layout->addWidget (title);
        layout->addWidget (widget);
        return box;
    }

    QWidget* rule ()
    {
        auto* line = new QWidget;
        line->setObjectName ("rule");
        line->setFixedHeight (1);
        return line;
    }

    void applyTheme ()
    {
        const QString bg = night ? "#161d26" : "#ffffff";
        const QString soft = night ? "#11171f" : "#f4f7fa";
        const QString line = night ? "#303e4d" : "#dde4ea";
        const QString edge = night ? "#405063" : "#c9d4df";
        const QString ink = night ? "#e6eef7" : "#192c40";
        const QString mute = night ? "#9db0c4" : "#607389";
        const QString accent = night ? "#51d5c1" : "#007567";
        const QString pale = night ? "#163934" : "#e2f5f0";
        QPalette palette;
        palette.setColor (QPalette::Window, QColor (bg));
        palette.setColor (QPalette::Base, QColor (bg));
        palette.setColor (QPalette::AlternateBase, QColor (soft));
        palette.setColor (QPalette::Button, QColor (soft));
        palette.setColor (QPalette::Highlight, QColor ("#08786d"));
        palette.setColor (QPalette::HighlightedText, Qt::white);
        palette.setColor (QPalette::ToolTipBase, QColor (bg));
        for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText, QPalette::ToolTipText})
        {
            palette.setColor (role, QColor (ink));
            palette.setColor (QPalette::Disabled, role, QColor (mute));
        }
        palette.setColor (QPalette::PlaceholderText, QColor (mute));
        qApp->setPalette (palette);
        QString css = R"(
QWidget {font-family:"Segoe UI","DejaVu Sans";font-size:14px;color:@ink;}
QMainWindow,QDialog,QWidget#surface {background:@bg;}
QWidget#sidebar,QWidget#soft,QMenu::separator {background:@soft;}
QWidget#rule,QSplitter::handle {background:@line;}
QSplitter::handle:hover {background:@accent;}
QLabel#brand {font-size:17px;font-weight:650;}
QLabel#title {font-size:22px;font-weight:650;}
QLabel#caption {font-size:13px;font-weight:550;color:@mute;}
QLabel#group {font-weight:600;}
QLabel#overline {font-weight:650;font-size:12px;letter-spacing:1px;color:@mute;}
QLabel#muted {font-size:13px;color:@mute;}
QLabel#accent {color:@accent;font-weight:600;}
QLabel#warning {color:@warn;}
QLabel#mono,QLineEdit#mono,QTableView#hex {font-family:Consolas,"DejaVu Sans Mono";font-size:14px;}
QLabel#mono {font-size:15px;}
QLineEdit,QComboBox,QSpinBox,QDoubleSpinBox,QPlainTextEdit,QTextEdit,QListWidget,QTableView {border:1px solid @edge;border-radius:5px;background:@bg;}
QLineEdit,QComboBox,QSpinBox,QDoubleSpinBox {min-height:31px;padding:0 8px;}
QComboBox,QSpinBox,QDoubleSpinBox {padding-right:26px;}
QComboBox::drop-down {width:26px;border:0;}
QComboBox::down-arrow,QSpinBox::down-arrow,QDoubleSpinBox::down-arrow {image:url(:/assets/down.xpm);width:11px;height:7px;}
QSpinBox::up-arrow,QDoubleSpinBox::up-arrow {image:url(:/assets/up.xpm);width:11px;height:7px;}
QSpinBox::up-button,QDoubleSpinBox::up-button {subcontrol-origin:border;subcontrol-position:top right;width:25px;height:16px;border:0;}
QSpinBox::down-button,QDoubleSpinBox::down-button {subcontrol-origin:border;subcontrol-position:bottom right;width:25px;height:16px;border:0;}
QComboBox QAbstractItemView,QMenu {background:@bg;border:1px solid @edge;padding:4px;selection-background-color:@pale;selection-color:@accent;}
QComboBox QAbstractItemView::item,QMenu::item {padding:6px 12px;}
QMenu::item:selected {background:@pale;color:@accent;}
QLineEdit:focus,QComboBox:focus,QSpinBox:focus,QPlainTextEdit:focus {border:1px solid @accent;}
QPushButton {min-height:31px;padding:0 12px;font-weight:550;border-radius:5px;border:1px solid @edge;background:@bg;}
QPushButton#flat,QPushButton#tool {border-color:transparent;background:transparent;padding:0 6px;}
QPushButton#tool {padding:0;}
QPushButton:hover {background:@soft;border-color:@mute;}
QPushButton#flat:hover,QPushButton#tool:hover,QPushButton#flat:checked,QPushButton#tool:checked {background:@pale;color:@accent;}
QPushButton:focus {border-color:@accent;}
QPushButton:pressed {background:@line;}
QPushButton#primary {background:#007e70;border-color:#007e70;color:white;font-weight:600;padding:0 18px;}
QPushButton#primary:hover {background:#006c5f;}
QPushButton#primary:pressed {background:#04564f;}
QPushButton#danger {color:@warn;}
QPushButton:disabled,QPushButton#primary:disabled,QPushButton#danger:disabled,
QLineEdit:disabled,QComboBox:disabled {background:@soft;color:@mute;border-color:@line;}
QTreeWidget#devices,QListWidget#ports {background:transparent;border:none;outline:0;}
QTreeWidget#devices::item,QListWidget#ports::item {padding:5px;border-radius:5px;}
QTreeWidget#devices::item:hover,QListWidget#ports::item:hover {background:@line;}
QTreeWidget#devices::item:selected,QListWidget#ports::item:selected {background:@pale;color:@accent;}
QTreeWidget#devices::branch:selected {background:@soft;}
QTabWidget::pane {border:0;border-top:1px solid @line;}
QTabBar::tab {padding:10px 12px;margin-right:8px;font-weight:600;color:@mute;border-bottom:2px solid transparent;}
QTabBar::tab:selected {border-bottom:2px solid @accent;color:@accent;}
QTabBar::tab:hover {color:@accent;}
QTabBar#debugBar::tab {padding:7px 8px;margin-right:2px;font-size:13px;}
QPushButton#debugFocus {padding:0 7px;border-color:transparent;background:@soft;}
QPushButton#debugFocus:hover {background:@pale;color:@accent;}
QPushButton#debugAttach {background:#007e70;border-color:#007e70;color:white;}
QPushButton#debugAttach:hover {background:#006c5f;}
QPushButton#debugAttach:disabled {background:@soft;border-color:@line;color:@mute;}
QFrame#drop {border:1px dashed @edge;border-radius:7px;background:@soft;}
QFrame#drop:hover {border-color:@accent;}
QHeaderView::section {background:@soft;color:@mute;border:0;border-bottom:1px solid @line;padding:4px;font-size:12px;font-weight:600;}
QTableView {gridline-color:@line;selection-background-color:#08786d;selection-color:white;}
QPlainTextEdit#log {font-family:Consolas,"DejaVu Sans Mono";font-size:13px;border:0;background:@bg;}
QProgressBar {background:@line;max-height:3px;border:0;}
QProgressBar::chunk {background:@accent;}
QScrollBar:vertical {width:10px;background:transparent;}
QScrollBar:horizontal {height:10px;background:transparent;}
QScrollBar::handle {background:@edge;border-radius:4px;min-height:24px;min-width:24px;}
QScrollBar::add-line,QScrollBar::sub-line {height:0;width:0;}
QScrollBar::add-page,QScrollBar::sub-page {background:transparent;}
QToolTip {color:@ink;background:@bg;border:1px solid @edge;padding:4px;}
)";
        css.replace ("@bg", bg).replace ("@ink", ink).replace ("@soft", soft).replace ("@mute", mute).replace ("@edge", edge).replace ("@line", line);
        css.replace ("@accent", accent).replace ("@pale", pale).replace ("@warn", night ? "#ff9f89" : "#b63a24");
        qApp->setStyleSheet (css);
    }
}
