// CarrierWave Studio - theming
#pragma once

#include <QColor>
#include <QString>

class QApplication;

namespace cw::studio {

enum class ThemeMode { Dark, Light };

/// Colours used by the custom meters and the signal-flow editor. Widgets read
/// these rather than hard-coding colours, so a theme switch repaints everything
/// consistently, including the parts Qt stylesheets cannot reach.
struct ThemeColours {
    QColor background;
    QColor surface;
    QColor surfaceRaised;
    QColor border;
    QColor text;
    QColor textDim;
    QColor accent;

    // Metering. These follow broadcast convention: green up to the working
    // level, amber approaching the ceiling, red at and above it. A presenter
    // reads the colour, not the number, so the thresholds matter.
    QColor meterLow;
    QColor meterMid;
    QColor meterHigh;
    QColor meterPeak;
    QColor meterBackground;

    QColor onAir;
    QColor cued;
    QColor warning;
    QColor critical;
    QColor ok;
};

class Theme {
public:
    static void apply(QApplication& application, ThemeMode mode);
    [[nodiscard]] static ThemeMode mode() noexcept { return mode_; }
    [[nodiscard]] static const ThemeColours& colours() noexcept { return colours_; }

    /// Colour for a level in dBFS, used by every meter.
    [[nodiscard]] static QColor levelColour(double db);

    /// Colour for a loudness reading relative to the station target.
    [[nodiscard]] static QColor loudnessColour(double lufs, double target);

private:
    static QString styleSheet(ThemeMode mode);

    static ThemeMode    mode_;
    static ThemeColours colours_;
};

} // namespace cw::studio
