#include "Theme.hpp"

#include <QApplication>
#include <QPalette>

namespace cw::studio {

ThemeMode    Theme::mode_ = ThemeMode::Dark;
ThemeColours Theme::colours_{};

void Theme::apply(QApplication& application, ThemeMode mode) {
    mode_ = mode;

    if (mode == ThemeMode::Dark) {
        colours_ = ThemeColours{
            .background      = QColor(0x16, 0x18, 0x1d),
            .surface         = QColor(0x1e, 0x21, 0x27),
            .surfaceRaised   = QColor(0x28, 0x2c, 0x34),
            .border          = QColor(0x35, 0x3a, 0x44),
            .text            = QColor(0xe6, 0xe8, 0xec),
            .textDim         = QColor(0x8a, 0x92, 0xa0),
            .accent          = QColor(0x4c, 0x8d, 0xff),
            .meterLow        = QColor(0x3d, 0xd6, 0x8c),
            .meterMid        = QColor(0xf2, 0xc0, 0x4c),
            .meterHigh       = QColor(0xff, 0x6b, 0x4a),
            .meterPeak       = QColor(0xff, 0xff, 0xff),
            .meterBackground = QColor(0x12, 0x14, 0x18),
            .onAir           = QColor(0xff, 0x3b, 0x30),
            .cued            = QColor(0xf2, 0xc0, 0x4c),
            .warning         = QColor(0xf2, 0xc0, 0x4c),
            .critical        = QColor(0xff, 0x4a, 0x4a),
            .ok              = QColor(0x3d, 0xd6, 0x8c),
        };
    } else {
        colours_ = ThemeColours{
            .background      = QColor(0xf4, 0xf5, 0xf7),
            .surface         = QColor(0xff, 0xff, 0xff),
            .surfaceRaised   = QColor(0xe9, 0xeb, 0xef),
            .border          = QColor(0xc8, 0xcd, 0xd6),
            .text            = QColor(0x1a, 0x1d, 0x23),
            .textDim         = QColor(0x63, 0x6b, 0x78),
            .accent          = QColor(0x1a, 0x67, 0xd8),
            .meterLow        = QColor(0x1f, 0xa8, 0x63),
            .meterMid        = QColor(0xd8, 0x9c, 0x12),
            .meterHigh       = QColor(0xd8, 0x3a, 0x1c),
            .meterPeak       = QColor(0x1a, 0x1d, 0x23),
            .meterBackground = QColor(0xdd, 0xe1, 0xe7),
            .onAir           = QColor(0xd8, 0x1f, 0x1f),
            .cued            = QColor(0xd8, 0x9c, 0x12),
            .warning         = QColor(0xd8, 0x9c, 0x12),
            .critical        = QColor(0xd8, 0x1f, 0x1f),
            .ok              = QColor(0x1f, 0xa8, 0x63),
        };
    }

    QPalette palette;
    palette.setColor(QPalette::Window, colours_.background);
    palette.setColor(QPalette::WindowText, colours_.text);
    palette.setColor(QPalette::Base, colours_.surface);
    palette.setColor(QPalette::AlternateBase, colours_.surfaceRaised);
    palette.setColor(QPalette::Text, colours_.text);
    palette.setColor(QPalette::Button, colours_.surfaceRaised);
    palette.setColor(QPalette::ButtonText, colours_.text);
    palette.setColor(QPalette::Highlight, colours_.accent);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::ToolTipBase, colours_.surfaceRaised);
    palette.setColor(QPalette::ToolTipText, colours_.text);
    palette.setColor(QPalette::Disabled, QPalette::Text, colours_.textDim);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, colours_.textDim);

    application.setPalette(palette);
    application.setStyleSheet(styleSheet(mode));
}

QColor Theme::levelColour(double db) {
    // -18 dBFS is the nominal working level, -6 the caution point, 0 the wall.
    if (db >= -0.3) return colours_.meterHigh;
    if (db >= -6.0) return colours_.meterMid;
    return colours_.meterLow;
}

QColor Theme::loudnessColour(double lufs, double target) {
    const double deviation = lufs - target;
    if (deviation > 2.0 || deviation < -6.0) return colours_.warning;
    if (deviation > 1.0 || deviation < -3.0) return colours_.meterMid;
    return colours_.ok;
}

