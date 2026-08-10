#include "Widgets.hpp"

#include "Theme.hpp"
#include "cw/core/Types.hpp"

#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace cw::studio {
namespace {

constexpr double kPeakHoldMs = 1600.0;

double toDb(double linear) {
    return linear > 1e-7 ? 20.0 * std::log10(linear) : -200.0;
}

} // namespace

QString formatDuration(double seconds, bool withSign) {
    const bool negative = seconds < 0.0;
    double value = std::fabs(seconds);

    const int hours   = static_cast<int>(value) / 3600;
    const int minutes = (static_cast<int>(value) % 3600) / 60;
    const int secs    = static_cast<int>(value) % 60;

    QString text;
    if (hours > 0)
        text = QString("%1:%2:%3").arg(hours).arg(minutes, 2, 10, QChar('0'))
                                  .arg(secs, 2, 10, QChar('0'));
    else
        text = QString("%1:%2").arg(minutes).arg(secs, 2, 10, QChar('0'));

    if (withSign) text.prepend(negative ? '-' : '+');
    else if (negative) text.prepend('-');
    return text;
}

// ----------------------------------------------------------------- LevelMeter

LevelMeter::LevelMeter(Qt::Orientation orientation, QWidget* parent)
    : QWidget(parent), orientation_(orientation) {
    setChannelCount(2);
    clock_.start();
    setToolTip(tr("Peak and RMS. Click to reset the peak hold."));
}

void LevelMeter::setChannelCount(int channels) {
    channels_ = std::max(1, channels);
    peakDb_.fill(-200.0, channels_);
    rmsDb_.fill(-200.0, channels_);
    holdDb_.fill(-200.0, channels_);
    holdSince_.fill(0, channels_);
    update();
}

void LevelMeter::setRange(double minimumDb, double maximumDb) {
    minimumDb_ = minimumDb;
    maximumDb_ = maximumDb;
    update();
}

void LevelMeter::setLevels(const QVector<double>& peaks, const QVector<double>& rms) {
    const auto now = clock_.elapsed();
    for (int i = 0; i < channels_ && i < peaks.size(); ++i) {
        peakDb_[i] = toDb(peaks[i]);
        rmsDb_[i]  = i < rms.size() ? toDb(rms[i]) : peakDb_[i] - 3.0;

        // Peak hold: rise instantly, hold, then fall at a readable rate.
        if (peakDb_[i] >= holdDb_[i]) {
            holdDb_[i]    = peakDb_[i];
            holdSince_[i] = now;
        } else if (now - holdSince_[i] > static_cast<qint64>(kPeakHoldMs)) {
            holdDb_[i] -= 0.4;
        }
    }
    update();
}

void LevelMeter::mousePressEvent(QMouseEvent* event) {
    holdDb_.fill(-200.0);
    update();
    QWidget::mousePressEvent(event);
}

QSize LevelMeter::sizeHint() const {
    return orientation_ == Qt::Vertical ? QSize(showScale_ ? 54 : 26, 220)
                                        : QSize(240, showScale_ ? 46 : 24);
}

QSize LevelMeter::minimumSizeHint() const {
    return orientation_ == Qt::Vertical ? QSize(18, 80) : QSize(80, 18);
}

double LevelMeter::normalise(double db) const {
    if (maximumDb_ <= minimumDb_) return 0.0;
    return std::clamp((db - minimumDb_) / (maximumDb_ - minimumDb_), 0.0, 1.0);
}

