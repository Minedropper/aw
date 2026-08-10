// CarrierWave Studio - custom broadcast widgets
//
// These are the parts a stylesheet cannot provide: meters that have to be read
// at a glance from two metres away, and a spectrum that has to redraw at 30 Hz
// without stalling the UI.
#pragma once

#include "cw/dsp/Analyzer.hpp"

#include <QElapsedTimer>
#include <QVector>
#include <QWidget>

namespace cw::studio {

/// Peak and RMS bar meter with a falling peak-hold marker.
class LevelMeter : public QWidget {
    Q_OBJECT
public:
    explicit LevelMeter(Qt::Orientation orientation = Qt::Vertical, QWidget* parent = nullptr);

    void setChannelCount(int channels);
    /// Levels are linear gain, as the engine reports them.
    void setLevels(const QVector<double>& peaks, const QVector<double>& rms = {});
    void setRange(double minimumDb, double maximumDb);
    void setScaleVisible(bool visible) { showScale_ = visible; update(); }

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    void drawChannel(QPainter& painter, const QRectF& rect, double peakDb, double rmsDb,
                     double holdDb) const;
    [[nodiscard]] double normalise(double db) const;

    Qt::Orientation  orientation_;
    int              channels_{2};
    QVector<double>  peakDb_, rmsDb_, holdDb_;
    QVector<qint64>  holdSince_;
    double           minimumDb_{-60.0};
    double           maximumDb_{6.0};
    bool             showScale_{true};
    QElapsedTimer    clock_;
};

/// EBU R128 loudness display: momentary, short-term and integrated against the
/// station target, with the true-peak ceiling shown as a hard line.
class LoudnessMeter : public QWidget {
    Q_OBJECT
public:
    explicit LoudnessMeter(QWidget* parent = nullptr);

    void setTarget(double lufs, double ceilingDbtp);
    void setValues(double momentary, double shortTerm, double integrated,
                   double truePeakDbtp, double range);

    [[nodiscard]] QSize sizeHint() const override { return { 260, 150 }; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    double target_{-16.0}, ceiling_{-1.0};
    double momentary_{-70.0}, shortTerm_{-70.0}, integrated_{-70.0};
    double truePeak_{-200.0}, range_{0.0};
};

/// Log-frequency spectrum with peak hold, fed from the DSP analyser.
class SpectrumView : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumView(QWidget* parent = nullptr);

    void setBands(const std::vector<dsp::SpectrumBand>& bands);
    void setFloor(double db) { floorDb_ = db; update(); }

    [[nodiscard]] QSize sizeHint() const override { return { 400, 160 }; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<dsp::SpectrumBand> bands_;
    double floorDb_{-90.0};
};

/// Correlation meter. Anything persistently negative means the programme will
/// partially cancel in mono, which is still how a lot of radio is heard.
class CorrelationMeter : public QWidget {
    Q_OBJECT
public:
    explicit CorrelationMeter(QWidget* parent = nullptr);
    void setCorrelation(double value);

    [[nodiscard]] QSize sizeHint() const override { return { 200, 34 }; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    double correlation_{1.0};
    double displayed_{1.0};
};

/// Circular remaining-time display for a deck, readable across the studio.
class TimeDisplay : public QWidget {
    Q_OBJECT
public:
    explicit TimeDisplay(QWidget* parent = nullptr);

    void setTimes(double positionSeconds, double durationSeconds, double remainingSeconds);
    void setOnAir(bool onAir);
    void setIntroOutro(double introSeconds, double outroSeconds);

    [[nodiscard]] QSize sizeHint() const override { return { 150, 150 }; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    double position_{0.0}, duration_{0.0}, remaining_{0.0};
    double intro_{0.0}, outro_{0.0};
    bool   onAir_{false};
};

/// Formats seconds as m:ss or h:mm:ss, the way a playout log reads.
[[nodiscard]] QString formatDuration(double seconds, bool withSign = false);

} // namespace cw::studio