QString Theme::styleSheet(ThemeMode mode) {
    const auto& c = colours_;
    auto hex = [](const QColor& colour) { return colour.name(QColor::HexRgb); };

    // Touch targets are deliberately large: studio machines are often driven
    // with a touchscreen, sometimes by someone wearing headphones and reading
    // a script at the same time.
    return QString(R"(
        QWidget { font-size: 13px; }
        QMainWindow::separator { background: %BORDER%; width: 4px; height: 4px; }

        QDockWidget {
            titlebar-close-icon: none; titlebar-normal-icon: none;
            color: %TEXTDIM%; font-weight: 600;
        }
        QDockWidget::title {
            background: %RAISED%; padding: 6px 10px;
            border-bottom: 1px solid %BORDER%;
        }

        QGroupBox {
            border: 1px solid %BORDER%; border-radius: 6px;
            margin-top: 14px; padding-top: 10px; background: %SURFACE%;
        }
        QGroupBox::title {
            subcontrol-origin: margin; left: 10px; padding: 0 4px;
            color: %TEXTDIM%; font-weight: 600;
        }

        QPushButton {
            background: %RAISED%; color: %TEXT%;
            border: 1px solid %BORDER%; border-radius: 5px;
            padding: 8px 14px; min-height: 20px;
        }
        QPushButton:hover   { border-color: %ACCENT%; }
        QPushButton:pressed { background: %ACCENT%; color: white; }
        QPushButton:checked { background: %ACCENT%; color: white; border-color: %ACCENT%; }
        QPushButton:disabled { color: %TEXTDIM%; }

        QPushButton#onAirButton:checked { background: %ONAIR%; border-color: %ONAIR%; }
        QPushButton#playButton:checked  { background: %OK%; border-color: %OK%; color: #10130f; }

        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox {
            background: %SURFACE%; color: %TEXT%;
            border: 1px solid %BORDER%; border-radius: 5px; padding: 6px 8px;
        }
        QLineEdit:focus, QComboBox:focus { border-color: %ACCENT%; }
        QComboBox::drop-down { border: none; width: 20px; }

        QTableView, QTreeView, QListView {
            background: %SURFACE%; alternate-background-color: %RAISED%;
            border: 1px solid %BORDER%; border-radius: 6px;
            gridline-color: %BORDER%; selection-background-color: %ACCENT%;
        }
        QHeaderView::section {
            background: %RAISED%; color: %TEXTDIM%; padding: 6px;
            border: none; border-bottom: 1px solid %BORDER%; font-weight: 600;
        }

        QSlider::groove:vertical { width: 6px; background: %METERBG%; border-radius: 3px; }
        QSlider::handle:vertical {
            background: %TEXT%; height: 22px; margin: 0 -8px; border-radius: 4px;
        }
        QSlider::groove:horizontal { height: 6px; background: %METERBG%; border-radius: 3px; }
        QSlider::handle:horizontal {
            background: %TEXT%; width: 18px; margin: -7px 0; border-radius: 4px;
        }

        QTabBar::tab {
            background: transparent; color: %TEXTDIM%;
            padding: 8px 16px; border-bottom: 2px solid transparent;
        }
        QTabBar::tab:selected { color: %TEXT%; border-bottom-color: %ACCENT%; }

        QScrollBar:vertical   { background: transparent; width: 10px; }
        QScrollBar:horizontal { background: transparent; height: 10px; }
        QScrollBar::handle    { background: %BORDER%; border-radius: 5px; min-height: 30px; }
        QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }

        QStatusBar { background: %RAISED%; border-top: 1px solid %BORDER%; }
        QToolTip {
            background: %RAISED%; color: %TEXT%;
            border: 1px solid %BORDER%; padding: 4px;
        }
    )")
        .replace("%BORDER%",  hex(c.border))
        .replace("%SURFACE%", hex(c.surface))
        .replace("%RAISED%",  hex(c.surfaceRaised))
        .replace("%TEXTDIM%", hex(c.textDim))
        .replace("%TEXT%",    hex(c.text))
        .replace("%ACCENT%",  hex(c.accent))
        .replace("%METERBG%", hex(c.meterBackground))
        .replace("%ONAIR%",   hex(c.onAir))
        .replace("%OK%",      hex(c.ok))
        + (mode == ThemeMode::Dark ? QString() : QString());
}

} // namespace cw::studio