void LevelMeter::drawChannel(QPainter& painter, const QRectF& rect, double peakDb,
                             double rmsDb, double holdDb) const {
    const auto& colours = Theme::colours();
    painter.fillRect(rect, colours.meterBackground);

    const double peakFraction = normalise(peakDb);
    const double rmsFraction  = normalise(rmsDb);

    // A single gradient across the whole meter means the colour of the bar tip
    // always encodes the actual level, without banding artefacts.
    QLinearGradient gradient;
    if (orientation_ == Qt::Vertical) gradient = QLinearGradient(rect.left(), rect.bottom(),
                                                                 rect.left(), rect.top());
    else                              gradient = QLinearGradient(rect.left(), rect.top(),
                                                                 rect.right(), rect.top());

    const double amber = normalise(-6.0);
    const double red   = normalise(-0.3);
    gradient.setColorAt(0.0, colours.meterLow);
    gradient.setColorAt(std::clamp(amber - 0.001, 0.0, 1.0), colours.meterLow);
    gradient.setColorAt(std::clamp(amber, 0.0, 1.0), colours.meterMid);
    gradient.setColorAt(std::clamp(red - 0.001, 0.0, 1.0), colours.meterMid);
    gradient.setColorAt(std::clamp(red, 0.0, 1.0), colours.meterHigh);
    gradient.setColorAt(1.0, colours.meterHigh);

    QRectF peakRect = rect;
    QRectF rmsRect  = rect;
    if (orientation_ == Qt::Vertical) {
        peakRect.setTop(rect.bottom() - rect.height() * peakFraction);
        rmsRect.setTop(rect.bottom() - rect.height() * rmsFraction);
    } else {
        peakRect.setRight(rect.left() + rect.width() * peakFraction);
        rmsRect.setRight(rect.left() + rect.width() * rmsFraction);
    }

    painter.fillRect(peakRect, QBrush(gradient));

    // RMS is drawn as a brighter overlay so both readings share one bar.
    QColor rmsColour = colours.text;
    rmsColour.setAlpha(60);
    painter.fillRect(rmsRect, rmsColour);

    if (holdDb > minimumDb_) {
        painter.setPen(QPen(colours.meterPeak, 2));
        const double holdFraction = normalise(holdDb);
        if (orientation_ == Qt::Vertical) {
            const double y = rect.bottom() - rect.height() * holdFraction;
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        } else {
            const double x = rect.left() + rect.width() * holdFraction;
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
    }
}

void LevelMeter::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    const auto& colours = Theme::colours();
    QRectF area = rect().adjusted(1, 1, -1, -1);

    const int scaleSize = showScale_ ? 26 : 0;
    QRectF scaleArea;
    if (showScale_) {
        if (orientation_ == Qt::Vertical) {
            scaleArea = QRectF(area.right() - scaleSize, area.top(), scaleSize, area.height());
            area.setRight(area.right() - scaleSize - 2);
        } else {
            scaleArea = QRectF(area.left(), area.bottom() - 18, area.width(), 18);
            area.setBottom(area.bottom() - 20);
        }
    }

    const double gap = 2.0;
    for (int i = 0; i < channels_; ++i) {
        QRectF channelRect = area;
        if (orientation_ == Qt::Vertical) {
            const double width = (area.width() - gap * (channels_ - 1)) / channels_;
            channelRect.setLeft(area.left() + i * (width + gap));
            channelRect.setWidth(width);
        } else {
            const double height = (area.height() - gap * (channels_ - 1)) / channels_;
            channelRect.setTop(area.top() + i * (height + gap));
            channelRect.setHeight(height);
        }
        drawChannel(painter, channelRect, peakDb_[i], rmsDb_[i], holdDb_[i]);
    }

    if (showScale_) {
        painter.setPen(colours.textDim);
        QFont font = painter.font();
        font.setPointSizeF(7.5);
        painter.setFont(font);

        for (double db : { 0.0, -6.0, -12.0, -18.0, -24.0, -36.0, -48.0 }) {
            if (db < minimumDb_) continue;
            const double fraction = normalise(db);
            if (orientation_ == Qt::Vertical) {
                const double y = area.bottom() - area.height() * fraction;
                painter.drawText(QRectF(scaleArea.left(), y - 7, scaleArea.width(), 14),
                                 Qt::AlignLeft | Qt::AlignVCenter, QString::number(int(db)));
            } else {
                const double x = area.left() + area.width() * fraction;
                painter.drawText(QRectF(x - 14, scaleArea.top(), 28, scaleArea.height()),
                                 Qt::AlignCenter, QString::number(int(db)));
            }
        }
    }

    painter.setPen(QPen(colours.border, 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
}

// -------------------------------------------------------------- LoudnessMeter

LoudnessMeter::LoudnessMeter(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(120);
    setToolTip(tr("EBU R128 loudness against the station target"));
}

void LoudnessMeter::setTarget(double lufs, double ceilingDbtp) {
    target_  = lufs;
    ceiling_ = ceilingDbtp;
    update();
}

void LoudnessMeter::setValues(double momentary, double shortTerm, double integrated,
                              double truePeakDbtp, double range) {
    momentary_  = momentary;
    shortTerm_  = shortTerm;
    integrated_ = integrated;
    truePeak_   = truePeakDbtp;
    range_      = range;
    update();
}

void LoudnessMeter::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const auto& colours = Theme::colours();
    painter.fillRect(rect(), colours.surface);

    // The scale is centred on the target, which is how an operator actually
    // reads it: "am I at target", not "what absolute LUFS am I at".
    const double lowLufs  = target_ - 18.0;
    const double highLufs = target_ + 9.0;
    auto position = [&](double lufs) {
        return std::clamp((lufs - lowLufs) / (highLufs - lowLufs), 0.0, 1.0);
    };

    const QRectF area = rect().adjusted(8, 8, -8, -8);
    const double barHeight = 20.0;
    const double spacing   = 6.0;

    struct Row { const char* label; double value; bool filled; };
    const Row rows[] = {
        { "M",  momentary_,  true  },
        { "S",  shortTerm_,  true  },
        { "I",  integrated_, false },
    };

    QFont labelFont = painter.font();
    labelFont.setBold(true);
    labelFont.setPointSizeF(9.0);

    double y = area.top();
    for (const auto& row : rows) {
        const QRectF labelRect(area.left(), y, 18, barHeight);
        painter.setFont(labelFont);
        painter.setPen(colours.textDim);
        painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, row.label);

        const QRectF track(area.left() + 22, y, area.width() - 90, barHeight);
        painter.fillRect(track, colours.meterBackground);

        // Target band: +/- 1 LU is the tolerance most delivery specs allow.
        const QRectF targetBand(track.left() + track.width() * position(target_ - 1.0), track.top(),
                                track.width() * (position(target_ + 1.0) - position(target_ - 1.0)),
                                track.height());
        QColor bandColour = colours.ok;
        bandColour.setAlpha(45);
        painter.fillRect(targetBand, bandColour);

        if (row.value > -70.0) {
            const double x = track.left() + track.width() * position(row.value);
            const QColor colour = Theme::loudnessColour(row.value, target_);
            if (row.filled) {
                painter.fillRect(QRectF(track.left(), track.top(), x - track.left(),
                                        track.height()), colour);
            } else {
                painter.setPen(QPen(colour, 3));
                painter.drawLine(QPointF(x, track.top()), QPointF(x, track.bottom()));
            }
        }

        painter.setPen(colours.text);
        painter.setFont(QFont(font().family(), 9, QFont::DemiBold));
        painter.drawText(QRectF(track.right() + 6, y, 62, barHeight),
                         Qt::AlignRight | Qt::AlignVCenter,
                         row.value > -70.0 ? QString::number(row.value, 'f', 1) : QString("--"));

        y += barHeight + spacing;
    }

    // Target marker line across all three bars.
    const QRectF track(area.left() + 22, area.top(), area.width() - 90, y - area.top() - spacing);
    const double targetX = track.left() + track.width() * position(target_);
    painter.setPen(QPen(colours.accent, 1, Qt::DashLine));
    painter.drawLine(QPointF(targetX, area.top()), QPointF(targetX, y - spacing));

    // True peak and loudness range, with the ceiling flagged when exceeded.
    painter.setFont(QFont(font().family(), 9));
    const bool overCeiling = truePeak_ > ceiling_;
    painter.setPen(overCeiling ? colours.critical : colours.textDim);
    painter.drawText(QRectF(area.left(), y + 2, area.width(), 18), Qt::AlignLeft,
                     tr("True peak %1 dBTP  (ceiling %2)")
                         .arg(truePeak_ > -200.0 ? QString::number(truePeak_, 'f', 1) : "--")
                         .arg(ceiling_, 0, 'f', 1));
    painter.setPen(colours.textDim);
    painter.drawText(QRectF(area.left(), y + 2, area.width(), 18), Qt::AlignRight,
                     tr("LRA %1 LU").arg(range_, 0, 'f', 1));
}

