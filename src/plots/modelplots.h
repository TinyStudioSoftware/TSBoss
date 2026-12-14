#pragma once
#include "plotbase.h"
#include "cabingain.h"

// ─────────────────────────────────────────────────────────────────
//  The model plots. All state and interaction live in PlotBase;
//  each subclass only paints.
// ─────────────────────────────────────────────────────────────────

/// Log-frequency / dB SPL curves with cone/port decomposition and an
/// optional in-cabin correction (cabingain.h) valid below 80 Hz.
class ResponsePlot : public PlotBase
{
    Q_OBJECT
public:
    explicit ResponsePlot(QWidget *parent = nullptr);
    void setCabinEnv(const std::optional<cabingain::CabinEnv> &env);
protected:
    void paintEvent(QPaintEvent *) override;
private:
    std::optional<cabingain::CabinEnv> m_cabin;
    // Auto-range hysteresis: last applied bounds — the axis only moves when
    // data would clip, or retreats by more than 5 dB (mutable: updated from
    // paintEvent, which is const-ish state bookkeeping, not painting input).
    std::optional<double> m_autoYMin, m_autoYMax;
};

/// Group delay [ms] vs frequency.
class GroupDelayPlot : public PlotBase
{
    Q_OBJECT
public:
    explicit GroupDelayPlot(QWidget *parent = nullptr);
protected:
    void paintEvent(QPaintEvent *) override;
};

/// Voltage (left axis), current (inner right axis) and electrical input
/// impedance |Z| (outer right axis) for the applied power.
class VoltagePlot : public PlotBase
{
    Q_OBJECT
public:
    explicit VoltagePlot(QWidget *parent = nullptr);

    /// Which quantities to draw. Voltage, current and impedance share the plot
    /// on screen, where one model is highlighted; on paper several models at
    /// once turn that into a tangle (three curves each, on three axes), so the
    /// report draws the impedance alone, on the left axis. Voltage and current
    /// follow from it and the power: V = sqrt(P*Z), I = sqrt(P/Z).
    enum class Traces { All, Impedance };
    void setTraces(Traces t) { m_traces = t; update(); }
protected:
    void paintEvent(QPaintEvent *) override;
private:
    Traces m_traces = Traces::All;
};

/// Cone displacement [mm peak] vs frequency, with Xmax/Xlim reference lines.
class ExcursionPlot : public PlotBase
{
    Q_OBJECT
public:
    explicit ExcursionPlot(QWidget *parent = nullptr);
protected:
    void paintEvent(QPaintEvent *) override;
};

/// Peak port air velocity vs frequency, with chuffing-limit lines.
class PortVelocityPlot : public PlotBase
{
    Q_OBJECT
public:
    explicit PortVelocityPlot(QWidget *parent = nullptr);
protected:
    void paintEvent(QPaintEvent *) override;
};

/// SPL ceiling vs frequency: the loudest the system can play before
/// exceeding Xmax or the port chuffing limit. Needs driver Xmax.
class MaxSplPlot : public PlotBase
{
    Q_OBJECT
public:
    explicit MaxSplPlot(QWidget *parent = nullptr);
protected:
    void paintEvent(QPaintEvent *) override;
};

// ─────────────────────────────────────────────────────────────────
//  PlotRangeSettings – optional Y-axis overrides for each plot.
// ─────────────────────────────────────────────────────────────────
struct PlotRangeSettings {
    std::optional<double> splMin, splMax;
    std::optional<double> gdMin,  gdMax;
    std::optional<double> voltMin, voltMax;
    std::optional<double> excMin,  excMax;
};