// --------------------------------------------------------------- SpectrumView

SpectrumView::SpectrumView(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(90);
}

void SpectrumView::setBands(const std::vector<dsp::SpectrumBand>& bands) {
    bands_ = bands;
    update();
}

void SpectrumView::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    const auto& colours = Theme::colours();
    painter.fillRect(rect(), colours.meterBackground);

    const QRectF area = rect().adjusted(2, 2, -2, -14);
    if (bands_.empty()) {
        painter.setPen(colours.textDim);
        painter.drawText(rect(), Qt::AlignCenter, tr("no signal"));
        return;
    }

    painter.setPen(QPen(colours.border, 1, Qt::DotLine));
    QFont scaleFont = painter.font();
    scaleFont.setPointSizeF(7.0);
    painter.setFont(scaleFont);

    // Decade gridlines: the reference points an engineer looks for.
    for (double frequency : { 100.0, 1000.0, 10000.0 }) {
        const double low  = std::log10(std::max(20.0, bands_.front().centreHz));
        const double high = std::log10(bands_.back().centreHz);
        const double x = area.left() + area.width() * (std::log10(frequency) - low) / (high - low);
        if (x < area.left() || x > area.right()) continue;
        painter.setPen(QPen(colours.border, 1, Qt::DotLine));
        painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        painter.setPen(colours.textDim);
        painter.drawText(QRectF(x - 20, area.bottom() + 1, 40, 12), Qt::AlignCenter,
                         frequency >= 1000.0 ? QString("%1k").arg(frequency / 1000.0)
                                             : QString::number(int(frequency)));
    }

    const double barWidth = area.width() / static_cast<double>(bands_.size());
    for (std::size_t i = 0; i < bands_.size(); ++i) {
        const auto& band = bands_[i];
        const double level = std::clamp((band.levelDb - floorDb_) / (0.0 - floorDb_), 0.0, 1.0);
        const double peak  = std::clamp((band.peakDb - floorDb_) / (0.0 - floorDb_), 0.0, 1.0);

        const QRectF bar(area.left() + static_cast<double>(i) * barWidth,
                         area.bottom() - area.height() * level,
                         std::max(1.0, barWidth - 1.0), area.height() * level);
        painter.fillRect(bar, Theme::levelColour(band.levelDb));

        if (peak > 0.01) {
            const double y = area.bottom() - area.height() * peak;
            painter.setPen(QPen(colours.meterPeak, 1));
            painter.drawLine(QPointF(bar.left(), y), QPointF(bar.right(), y));
        }
    }
}

// ------------------------------------------------------------ CorrelationMeter

CorrelationMeter::CorrelationMeter(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(28);
    setToolTip(tr("Stereo correlation. Sustained negative values will partly "
                  "cancel when the programme is heard in mono."));
}

void CorrelationMeter::setCorrelation(double value) {
    correlation_ = std::clamp(value, -1.0, 1.0);
    // Ballistics: the raw figure is far too jumpy to read, so it is smoothed.
    displayed_ += (correlation_ - displayed_) * 0.25;
    update();
}

void CorrelationMeter::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const auto& colours = Theme::colours();

    const QRectF area = rect().adjusted(2, 2, -2, -2);
    const QRectF track(area.left(), area.center().y() - 6, area.width(), 12);
    painter.fillRect(track, colours.meterBackground);

    const double centre = track.center().x();
    const double x = centre + (track.width() / 2.0) * displayed_;

    QColor colour = colours.ok;
    if (displayed_ < 0.0)      colour = colours.critical;
    else if (displayed_ < 0.4) colour = colours.warning;

    if (x >= centre) painter.fillRect(QRectF(centre, track.top(), x - centre, track.height()), colour);
    else             painter.fillRect(QRectF(x, track.top(), centre - x, track.height()), colour);

    painter.setPen(QPen(colours.textDim, 1));
    painter.drawLine(QPointF(centre, track.top() - 2), QPointF(centre, track.bottom() + 2));

    QFont small = painter.font();
    small.setPointSizeF(7.5);
    painter.setFont(small);
    painter.setPen(colours.textDim);
    painter.drawText(QRectF(area.left(), area.top(), 20, area.height()),
                     Qt::AlignLeft | Qt::AlignVCenter, "-1");
    painter.drawText(QRectF(area.right() - 20, area.top(), 20, area.height()),
                     Qt::AlignRight | Qt::AlignVCenter, "+1");
    painter.setPen(colours.text);
    painter.drawText(area, Qt::AlignCenter, QString::number(displayed_, 'f', 2));
}

// ------------------------------------------------------------------ TimeDisplay

TimeDisplay::TimeDisplay(QWidget* parent) : QWidget(parent) {
    setMinimumSize(120, 120);
}

void TimeDisplay::setTimes(double positionSeconds, double durationSeconds,
                           double remainingSeconds) {
    position_  = positionSeconds;
    duration_  = durationSeconds;
    remaining_ = remainingSeconds;
    update();
}

void TimeDisplay::setOnAir(bool onAir) {
    onAir_ = onAir;
    update();
}

void TimeDisplay::setIntroOutro(double introSeconds, double outroSeconds) {
    intro_ = introSeconds;
    outro_ = outroSeconds;
    update();
}

void TimeDisplay::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const auto& colours = Theme::colours();

    const double size = std::min(width(), height()) - 8.0;
    const QRectF circle((width() - size) / 2.0, (height() - size) / 2.0, size, size);
    const double thickness = std::max(6.0, size * 0.08);
    const QRectF arc = circle.adjusted(thickness / 2, thickness / 2, -thickness / 2, -thickness / 2);

    painter.setPen(QPen(colours.meterBackground, thickness, Qt::SolidLine, Qt::FlatCap));
    painter.drawArc(arc, 0, 360 * 16);

    if (duration_ > 0.0) {
        // Intro and outro are drawn on the ring so the presenter can see the
        // talk-up window and the ramp without reading any numbers.
        if (intro_ > 0.0) {
            painter.setPen(QPen(colours.accent, thickness * 0.45, Qt::SolidLine, Qt::FlatCap));
            painter.drawArc(arc, 90 * 16,
                            -static_cast<int>(360 * 16 * (intro_ / duration_)));
        }
        if (outro_ > 0.0) {
            const double start = 1.0 - (outro_ / duration_);
            painter.setPen(QPen(colours.cued, thickness * 0.45, Qt::SolidLine, Qt::FlatCap));
            painter.drawArc(arc, static_cast<int>((90 - 360 * start) * 16),
                            -static_cast<int>(360 * 16 * (outro_ / duration_)));
        }

        const double progress = std::clamp(position_ / duration_, 0.0, 1.0);
        QColor progressColour = onAir_ ? colours.onAir : colours.textDim;
        // Last ten seconds turn the ring red regardless of state: that is the
        // cue to be ready, and it must not depend on reading a number.
        if (remaining_ <= 10.0 && remaining_ > 0.0) progressColour = colours.onAir;

        painter.setPen(QPen(progressColour, thickness, Qt::SolidLine, Qt::FlatCap));
        painter.drawArc(arc, 90 * 16, -static_cast<int>(360 * 16 * progress));
    }

    QFont large = painter.font();
    large.setPointSizeF(std::max(12.0, size * 0.19));
    large.setBold(true);
    painter.setFont(large);
    painter.setPen(remaining_ <= 10.0 && duration_ > 0.0 ? colours.onAir : colours.text);
    painter.drawText(circle.adjusted(0, -size * 0.06, 0, -size * 0.06), Qt::AlignCenter,
                     formatDuration(remaining_));

    QFont small = painter.font();
    small.setPointSizeF(std::max(7.0, size * 0.09));
    small.setBold(false);
    painter.setFont(small);
    painter.setPen(colours.textDim);
    painter.drawText(circle.adjusted(0, size * 0.20, 0, size * 0.20), Qt::AlignCenter,
                     tr("remaining"));
}

} // namespace cw::studio
