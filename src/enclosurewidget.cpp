#include "enclosurewidget.h"
#include "boxmodelio.h"
#include "plots/plotsupport.h"
#include "portphysics.h"
#include "bandpassphysics.h"
#include "bandpassalign.h"
#include "linephysics.h"
#include "effectivemodel.h"
#include "tscalculator.h"
#include "diagrams/enclosurediagram.h"
#include "noscrollspinbox.h"
#include "driverdetailwidget.h"
#include "cabingain.h"
#include "mounting.h"
#include "paramcheck.h"
#include "theme.h"
#include <QDialogButtonBox>
#include <QSettings>
#include "pdfreport.h"
#include <complex>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QComboBox>
#include <QAbstractSpinBox>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QListWidget>
#include <QScrollArea>
#include <QSplitter>
#include <QFrame>
#include <QLayoutItem>
#include <QPainter>
#include <QPainterPath>
#include <QFont>
#include <QColor>
#include <QInputDialog>
#include <QMessageBox>
#include <QShortcut>
#include <QDialog>
#include <QFileDialog>
#include <QColorDialog>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QPixmap>
#include <QEvent>
#include <QLineEdit>
#include <QTabWidget>
#include <QRegularExpression>
#include <QButtonGroup>
#include <QCheckBox>
#include <QRadioButton>
#include <QSpinBox>
#include <QSlider>
#include <QMouseEvent>
#include <cmath>

using namespace pp;

static constexpr double SPL_REF_DB = 112.02;


// Added-mass and mounting transforms live in effectivemodel.h so the PDF
// report simulates exactly the same driver as the on-screen plots.
using effmodel::withEffectiveMass;

// ─────────────────────────────────────────────────────────────────
//  Ported-box numerical simulation helpers
// ─────────────────────────────────────────────────────────────────

// Bandpass passband boundaries: find the SPL peak, then -3 dB points
// below and above.  Returns {f3Low, f3High, peakDb, ripple}.
// SPL is evaluated at power=0 (the linear small-signal limit) so f3/ripple
// describe the box tuning and stay independent of the applied-power slider.
struct BPMetrics { double f3Low, f3High, peakDb, ripple; };
static BPMetrics bandpassMetrics(const BoxModel &m)
{
    BPMetrics out{0,0,0,0};
    const bool bp6 = isBP6(m);
    if (bp6 ? !hasBP6Data(m) : !hasBP4Data(m)) return out;
    // Sweep log-spaced search to locate the peak
    const int N = 400;
    double peak = 0.0; double fPeak = 1.0;
    double minInBand = 1e30;
    for (int i = 0; i < N; ++i) {
        const double t = double(i) / (N - 1);
        const double f = std::pow(10.0, std::log10(1.0) + t * (std::log10(500.0) - std::log10(1.0)));
        const double s = bandpassSplRaw(m, f, 0.0);
        if (s > peak) { peak = s; fPeak = f; }
    }
    if (peak <= 0.0) return out;
    // Calibrate the raw volume-acceleration peak (ω·|Ua|, per 1 V) to a true
    // 1 W / 1 m half-space SPL, so the bandpass curve lands on the same dB scale
    // as the sealed/vented anchor (SPL_REF_DB + 10·log10 η).  The +10·log10(Zin)
    // term converts the 1 V amplitude to the 1 W reference; K is the standard
    // volume-acceleration→pressure constant 20·log10(ρ/(2π·20 µPa)) ≈ 79.6 dB.
    // (Verified against a vented box at 1 kHz: reproduces spl_ref to ~0.5 dB.)
    const double Zin = bandpassImpedance(m, fPeak, 0.0);
    const double K   = 20.0 * std::log10(RHO / (2.0 * PI * 20.0e-6));
    out.peakDb = 20.0 * std::log10(peak)
               + 10.0 * std::log10(std::max(Zin, 1e-9)) + K;
    const double target = peak * std::pow(10.0, -3.0/20.0);
    // Search f3Low: below fPeak, going up from 1 Hz
    {
        double lo = 1.0, hi = fPeak;
        if (bandpassSplRaw(m, lo, 0.0) >= target) { out.f3Low = lo; }
        else {
            for (int i = 0; i < 64; ++i) {
                const double mid = std::sqrt(lo*hi);
                (bandpassSplRaw(m, mid, 0.0) < target) ? lo = mid : hi = mid;
            }
            out.f3Low = std::sqrt(lo*hi);
        }
    }
    // Search f3High: above fPeak, up to 500 Hz
    {
        double lo = fPeak, hi = 500.0;
        if (bandpassSplRaw(m, hi, 0.0) >= target) { out.f3High = hi; }
        else {
            for (int i = 0; i < 64; ++i) {
                const double mid = std::sqrt(lo*hi);
                (bandpassSplRaw(m, mid, 0.0) >= target) ? lo = mid : hi = mid;
            }
            out.f3High = std::sqrt(lo*hi);
        }
    }
    // Ripple: scan within passband for max-min
    if (out.f3Low > 0 && out.f3High > out.f3Low) {
        double mn = 1e30, mx = 0.0;
        for (int i = 0; i < N; ++i) {
            const double t = double(i)/(N-1);
            const double f = std::pow(10.0, std::log10(out.f3Low) + t * (std::log10(out.f3High) - std::log10(out.f3Low)));
            const double s = bandpassSplRaw(m, f, 0.0);
            if (s > 0) { mn = std::min(mn, s); mx = std::max(mx, s); }
        }
        if (mn > 0 && mx > 0) out.ripple = 20.0 * std::log10(mx / mn);
    }
    (void)minInBand;
    return out;
}

// Numerically find system f₋₃ for a ported box
static double portedF3(const BoxModel &m, double power)
{
    if (!hasPortedData(m)) return 0.0;
    const double ref    = portedSplRaw(m, 1000.0, power);
    if (ref <= 0) return 0.0;
    const double target = ref * std::pow(10.0, -3.0/20.0);
    // Binary search: response < target below f3, ≥ target above
    double lo = 1.0, hi = 500.0;
    if (portedSplRaw(m, hi, power) < target) return 0.0; // degenerate
    for (int i = 0; i < 64; ++i) {
        const double mid = std::sqrt(lo * hi);
        (portedSplRaw(m, mid, power) < target) ? lo = mid : hi = mid;
    }
    return std::sqrt(lo * hi);
}

// ════════════════════════════════════════════════════════════════════
//  EnclosureWidget
// ════════════════════════════════════════════════════════════════════
static QLabel *mkFormLabel(const QString &t)
{
    auto *l = new QLabel(t);
    l->setObjectName("FormCaption");
    return l;
}

static QLabel *mkValue(const QString &init = QStringLiteral("–"))
{
    auto *l = new QLabel(init);
    l->setStyleSheet(themed(
        "color:%text%; font-family:'IBM Plex Mono',monospace;"
        "font-size:9.5pt;"));
    return l;
}

static QLabel *mkBigValue()
{
    auto *l = new QLabel("–");
    l->setTextFormat(Qt::RichText);
    l->setObjectName("ResultValue");
    return l;
}

static QDoubleSpinBox *mkParamSpin(double lo, double hi, int dec,
                                    double step, const QString &sfx)
{
    auto *s = new NoScrollSpinBox;
    s->setRange(lo, hi);
    s->setDecimals(dec);
    s->setSingleStep(step);
    s->setSuffix(sfx);
    s->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return s;
}

// Give every text input and dropdown under `root` the same height so the
// DRIVER / CHAMBERS / PORT forms line up. A fixed height also stops the inputs
// from stretching when the param panel is resized — the surrounding QScrollArea
// absorbs any overflow instead. Font is already unified by the global QSS.
static void unifyInputs(QWidget *root)
{
    if (!root) return;
    constexpr int kInputH = 26;
    for (auto *w : root->findChildren<QAbstractSpinBox *>()) w->setFixedHeight(kInputH);
    for (auto *w : root->findChildren<QComboBox *>())        w->setFixedHeight(kInputH);
}

static QDoubleSpinBox *mkWheelSpin(double lo, double hi, int dec,
                                    double step, const QString &sfx)
{
    auto *s = new WheelWhenFocusedSpinBox;
    s->setRange(lo, hi);
    s->setDecimals(dec);
    s->setSingleStep(step);
    s->setSuffix(sfx);
    s->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return s;
}

// Small muted word appended to a sealed Qtc when it sits clearly outside
// the usual 0.5–1.1 window — saves newcomers a trip to a textbook.
static QString qtcQualitySuffix(double qtc)
{
    const char *word = nullptr;
    if      (qtc > 0.0 && qtc < 0.5) word = "overdamped";
    else if (qtc > 1.1)              word = "underdamped";
    if (!word) return {};
    return QString("  <span style='font-size:8pt;color:%1;'>%2</span>")
           .arg(hex(Theme::instance().textMuted()), word);
}

static QPixmap colorSwatch(const QColor &c, int sz = 12)
{
    QPixmap px(sz, sz);
    px.fill(Qt::transparent);
    QPainter p(&px);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(1, 1, sz - 2, sz - 2);
    return px;
}

EnclosureWidget::EnclosureWidget(DriverDatabase *db, QWidget *parent)
    : QWidget(parent), m_db(db)
{
    buildUi();
    refreshDriverList();
    rebuildCabinCombo();   // restore persisted cabin-env selection
    // T/S spinboxes carry an inline stylesheet for the lock/unlock visual,
    // so a live theme switch must re-run that styling.
    connect(&Theme::instance(), &Theme::themeChanged, this, [this] {
        if (m_tsLocked) lockTsFields(); else unlockTsFields();
    });

    // Project save/load — active only while this page has focus
    auto *scSave = new QShortcut(QKeySequence::Save, this);     // Ctrl+S
    scSave->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scSave, &QShortcut::activated, this, &EnclosureWidget::onSaveProject);
    auto *scOpen = new QShortcut(QKeySequence::Open, this);     // Ctrl+O
    scOpen->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scOpen, &QShortcut::activated, this, &EnclosureWidget::onLoadProject);
}

void EnclosureWidget::applyPerDriverMode(bool on)
{
    // Setting the "Per Driver" radio also drives the paired "Total" radio
    // (mutual exclusion inside the QButtonGroup), so a single setChecked
    // per pair is enough to keep both halves of each tab in sync.
    for (auto *rb : {m_perDriverPower, m_perDriverPowerVolt, m_perDriverPowerExc, m_perDriverPowerPV}) {
        if (rb) { rb->blockSignals(true); rb->setChecked(on); rb->blockSignals(false); }
    }
    if (m_splPlot) m_splPlot->setPerDriverMode(on);
    if (m_vpPlot)  m_vpPlot ->setPerDriverMode(on);
    if (m_excPlot) m_excPlot->setPerDriverMode(on);
    if (m_pvPlot)  m_pvPlot ->setPerDriverMode(on);
}

QColor EnclosureWidget::nextColor() const
{
    // Pick the first palette color not already in use
    const int n = paletteSize();
    for (int i = 0; i < n; ++i) {
        const QColor c = paletteColor(i);
        bool used = false;
        for (const auto &m : m_models)
            if (m.color == c) { used = true; break; }
        if (!used) return c;
    }
    return paletteColor(m_models.size());
}

void EnclosureWidget::buildUi()
{
    // ── LEFT PANEL: model list + preset controls ─────────────────
    auto *leftPanel = new QWidget;
    leftPanel->setObjectName("encLeftPanel");
    leftPanel->setMinimumWidth(150);
    leftPanel->setMaximumWidth(400);
    auto *leftVb = new QVBoxLayout(leftPanel);
    leftVb->setContentsMargins(8, 10, 8, 8);
    leftVb->setSpacing(8);

    auto *leftTitle = new QLabel("MODELS");
    leftTitle->setStyleSheet(themed(
        "font-family:'IBM Plex Sans',sans-serif;"
        "font-size:8.5pt; font-weight:600; color:%accent%;"
        "letter-spacing:2px; padding:2px 0 6px 0;"
        "border-bottom:1px solid %border%;"));
    leftVb->addWidget(leftTitle);

    m_modelList = new QListWidget;
    // Inherit theme QSS — no override
    m_modelList->setDragDropMode(QAbstractItemView::InternalMove);
    m_modelList->setDefaultDropAction(Qt::MoveAction);
    m_modelList->setSelectionMode(QAbstractItemView::SingleSelection);
    // Long auto-names elide in place (full name in the tooltip) instead of
    // growing a horizontal scrollbar.
    m_modelList->setTextElideMode(Qt::ElideMiddle);
    m_modelList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_modelList->setWordWrap(false);
    leftVb->addWidget(m_modelList, 1);

    // Model buttons — compact secondary style
    {
        auto *hb = new QHBoxLayout;
        hb->setSpacing(4);
        auto mkBtn = [](const QString &text, bool primary) {
            auto *b = new QPushButton(text);
            const QString accent = primary ? "#D97706" : "#3A4150";
            const QString hover  = primary ? "#F59E0B" : "#D97706";
            b->setStyleSheet(themed(QString(
                "QPushButton{background:transparent;color:%text%;"
                "border:1px solid %1;border-radius:0px;"
                "padding:5px 10px;font-size:8pt;letter-spacing:0.5px;}"
                "QPushButton:hover{border-color:%2;color:%accentLt%;}"
                "QPushButton:pressed{background:%1;color:%page%;}"
            ).arg(accent, hover)));
            return b;
        };
        auto *btnAdd    = mkBtn("+ ADD",     true);
        auto *btnRemove = mkBtn("− REMOVE",  false);
        auto *btnDup    = mkBtn("DUPLICATE", false);
        auto *btnRename = mkBtn("RENAME",    false);
        hb->addWidget(btnAdd);
        hb->addWidget(btnRemove);
        auto *hb2 = new QHBoxLayout;
        hb2->setSpacing(4);
        hb2->addWidget(btnDup);
        hb2->addWidget(btnRename);
        leftVb->addLayout(hb);
        leftVb->addLayout(hb2);

        connect(btnAdd,    &QPushButton::clicked, this, &EnclosureWidget::onAddModel);
        connect(btnDup,    &QPushButton::clicked, this, &EnclosureWidget::onDuplicateModel);
        connect(btnRemove, &QPushButton::clicked, this, &EnclosureWidget::onRemoveModel);
        connect(btnRename, &QPushButton::clicked, this, &EnclosureWidget::onRenameModel);
    }

    // Separator
    auto *sep = new QFrame; sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(themed("color:%border%; background:%border%; max-height:1px;"));
    leftVb->addWidget(sep);

    // File save/load section
    {
        auto *fileLbl = new QLabel("FILES");
        fileLbl->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif;"
            "font-size:8.5pt; font-weight:600; color:%accent%;"
            "letter-spacing:2px; padding:2px 0 4px 0;"));
        leftVb->addWidget(fileLbl);

        auto mkBtn = [](const QString &text) {
            auto *b = new QPushButton(text);
            b->setStyleSheet(themed(
                "QPushButton{background:transparent;color:%text2%;"
                "border:1px solid %border%;border-radius:0px;"
                "padding:5px 10px;font-size:8pt;text-align:left;}"
                "QPushButton:hover{border-color:%accent%;color:%text%;}"
                "QPushButton:pressed{background:%input%;}"));
            return b;
        };
        auto *btnSaveModel   = mkBtn("Save Model  ·  .tsbox");
        auto *btnLoadModel   = mkBtn("Load Model  ·  .tsbox");
        auto *btnSaveProject = mkBtn("Save Project  ·  .tsproj");
        auto *btnLoadProject = mkBtn("Load Project  ·  .tsproj");
        leftVb->addWidget(btnSaveModel);
        leftVb->addWidget(btnLoadModel);

        auto *sep2 = new QFrame; sep2->setFrameShape(QFrame::HLine);
        sep2->setStyleSheet(themed("color:%border%; background:%border%; max-height:1px;"));
        leftVb->addWidget(sep2);

        leftVb->addWidget(btnSaveProject);
        leftVb->addWidget(btnLoadProject);

        m_btnExportPdf = mkBtn("Export PDF  ·  .pdf");
        m_btnExportPdf->setToolTip("Export the current project as a PDF report");
        leftVb->addWidget(m_btnExportPdf);

        connect(btnSaveModel,   &QPushButton::clicked, this, &EnclosureWidget::onSaveModel);
        connect(btnLoadModel,   &QPushButton::clicked, this, &EnclosureWidget::onLoadModel);
        connect(btnSaveProject, &QPushButton::clicked, this, &EnclosureWidget::onSaveProject);
        connect(btnLoadProject, &QPushButton::clicked, this, &EnclosureWidget::onLoadProject);
        connect(m_btnExportPdf,  &QPushButton::clicked, this, &EnclosureWidget::onExportPdf);
    }

    leftVb->addStretch();

    m_statusLbl = new QLabel;
    m_statusLbl->setWordWrap(true);
    m_statusLbl->setStyleSheet(themed(
        "color:%error%; font-family:'IBM Plex Mono',monospace; font-size:8pt;"));
    leftVb->addWidget(m_statusLbl);

    // Driver-parameter sanity warnings for the active model (paramcheck.h)
    m_paramWarnLbl = new QLabel;
    m_paramWarnLbl->setWordWrap(true);
    m_paramWarnLbl->setStyleSheet(themed(
        "color:%warn%; font-family:'IBM Plex Mono',monospace; font-size:8pt;"));
    m_paramWarnLbl->setVisible(false);
    leftVb->addWidget(m_paramWarnLbl);

    // ── RIGHT PANEL: plot tabs (top) + params (bottom) ──────────
    m_splPlot  = new ResponsePlot;
    m_gdPlot   = new GroupDelayPlot;
    m_vpPlot   = new VoltagePlot;
    m_excPlot  = new ExcursionPlot;
    m_pvPlot   = new PortVelocityPlot;
    m_maxPlot  = new MaxSplPlot;

    // Helper: make a power-spinbox row (shared across Voltage, Excursion, Port Velocity tabs)
    auto mkPowerSpin = [&]() -> QDoubleSpinBox * {
        auto *s = new NoScrollSpinBox;
        s->setRange(0.1, 10000.0);
        s->setDecimals(1);
        s->setSingleStep(1.0);
        s->setValue(100.0);
        s->setSuffix(" W");
        s->setFixedWidth(110);
        return s;
    };

    // Helper: build a "Per Driver" / "Total" radio pair, return the "Per Driver"
    // radio. The pair shares a QButtonGroup so they're mutually exclusive; the
    // returned pointer is the canonical "is per-driver mode on?" toggle source.
    auto mkPerDriverRadios = [this](QHBoxLayout *into) -> QRadioButton * {
        auto *perDrv = new QRadioButton("Per Driver");
        auto *total  = new QRadioButton("Total");
        perDrv->setChecked(true);
        auto *grp = new QButtonGroup(this);
        grp->addButton(perDrv, 1);
        grp->addButton(total,  0);
        const QString style = themed(
            "QRadioButton{color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            " font-size:8pt; padding-left:8px;}");
        perDrv->setStyleSheet(style);
        total ->setStyleSheet(style);
        into->addWidget(perDrv);
        into->addWidget(total);
        return perDrv;
    };

    // Voltage tab: power control + plot
    auto *voltTab = new QWidget;
    {
        auto *vb = new QVBoxLayout(voltTab);
        vb->setContentsMargins(6, 6, 6, 0);
        vb->setSpacing(4);
        auto *hb = new QHBoxLayout;
        auto *pwrLbl = new QLabel("APPLIED POWER");
        pwrLbl->setStyleSheet(themed(
            "color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            "font-weight:600; font-size:8.5pt; letter-spacing:1.5px;"
            "padding-right:8px;"));
        m_power = mkPowerSpin();
        hb->addWidget(pwrLbl); hb->addWidget(m_power);
        m_perDriverPowerVolt = mkPerDriverRadios(hb);
        hb->addStretch();
        vb->addLayout(hb);
        vb->addWidget(m_vpPlot, 1);
        connect(m_power, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            m_vpPlot->setPower(v);
            m_excPlot->setPower(v);
            m_pvPlot->setPower(v);
            m_splPlot->setPower(v);
            for (auto *s : {m_excPower, m_pvPower, m_splPower}) if (s) {
                s->blockSignals(true); s->setValue(v); s->blockSignals(false);
            }
        });
    }

    // Excursion tab: same power control + excursion plot
    auto *excTab = new QWidget;
    {
        auto *vb = new QVBoxLayout(excTab);
        vb->setContentsMargins(6, 6, 6, 0);
        vb->setSpacing(4);
        auto *hb = new QHBoxLayout;
        auto *pwrLbl = new QLabel("APPLIED POWER");
        pwrLbl->setStyleSheet(themed(
            "color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            "font-weight:600; font-size:8.5pt; letter-spacing:1.5px;"
            "padding-right:8px;"));
        m_excPower = mkPowerSpin();
        hb->addWidget(pwrLbl); hb->addWidget(m_excPower);
        m_perDriverPowerExc = mkPerDriverRadios(hb);
        hb->addStretch();
        vb->addLayout(hb);
        vb->addWidget(m_excPlot, 1);
        connect(m_excPower, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            m_excPlot->setPower(v);
            m_vpPlot->setPower(v);
            m_pvPlot->setPower(v);
            m_splPlot->setPower(v);
            for (auto *s : {m_power, m_pvPower, m_splPower}) if (s) {
                s->blockSignals(true); s->setValue(v); s->blockSignals(false);
            }
        });
    }

    // Port Velocity tab: same power control + port velocity plot
    auto *pvTab = new QWidget;
    {
        auto *vb = new QVBoxLayout(pvTab);
        vb->setContentsMargins(6, 6, 6, 0);
        vb->setSpacing(4);
        auto *hb = new QHBoxLayout;
        auto *pwrLbl = new QLabel("APPLIED POWER");
        pwrLbl->setStyleSheet(themed(
            "color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            "font-weight:600; font-size:8.5pt; letter-spacing:1.5px;"
            "padding-right:8px;"));
        m_pvPower = mkPowerSpin();
        hb->addWidget(pwrLbl); hb->addWidget(m_pvPower);
        m_perDriverPowerPV = mkPerDriverRadios(hb);
        hb->addStretch();
        vb->addLayout(hb);
        vb->addWidget(m_pvPlot, 1);
        connect(m_pvPower, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            m_pvPlot->setPower(v);
            m_vpPlot->setPower(v);
            m_excPlot->setPower(v);
            m_splPlot->setPower(v);
            for (auto *s : {m_power, m_excPower, m_splPower}) if (s) {
                s->blockSignals(true); s->setValue(v); s->blockSignals(false);
            }
        });
    }

    // SPL tab: power control + plot
    auto *splTab = new QWidget;
    {
        auto *vb = new QVBoxLayout(splTab);
        vb->setContentsMargins(6, 6, 6, 0);
        vb->setSpacing(4);
        auto *hb = new QHBoxLayout;
        auto *pwrLbl = new QLabel("APPLIED POWER");
        pwrLbl->setStyleSheet(themed(
            "color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            "font-weight:600; font-size:8.5pt; letter-spacing:1.5px;"
            "padding-right:8px;"));
        m_splPower = mkPowerSpin();
        hb->addWidget(pwrLbl); hb->addWidget(m_splPower);
        m_perDriverPower = mkPerDriverRadios(hb);
        hb->addStretch();

        // In-cabin environment selector (cabingain.h)
        auto *cabLbl = new QLabel("CABIN");
        cabLbl->setStyleSheet(themed(
            "color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            "font-weight:600; font-size:8.5pt; letter-spacing:1.5px;"
            "padding-right:6px;"));
        m_cabinCombo = new QComboBox;
        m_cabinCombo->setMinimumWidth(140);
        m_cabinCombo->setToolTip(
            "Apply a fitted in-cabin (vehicle) low-frequency gain model to the\n"
            "SPL curves. Environments are created from a nearfield + listening-\n"
            "position REW sweep pair via Manage… — valid below 80 Hz.");
        hb->addWidget(cabLbl);
        hb->addWidget(m_cabinCombo);
        connect(m_cabinCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &EnclosureWidget::onCabinComboChanged);

        vb->addLayout(hb);
        vb->addWidget(m_splPlot, 1);
        connect(m_splPower, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            m_splPlot->setPower(v);
            m_vpPlot->setPower(v);
            m_excPlot->setPower(v);
            m_pvPlot->setPower(v);
            for (auto *s : {m_power, m_excPower, m_pvPower}) if (s) {
                s->blockSignals(true); s->setValue(v); s->blockSignals(false);
            }
        });
    }

    // Push the spinboxes' initial 100 W reading into the plots —
    // their internal m_power defaults are inconsistent (1 W for
    // VoltagePlot/ExcursionPlot, 100 W for PortVelocityPlot), so
    // without this the curves don't match the displayed power
    // until the user nudges the spin.
    {
        const double w = m_power->value();  // all four spins agree; per-driver not active yet (no model loaded)
        m_vpPlot ->setPower(w);
        m_excPlot->setPower(w);
        m_pvPlot ->setPower(w);
        m_splPlot->setPower(w);
    }

    // All per-driver radios sync together and update plot mode. We listen on
    // the "Per Driver" half — when the user picks "Total", QButtonGroup
    // exclusivity flips this one off and the lambda fires with on=false.
    for (auto *rb : {m_perDriverPower, m_perDriverPowerVolt, m_perDriverPowerExc, m_perDriverPowerPV}) {
        connect(rb, &QRadioButton::toggled, this, [this](bool on) { applyPerDriverMode(on); });
    }

    // Set initial per-driver mode on plots (checkboxes default to checked)
    m_splPlot->setPerDriverMode(true);
    m_vpPlot ->setPerDriverMode(true);
    m_excPlot->setPerDriverMode(true);
    m_pvPlot ->setPerDriverMode(true);

    m_plotTabs = new QTabWidget;
    m_plotTabs->setObjectName("encPlotTabs");
    m_plotTabs->addTab(splTab,    "SPL");           // index 0
    m_plotTabs->addTab(m_gdPlot,  "GROUP DELAY");   // index 1
    m_plotTabs->addTab(voltTab,   "POWER / Z");     // index 2 (voltage + current + impedance)
    m_plotTabs->addTab(excTab,    "EXCURSION");     // index 3
    m_plotTabs->addTab(pvTab,     "PORT V");        // index 4
    m_plotTabs->addTab(m_maxPlot, "MAX SPL");       // index 5 (needs driver Xmax)
    m_plotTabs->setTabEnabled(4, false);              // enabled only for vented

    // Bottom parameter strip
    auto *paramPanel = new QWidget;
    paramPanel->setObjectName("encParamPanel");
    auto *paramMain  = new QHBoxLayout(paramPanel);
    paramMain->setContentsMargins(8, 6, 8, 6);
    paramMain->setSpacing(12);

    // Driver selection column
    {
        auto *col = new QVBoxLayout;
        col->setSpacing(4);
        auto *lbl = new QLabel("DRIVER");
        lbl->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_driverCombo = new QComboBox;
        m_driverCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_driverCombo->setMinimumWidth(180);
        auto *btnReset = new QPushButton("Reset");
        btnReset->setStyleSheet(themed(
            "QPushButton{background:transparent;color:%text2%;"
            "border:1px solid %border2%;border-radius:0px;"
            "padding:3px 10px;font-size:8pt;}"
            "QPushButton:hover{border-color:%accent%;color:%accentLt%;}"));

        m_btnViewDriver = new QPushButton("View Parameters…");
        m_btnViewDriver->setStyleSheet(themed(
            "QPushButton{background:%accent%;color:%page%;"
            "border:1px solid %accent%;border-radius:0px;"
            "padding:3px 10px;font-size:8pt;font-weight:600;}"
            "QPushButton:hover{background:%accentHov%;border-color:%accentHov%;}"
            "QPushButton:disabled{background:transparent;color:%disabled%;border-color:%border%;}"));
        m_btnViewDriver->setEnabled(false);

        // Number of drivers row
        auto *ndRow = new QHBoxLayout;
        ndRow->setSpacing(4);
        m_numDriversLbl = mkFormLabel("# Drivers:");
        ndRow->addWidget(m_numDriversLbl);
        m_numDrivers = new NoScrollIntSpinBox;
        m_numDrivers->setRange(1, 16);
        m_numDrivers->setValue(1);
        m_numDrivers->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        m_numDrivers->setFixedWidth(55);
        ndRow->addWidget(m_numDrivers);
        m_wiringGroup = new QButtonGroup(this);
        m_wiringBtnSeries   = new QRadioButton("Series");
        m_wiringBtnParallel = new QRadioButton("Parallel");
        m_wiringBtnSeparate = new QRadioButton("Separate");
        m_wiringBtnSeries->setChecked(true);
        m_wiringGroup->addButton(m_wiringBtnSeries,   0);
        m_wiringGroup->addButton(m_wiringBtnParallel, 1);
        m_wiringGroup->addButton(m_wiringBtnSeparate, 2);
        connect(m_wiringGroup, &QButtonGroup::idClicked,
                this, &EnclosureWidget::onParamChanged);
        const QString kWiringStyle =
            "color:#8A8579; font-family:'IBM Plex Mono',monospace; font-size:8pt; padding-left:4px;";
        for (auto *btn : {m_wiringBtnSeries, m_wiringBtnParallel, m_wiringBtnSeparate}) {
            btn->setStyleSheet(kWiringStyle);
            ndRow->addWidget(btn);
        }
        ndRow->addStretch();

        // Mounting row — Normal or Isobaric (compound pairs)
        auto *mtRow = new QHBoxLayout;
        mtRow->addWidget(mkFormLabel("Mounting:"));
        m_mounting = new QComboBox;
        m_mounting->addItem("Normal");
        m_mounting->addItem("Isobaric (pairs)");
        m_mounting->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        m_mounting->setToolTip(
            "Isobaric: two drivers acoustically locked by a coupling chamber\n"
            "act as one composite driver — same response in HALF the box\n"
            "volume, at −3 dB efficiency and double the power handling.");
        mtRow->addWidget(m_mounting);
        m_isoInfoLbl = new QLabel("pair: Vas·½ · −3 dB · 2×Pe");
        m_isoInfoLbl->setStyleSheet(themed(
            "color:%muted%; font-family:'IBM Plex Mono',monospace;"
            "font-size:8pt; padding-left:6px;"));
        m_isoInfoLbl->setVisible(false);
        mtRow->addWidget(m_isoInfoLbl);
        mtRow->addStretch();
        connect(m_mounting, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this](int idx) {
            const bool iso = (idx == 1);
            if (m_numDriversLbl) m_numDriversLbl->setText(iso ? "# Pairs:" : "# Drivers:");
            if (m_isoInfoLbl)    m_isoInfoLbl->setVisible(iso);
            onParamChanged();
        });

        m_vcTypeLbl = new QLabel("SVC");
        m_vcTypeLbl->setStyleSheet(themed(
            "color:%muted%; font-family:'IBM Plex Mono',monospace;"
            "font-size:8.5pt; letter-spacing:1px;"));

        // Added cone mass row (e.g. felt rings, mass-loading test)
        auto *amRow = new QHBoxLayout;
        amRow->setSpacing(4);
        auto *amLbl = mkFormLabel("Added mass:");
        amLbl->setToolTip(
            "Extra cone mass (e.g. felt ring, mass-loading test).\n"
            "Shifts fₛ, Qts, Qes, Qms; Vas / Cms / BL / Sd / Rₑ unchanged.");
        amRow->addWidget(amLbl);
        m_inAddedMass = mkParamSpin(0.0, 999.0, 2, 0.5, " g");
        m_inAddedMass->setFixedWidth(82);
        m_inAddedMass->setToolTip(amLbl->toolTip());
        amRow->addWidget(m_inAddedMass);
        amRow->addStretch();

        m_addedMassEffLbl = new QLabel;
        m_addedMassEffLbl->setStyleSheet(
            "color:#7DD3FC; font-family:'IBM Plex Mono',monospace; font-size:8pt;");
        m_addedMassEffLbl->setVisible(false);

        // Subsonic filter row (Butterworth high-pass before the amp)
        auto *hpfRow = new QHBoxLayout;
        hpfRow->setSpacing(4);
        auto *hpfLbl = mkFormLabel("Subsonic:");
        hpfLbl->setToolTip(
            "High-pass protection filter ahead of the amplifier.\n"
            "Reduces excursion and port velocity below the corner;\n"
            "SPL, excursion, group delay and power plots reflect it.\n"
            "(Max SPL is unaffected — the physical ceiling stays the same.)");
        hpfRow->addWidget(hpfLbl);
        m_hpfOrder = new QComboBox;
        m_hpfOrder->addItems({"Off", "12 dB/oct", "24 dB/oct"});
        m_hpfOrder->setToolTip(hpfLbl->toolTip());
        hpfRow->addWidget(m_hpfOrder);
        m_hpfFreq = mkParamSpin(5.0, 120.0, 1, 1.0, " Hz");
        m_hpfFreq->setValue(20.0);
        m_hpfFreq->setFixedWidth(82);
        m_hpfFreq->setEnabled(false);
        m_hpfFreq->setToolTip("Filter corner (−3 dB) frequency");
        hpfRow->addWidget(m_hpfFreq);
        hpfRow->addStretch();

        // Alignment buttons (visible based on enclosure type)
        auto mkAlignBtn = [](const QString &t) {
            auto *b = new QPushButton(t);
            b->setFixedHeight(22);
            b->setStyleSheet(themed(
                "QPushButton{background:transparent;color:#C4B5FD;"
                "border:1px solid %grid%;border-radius:0px;"
                "font-family:'IBM Plex Sans',sans-serif;font-size:8pt;"
                "letter-spacing:0.5px;padding:0 8px;}"
                "QPushButton:hover{border-color:#C4B5FD;color:%text%;"
                "background:rgba(196,181,253,0.08);}"
                "QPushButton:pressed{background:#C4B5FD;color:%page%;}"));
            return b;
        };
        m_btnBessel = mkAlignBtn("Bessel");
        m_btnB2     = mkAlignBtn("Butterworth");
        m_btnB4     = mkAlignBtn("B4 vented");
        m_btnBP4    = mkAlignBtn("BP4 flat");
        m_btnBP6    = mkAlignBtn("BP6 flat");
        m_btnB4->setVisible(false);
        m_btnBP4->setVisible(false);
        m_btnBP6->setVisible(false);
        connect(m_btnBessel, &QPushButton::clicked, this, &EnclosureWidget::onAlignBessel);
        connect(m_btnB2,     &QPushButton::clicked, this, &EnclosureWidget::onAlignB2);
        connect(m_btnB4,     &QPushButton::clicked, this, &EnclosureWidget::onAlignB4);
        connect(m_btnBP4,    &QPushButton::clicked, this, &EnclosureWidget::onAlignBP4Flat);
        connect(m_btnBP6,    &QPushButton::clicked, this, &EnclosureWidget::onAlignBP6Flat);

        // Recommended sealed enclosure label (visible when sealed type selected)
        m_lblOptSealed = new QLabel;
        m_lblOptSealed->setStyleSheet(themed(
            "color:%accentLt%; font-family:'IBM Plex Mono',monospace; font-size:8pt;"));
        m_lblOptSealed->setWordWrap(true);
        m_lblOptSealed->setVisible(false);

        col->addWidget(lbl);
        col->addWidget(m_driverCombo);
        col->addWidget(btnReset);
        col->addWidget(m_btnViewDriver);
        col->addLayout(ndRow);
        col->addLayout(mtRow);
        col->addWidget(m_vcTypeLbl);
        col->addLayout(amRow);
        col->addWidget(m_addedMassEffLbl);
        col->addLayout(hpfRow);
        // Hint sits above the alignment buttons it relates to, so it is not
        // the first thing to scroll out of view in a short window.
        col->addWidget(m_lblOptSealed);
        col->addWidget(m_btnBessel);
        col->addWidget(m_btnB2);
        col->addWidget(m_btnB4);
        col->addWidget(m_btnBP4);
        col->addWidget(m_btnBP6);
        col->addStretch();
        paramMain->addLayout(col);

        connect(m_driverCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &EnclosureWidget::onDriverChanged);
        connect(btnReset, &QPushButton::clicked,
                this, &EnclosureWidget::onResetToDriver);
        connect(m_btnViewDriver, &QPushButton::clicked,
                this, &EnclosureWidget::onViewDriverParams);
        connect(m_numDrivers, QOverload<int>::of(&QSpinBox::valueChanged),
                this, [this](int){ onParamChanged(); });
        connect(m_inAddedMass, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, &EnclosureWidget::onParamChanged);
        connect(m_hpfOrder, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this](int idx) {
            if (m_hpfFreq) m_hpfFreq->setEnabled(idx > 0);
            onParamChanged();
        });
        connect(m_hpfFreq, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, &EnclosureWidget::onParamChanged);
    }

    // Editable params column
    {
        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignRight);
        form->setSpacing(3);
        form->setContentsMargins(0,0,0,0);

        auto addSpin = [&](const QString &lbl, QDoubleSpinBox *&out,
                           double lo, double hi, int dec, double step,
                           const QString &sfx) {
            out = mkParamSpin(lo, hi, dec, step, sfx);
            form->addRow(mkFormLabel(lbl), out);
        };

        addSpin("fₛ:",  m_inFs,  1.0,  2000.0, 2, 0.1,  " Hz");
        addSpin("Vas:", m_inVas, 0.01, 99999.0, 2, 0.1,  " L");
        addSpin("Qts:", m_inQts, 0.01, 50.0,    3, 0.01, "");
        addSpin("Qes:", m_inQes, 0.01, 50.0,    3, 0.01, "");

        paramMain->addLayout(form);

        for (auto *spin : {m_inFs, m_inVas, m_inQts, m_inQes})
            connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, &EnclosureWidget::onParamChanged);

        // Install event filter for double-click unlock on T/S params
        for (auto *s : {m_inFs, m_inVas, m_inQts, m_inQes})
            if (auto *le = s->findChild<QLineEdit*>())
                le->installEventFilter(this);
    }

    // Secondary driver params column (locked spinboxes)
    {
        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignRight);
        form->setSpacing(3);
        form->setContentsMargins(0,0,0,0);

        struct SecParam { const char *lbl; QDoubleSpinBox *&out;
                         double lo, hi; int dec; double step; const char *sfx; };
        SecParam sec[] = {
            {"Qms:", m_dpQms, 0.01, 500.0,  3, 0.1,  ""},
            {"Rₑ:",  m_dpRe,  0.01, 100.0,  2, 0.1,  " Ω"},
            {"mms:", m_dpMms, 0.01, 999.0,  2, 0.1,  " g"},
            {"BL:",  m_dpBL,  0.01, 200.0,  2, 0.1,  " Tm"},
            {"Sᵈ:",  m_dpSd,  0.1,  9999.0, 1, 1.0,  " cm²"},
        };
        for (auto &p : sec) {
            p.out = mkParamSpin(p.lo, p.hi, p.dec, p.step, p.sfx);
            auto *l = mkFormLabel(p.lbl);  // FormCaption objectName carries QSS
            p.out->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            form->addRow(l, p.out);
            if (auto *le = p.out->findChild<QLineEdit*>())
                le->installEventFilter(this);
            connect(p.out, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, &EnclosureWidget::onParamChanged);
        }
        paramMain->addLayout(form);

        // All driver param spinboxes are now constructed — lock them
        lockTsFields();
    }

    paramMain->addStretch();

    // ── CHAMBERS TAB ──────────────────────────────────────────────────
    auto *chambersPanel = new QWidget;
    chambersPanel->setObjectName("encChambersPanel");
    auto *chambersMain = new QHBoxLayout(chambersPanel);
    chambersMain->setContentsMargins(8, 6, 8, 6);
    chambersMain->setSpacing(12);

    // Type + volumes column
    {
        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignRight);
        form->setSpacing(3);
        form->setContentsMargins(0,0,0,0);

        // Enclosure type selector
        m_encType = new QComboBox;
        m_encType->addItems({"Sealed", "Vented (Ported)",
                             "Bandpass 4th-order", "Bandpass 6th-order",
                             "Infinite Baffle", "Transmission Line"});
        form->addRow(mkFormLabel("Type:"), m_encType);

        // Create all chamber widgets first, then add rows in desired order.

        // Rear / sealed volume
        m_volLabel = new QLabel("BOX VOL");
        m_volLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_volume = mkWheelSpin(1.0, 10000.0, 2, 1.0, " L");
        m_volume->setValue(40.0);

        // Rear port tuning (BP6 only — rear chamber is ported in 6th-order)
        m_fbRearBpLabel = new QLabel("REAR fb");
        m_fbRearBpLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_inFbRearBp = mkWheelSpin(1.0, 1000.0, 1, 0.5, " Hz");
        m_inFbRearBp->setValue(35.0);

        m_qlRearBpLabel = new QLabel("REAR QL");
        m_qlRearBpLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_inQLRearBp = mkWheelSpin(1.0, 30.0, 2, 0.5, "");
        m_inQLRearBp->setValue(7.0);

        // Bandpass front-chamber rows
        m_volFrontLabel = new QLabel("FRONT VOL");
        m_volFrontLabel->setStyleSheet(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:#7DD3FC; letter-spacing:1.5px;");
        m_volumeFront = mkWheelSpin(1.0, 10000.0, 2, 1.0, " L");
        m_volumeFront->setValue(40.0);

        m_fbFrontLabel = new QLabel("FRONT fb");
        m_fbFrontLabel->setStyleSheet(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:#7DD3FC; letter-spacing:1.5px;");
        m_inFbFront = mkWheelSpin(1.0, 1000.0, 1, 0.5, " Hz");
        m_inFbFront->setValue(60.0);

        m_qlFrontLabel = new QLabel("FRONT QL");
        m_qlFrontLabel->setStyleSheet(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:#7DD3FC; letter-spacing:1.5px;");
        m_inQLFront = mkWheelSpin(1.0, 30.0, 2, 0.5, "");
        m_inQLFront->setValue(7.0);

        // Inside dimensions (optional). They replace the assumed shape in the
        // enclosure drawing and its fit checks; the acoustics keep using the
        // volume. 0 shows as "auto": that one is worked out from the volume.
        m_boxDimsLabel = new QLabel("INSIDE");
        m_boxDimsLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_boxDimsRow = new QWidget;
        {
            const QString tip =
                "Inside width, height and depth of the box, in mm (optional).\n"
                "Leave any of them on \"auto\" and it is worked out from the volume.\n"
                "They shape the drawing and its fit checks only: the simulation\n"
                "always uses the volume. Bandpass: the whole box, both chambers.";
            m_boxDimsLabel->setToolTip(tip);
            auto *h = new QHBoxLayout(m_boxDimsRow);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(3);
            auto mkDim = [&](const QString &axis) {
                auto *s = mkWheelSpin(0.0, 5000.0, 0, 5.0, QString());
                s->setPrefix(axis + " ");
                s->setSpecialValueText(axis + " auto");          // 0 = not entered
                s->setButtonSymbols(QAbstractSpinBox::NoButtons);
                s->setAlignment(Qt::AlignCenter);
                s->setFixedWidth(62);
                s->setToolTip(tip);
                h->addWidget(s);
                return s;
            };
            m_boxW = mkDim("W");
            m_boxH = mkDim("H");
            m_boxD = mkDim("D");
            auto *unit = new QLabel("mm");
            unit->setObjectName("ResultUnit");
            h->addWidget(unit);
            h->addStretch();
        }

        // Vented fb/QL (mirrors Port tab, visible only for vented)
        m_chambersFbLabel = new QLabel("fb");
        m_chambersFbLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_chambersFb = mkWheelSpin(1.0, 500.0, 1, 1.0, " Hz");
        m_chambersFb->setValue(35.0);

        m_chambersQLLabel = new QLabel("QL");
        m_chambersQLLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_chambersQL = mkWheelSpin(0.5, 50.0, 1, 0.1, "");
        m_chambersQL->setValue(7.0);

        // Transmission line: duct length / internal diameter / far-end toggle
        m_lineLenLabel = new QLabel("LINE LEN");
        m_lineLenLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        // Display in metres (a duct is a metres-scale thing); model stores cm.
        m_lineLength = mkWheelSpin(0.10, 10.00, 2, 0.05, " m");
        m_lineLength->setValue(1.20);

        m_lineShapeLbl = new QLabel("SHAPE");
        m_lineShapeLbl->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineShape = new QComboBox;
        m_lineShape->addItems({"Round", "Rectangular"});
        m_lineShape->setSizeAdjustPolicy(QComboBox::AdjustToContents);

        m_lineDiaLabel = new QLabel("LINE Ø");
        m_lineDiaLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineDiameter = mkWheelSpin(20.0, 600.0, 1, 5.0, " mm");
        m_lineDiameter->setValue(100.0);

        m_lineWLabel = new QLabel("LINE W");
        m_lineWLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineW = mkWheelSpin(20.0, 1000.0, 0, 10.0, " mm");
        m_lineW->setValue(200.0);

        m_lineHLabel = new QLabel("LINE H");
        m_lineHLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineH = mkWheelSpin(20.0, 1000.0, 0, 10.0, " mm");
        m_lineH->setValue(100.0);

        m_lineMouthLabel = new QLabel("MOUTH Ø");
        m_lineMouthLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineMouth = mkWheelSpin(0.0, 600.0, 0, 5.0, " mm");
        m_lineMouth->setValue(0.0);
        m_lineMouth->setSpecialValueText("= line Ø");
        m_lineMouth->setToolTip(
            "Exit (mouth) diameter — the duct tapers conically from the line bore\n"
            "to this at the open end. \"= line Ø\" keeps it straight; smaller tunes\n"
            "the pipe lower, larger tunes it higher.");

        m_lineMouthWLabel = new QLabel("MOUTH W");
        m_lineMouthWLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineMouthW = mkWheelSpin(0.0, 1000.0, 0, 10.0, " mm");
        m_lineMouthW->setValue(0.0);
        m_lineMouthW->setSpecialValueText("= line");
        m_lineMouthW->setToolTip(
            "Mouth width — with MOUTH H it sets the exit opening the duct tapers\n"
            "to. Leave either at \"= line\" for a straight duct.");

        m_lineMouthHLabel = new QLabel("MOUTH H");
        m_lineMouthHLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineMouthH = mkWheelSpin(0.0, 1000.0, 0, 10.0, " mm");
        m_lineMouthH->setValue(0.0);
        m_lineMouthH->setSpecialValueText("= line");
        m_lineMouthH->setToolTip(m_lineMouthW->toolTip());

        m_lineStuffLabel = new QLabel("STUFFING");
        m_lineStuffLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineStuffing = mkWheelSpin(0.0, 30.0, 1, 1.0, " kg/m³");
        m_lineStuffing->setValue(0.0);
        m_lineStuffing->setSpecialValueText("none");
        m_lineStuffing->setToolTip(
            "Damping-fill density (polyester wool). Damps the comb modes above\n"
            "f¼ and smooths the response; typical 8–16 kg/m³, heavy 20–24.");

        m_lineOffsetLabel = new QLabel("DRIVER POS");
        m_lineOffsetLabel->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineOffset = mkWheelSpin(0.0, 45.0, 2, 0.5, " %");
        m_lineOffset->setValue(0.0);
        m_lineOffset->setSpecialValueText("at end");
        m_lineOffsetInfo = new QLabel;
        m_lineOffsetInfo->setStyleSheet(themed(
            "font-family:'IBM Plex Mono',monospace; font-size:8pt; color:%muted%;"));

        m_lineOff2Label = new QLabel("DRV 2 POS");
        m_lineOff2Label->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:600;"
            "font-size:8.5pt; color:%accent%; letter-spacing:1.5px;"));
        m_lineOffset2 = mkWheelSpin(0.0, 45.0, 2, 0.5, " %");
        m_lineOffset2->setValue(0.0);
        m_lineOffset2->setSpecialValueText("at end");
        m_lineOffset2->setToolTip(
            "Second driver's position, measured from ITS end of the line\n"
            "(% of length). \"at end\" = mounted at the end cap.");

        // Far-end mode for isobaric TL: radio trio replaces the checkbox.
        m_lineEndOpen   = new QRadioButton("Open end");
        m_lineEndClosed = new QRadioButton("Closed end");
        m_lineEndDual   = new QRadioButton("Drivers at each end");
        const QString endStyle = themed(
            "QRadioButton{color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            " font-size:8pt; padding-left:2px;}");
        for (auto *rb : {m_lineEndOpen, m_lineEndClosed, m_lineEndDual})
            rb->setStyleSheet(endStyle);
        m_lineEndDual->setToolTip(
            "Isobaric experiment: one driver at EACH end of a closed duct, rears\n"
            "coupled through the line, both fronts radiating. Uses DRIVER POS and\n"
            "DRV 2 POS (each measured from its own end). Pair wiring follows the\n"
            "Series/Parallel setting.");
        m_lineEndOpen->setChecked(true);
        auto *endGrp = new QButtonGroup(this);
        endGrp->addButton(m_lineEndOpen,   0);
        endGrp->addButton(m_lineEndClosed, 1);
        endGrp->addButton(m_lineEndDual,   2);
        m_lineEndRow = new QWidget;
        {
            auto *v = new QVBoxLayout(m_lineEndRow);
            v->setContentsMargins(0, 2, 0, 2);
            v->setSpacing(2);
            v->addWidget(m_lineEndOpen);
            v->addWidget(m_lineEndClosed);
            v->addWidget(m_lineEndDual);
        }
        connect(endGrp, &QButtonGroup::idClicked,
                this, [this](int) { refreshLineShapeRows(); onParamChanged(); });

        m_lineFlipChk = new QCheckBox("Reverse driver 2 polarity");
        m_lineFlipChk->setStyleSheet(themed(
            "QCheckBox{color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            " font-size:8pt; padding-left:8px;}"));
        m_lineFlipChk->setToolTip(
            "Push-pull experiment: driver 2 wired in reverse. A symmetric pair\n"
            "cancels its room output completely and pumps air through the line\n"
            "(exciting the odd column modes the in-phase pair silences); offset\n"
            "the drivers to make it radiate again.");
        connect(m_lineFlipChk, &QCheckBox::toggled,
                this, &EnclosureWidget::onParamChanged);
        m_lineOffset->setToolTip(
            "Driver position along the line, measured from the closed end\n"
            "(% of length). \"at end\" = classic pipe. Offsetting adds a closed\n"
            "stub behind the driver that nulls pipe modes — ~33 % cancels the\n"
            "3rd harmonic (the Voigt trick), smoothing the comb without stuffing.");

        m_lineClosedChk = new QCheckBox("Closed far end");
        m_lineClosedChk->setStyleSheet(themed(
            "QCheckBox{color:%accent%; font-family:'IBM Plex Sans',sans-serif;"
            " font-size:8pt; padding-left:8px;}"));
        m_lineClosedChk->setToolTip(
            "Rigid cap on the far end: behaves as a sealed box of the duct volume\n"
            "plus the duct's standing-wave modes. Unchecked = open pipe\n"
            "(quarter-wave line, rear wave exits the far end).");

        // Layout order: rear vol → vented fb/QL → rear fb/QL (BP6) → front vol → front fb/QL → line
        form->addRow(m_volLabel,         m_volume);
        form->addRow(m_chambersFbLabel,  m_chambersFb);
        form->addRow(m_chambersQLLabel,  m_chambersQL);
        form->addRow(m_fbRearBpLabel, m_inFbRearBp);
        form->addRow(m_qlRearBpLabel, m_inQLRearBp);
        form->addRow(m_volFrontLabel, m_volumeFront);
        form->addRow(m_fbFrontLabel,  m_inFbFront);
        form->addRow(m_qlFrontLabel,  m_inQLFront);
        form->addRow(m_boxDimsLabel,  m_boxDimsRow);
        form->addRow(m_lineLenLabel,   m_lineLength);
        form->addRow(m_lineShapeLbl,   m_lineShape);
        form->addRow(m_lineDiaLabel,   m_lineDiameter);
        form->addRow(m_lineWLabel,     m_lineW);
        form->addRow(m_lineHLabel,     m_lineH);
        form->addRow(m_lineMouthLabel,  m_lineMouth);
        form->addRow(m_lineMouthWLabel, m_lineMouthW);
        form->addRow(m_lineMouthHLabel, m_lineMouthH);
        form->addRow(m_lineStuffLabel,  m_lineStuffing);
        form->addRow(m_lineOffsetLabel, m_lineOffset);
        form->addRow(m_lineOff2Label,   m_lineOffset2);
        form->addRow(m_lineOffsetInfo);
        form->addRow(m_lineClosedChk);
        form->addRow(m_lineEndRow);
        form->addRow(m_lineFlipChk);

        for (QWidget *w : {static_cast<QWidget*>(m_volFrontLabel),
                           static_cast<QWidget*>(m_volumeFront),
                           static_cast<QWidget*>(m_fbFrontLabel),
                           static_cast<QWidget*>(m_inFbFront),
                           static_cast<QWidget*>(m_qlFrontLabel),
                           static_cast<QWidget*>(m_inQLFront),
                           static_cast<QWidget*>(m_fbRearBpLabel),
                           static_cast<QWidget*>(m_inFbRearBp),
                           static_cast<QWidget*>(m_qlRearBpLabel),
                           static_cast<QWidget*>(m_inQLRearBp),
                           static_cast<QWidget*>(m_lineLenLabel),
                           static_cast<QWidget*>(m_lineLength),
                           static_cast<QWidget*>(m_lineShapeLbl),
                           static_cast<QWidget*>(m_lineShape),
                           static_cast<QWidget*>(m_lineDiaLabel),
                           static_cast<QWidget*>(m_lineDiameter),
                           static_cast<QWidget*>(m_lineWLabel),
                           static_cast<QWidget*>(m_lineW),
                           static_cast<QWidget*>(m_lineHLabel),
                           static_cast<QWidget*>(m_lineH),
                           static_cast<QWidget*>(m_lineMouthLabel),
                           static_cast<QWidget*>(m_lineMouth),
                           static_cast<QWidget*>(m_lineMouthWLabel),
                           static_cast<QWidget*>(m_lineMouthW),
                           static_cast<QWidget*>(m_lineMouthHLabel),
                           static_cast<QWidget*>(m_lineMouthH),
                           static_cast<QWidget*>(m_lineStuffLabel),
                           static_cast<QWidget*>(m_lineStuffing),
                           static_cast<QWidget*>(m_lineOffsetLabel),
                           static_cast<QWidget*>(m_lineOffset),
                           static_cast<QWidget*>(m_lineOff2Label),
                           static_cast<QWidget*>(m_lineOffset2),
                           static_cast<QWidget*>(m_lineOffsetInfo),
                           static_cast<QWidget*>(m_lineClosedChk),
                           static_cast<QWidget*>(m_lineEndRow),
                           static_cast<QWidget*>(m_lineFlipChk)})
            w->setVisible(false);

        // IB ∞ glyph
        m_ibInfinityLbl = new QLabel(QString::fromUtf8("∞"));
        m_ibInfinityLbl->setAlignment(Qt::AlignCenter);
        m_ibInfinityLbl->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:300;"
            "font-size:64pt; color:%accent%; padding:4px 0 4px 0;"));
        m_ibInfinityLbl->setToolTip("");
        m_ibInfinityLbl->setVisible(false);
        form->addRow(m_ibInfinityLbl);

        chambersMain->addLayout(form);

        for (auto *spin : {m_volume, m_volumeFront, m_inFbFront, m_inQLFront,
                           m_inFbRearBp, m_inQLRearBp, m_lineLength, m_lineDiameter,
                           m_lineW, m_lineH, m_lineMouth, m_lineMouthW, m_lineMouthH,
                           m_lineStuffing, m_lineOffset, m_lineOffset2,
                           m_boxW, m_boxH, m_boxD})
            connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, &EnclosureWidget::onParamChanged);
        connect(m_lineClosedChk, &QCheckBox::toggled,
                this, &EnclosureWidget::onParamChanged);
        connect(m_lineShape, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this] { refreshLineShapeRows(); onParamChanged(); });
        for (auto *sp : {m_lineLength, m_lineOffset, m_lineOffset2})
            connect(sp, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, &EnclosureWidget::refreshLineShapeRows);

        // Vented fb/QL in Chambers tab: sync to Port tab m_inFb/m_inQL (authoritative)
        connect(m_chambersFb, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_inFb) { m_inFb->blockSignals(true); m_inFb->setValue(v); m_inFb->blockSignals(false); }
            onParamChanged();
        });
        connect(m_chambersQL, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_inQL) { m_inQL->blockSignals(true); m_inQL->setValue(v); m_inQL->blockSignals(false); }
            onParamChanged();
        });

        // m_inFbFront / m_inFbRearBp → keep Port tab m_inFb in sync for BP modes
        connect(m_inFbFront, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_activeIdx >= 0 && m_activeIdx < m_models.size() && isBP4(m_models[m_activeIdx]))
                if (m_inFb) { m_inFb->blockSignals(true); m_inFb->setValue(v); m_inFb->blockSignals(false); }
            if (m_inFbFrontPort) { m_inFbFrontPort->blockSignals(true); m_inFbFrontPort->setValue(v); m_inFbFrontPort->blockSignals(false); }
        });
        connect(m_inQLFront, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_activeIdx >= 0 && m_activeIdx < m_models.size() && isBP4(m_models[m_activeIdx]))
                if (m_inQL) { m_inQL->blockSignals(true); m_inQL->setValue(v); m_inQL->blockSignals(false); }
            if (m_inQLFrontPort) { m_inQLFrontPort->blockSignals(true); m_inQLFrontPort->setValue(v); m_inQLFrontPort->blockSignals(false); }
        });
        connect(m_inFbRearBp, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_inFb) { m_inFb->blockSignals(true); m_inFb->setValue(v); m_inFb->blockSignals(false); }
        });
        connect(m_inQLRearBp, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_inQL) { m_inQL->blockSignals(true); m_inQL->setValue(v); m_inQL->blockSignals(false); }
        });

        // Hide new Chambers vented controls initially (revealed by onEncTypeChanged for vented)
        for (QWidget *w : {static_cast<QWidget*>(m_chambersFbLabel),
                           static_cast<QWidget*>(m_chambersFb),
                           static_cast<QWidget*>(m_chambersQLLabel),
                           static_cast<QWidget*>(m_chambersQL)})
            w->setVisible(false);

        connect(m_encType, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &EnclosureWidget::onEncTypeChanged);
    }

    // Results column (moved here from Driver tab)
    {
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(4);
        grid->setContentsMargins(2,4,2,4);

        auto mkResultLbl = [&](const QString &lbl) {
            auto *l = new QLabel(lbl);
            l->setObjectName("ResultLabel");
            return l;
        };
        auto addResRow = [&](int r, const QString &lbl, QLabel *&out,
                             const QString &unit, QLabel *&lblOut,
                             const QString &tip = QString(),
                             QLabel **unitOut = nullptr) {
            lblOut = mkResultLbl(lbl);
            out = mkBigValue();
            auto *u = new QLabel(unit);
            u->setObjectName("ResultUnit");
            if (!tip.isEmpty()) { lblOut->setToolTip(tip); out->setToolTip(tip); }
            grid->addWidget(lblOut, r, 0);
            grid->addWidget(out,    r, 1);
            grid->addWidget(u,      r, 2);
            if (unitOut) *unitOut = u;
        };
        QLabel *dummy = nullptr;
        addResRow(0, "α:",    m_resAlpha, "",    m_resLblAlpha,
                  "Compliance ratio α = Vas / Vb — air-spring stiffness relative "
                  "to the driver suspension.", &m_resAlphaUnit);
        addResRow(1, "Fc:",   m_resFc,    "Hz",  m_resLblFc,
                  "System resonance: Fc (sealed), fb (vented tuning) or fb_f "
                  "(bandpass front chamber).");
        addResRow(2, "Qtc:",  m_resQtc,   "",    m_resLblQtc,
                  "Total system Q at Fc. 0.707 = maximally flat (B2); "
                  "below ≈0.5 overdamped, above ≈1.1 underdamped/peaky. "
                  "For bandpass this row shows passband ripple instead.");
        addResRow(3, "f₋₃:", m_resF3,    "Hz",  dummy,
                  "Low-frequency −3 dB corner of the modelled response.");
        addResRow(4, "η₀:",  m_resEta,   "%",   dummy,
                  "Reference efficiency — acoustic output per electrical watt.");
        addResRow(5, "SPL:",  m_resSpl,   "dB",  dummy,
                  "Reference sensitivity at 1 W / 1 m implied by η₀.");
        // Transmission-line geometry readouts (rows shown only for TL)
        addResRow(6, "Ø_eq:",  m_resEq,    "mm", m_resLblEq,
                  "Equal-area equivalent diameter of the line bore — a "
                  "rectangular W×H duct behaves as this round bore.", &m_resEqUnit);
        addResRow(7, "Walls:", m_resWalls, "m²", m_resLblWalls,
                  "Internal wall surface area of the duct — the lining/stuffing "
                  "surface a build is cut for.", &m_resWallsUnit);
        for (QWidget *w : {static_cast<QWidget*>(m_resLblEq),
                           static_cast<QWidget*>(m_resEq),
                           static_cast<QWidget*>(m_resEqUnit),
                           static_cast<QWidget*>(m_resLblWalls),
                           static_cast<QWidget*>(m_resWalls),
                           static_cast<QWidget*>(m_resWallsUnit)})
            w->setVisible(false);
        grid->setRowStretch(8, 1);          // readouts stay packed at the top
        chambersMain->addLayout(grid);
    }
    // The selected enclosure in section, to scale, in the rest of the row.
    m_encDiagram = new DiagramView;
    m_encDiagram->setObjectName("encChambersDiagram");
    m_encDiagram->setMinimumSize(300, 190);
    m_encDiagram->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_encDiagram->setToolTip(
        "Side section of this enclosure, to scale, front on the left.\n"
        "The box's shape is assumed from its volume unless you enter the\n"
        "inside width, height and depth (INSIDE, on the left); the driver, the\n"
        "port and its length, and the chamber split are drawn at true size.\n"
        "A port or driver that does not fit that box is shown in red.");
    chambersMain->addWidget(m_encDiagram, 1);

    // ── PORT TAB ──────────────────────────────────────────────────
    m_portTabContent = new QWidget;
    {
        auto *vb = new QVBoxLayout(m_portTabContent);
        vb->setContentsMargins(6, 4, 6, 4);
        vb->setSpacing(4);

        // Context header: "REAR PORT" for BP6/vented, "FRONT PORT" for BP4 (hidden for others)
        m_portSectionHdr = new QLabel;
        m_portSectionHdr->setStyleSheet(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:700;"
            "font-size:8pt; color:#6B7280; letter-spacing:2px; padding:0 0 2px 0;");
        m_portSectionHdr->setVisible(false);
        vb->addWidget(m_portSectionHdr);

        // Empty — port-tab combos inherit the global dark theme.
        const QString kComboSS = QString();

        // Helper: combo in HBox with stretch so it doesn't expand to fill width
        auto mkComboRow = [](QComboBox *cb) -> QWidget * {
            auto *w = new QWidget;
            auto *h = new QHBoxLayout(w);
            h->setContentsMargins(0,0,0,0);
            h->setSpacing(0);
            h->addWidget(cb);
            h->addStretch();
            return w;
        };

        // Port-tab columns are promoted to members and arranged by
        // rebuildPortArrangement() into m_portArrangeHost per enclosure type.

        // Vertical divider (used by the front-port-section sub-columns below).
        auto mkVDiv = [] {
            auto *d = new QFrame;
            d->setFrameShape(QFrame::VLine);
            d->setStyleSheet(themed("color:%border%; background:%border%; max-width:1px;"));
            return d;
        };

        // ── Column 1: tuning, count, shape, flare ─────────────
        {
            auto *f = new QFormLayout;
            f->setLabelAlignment(Qt::AlignRight);
            f->setSpacing(2);
            f->setContentsMargins(0,0,0,0);

            m_inFb = mkWheelSpin(1.0, 500.0, 1, 1.0, " Hz");
            m_inFb->setValue(35.0);
            m_inQL = mkWheelSpin(0.5, 50.0, 1, 0.1, "");
            m_inQL->setValue(7.0);
            m_numPorts = new WheelWhenFocusedIntSpinBox;
            m_numPorts->setRange(1, 8);
            m_numPorts->setValue(1);
            m_numPorts->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            m_numPorts->setFixedWidth(55);

            m_portShape = new QComboBox;
            m_portShape->addItems({"Round", "Rectangular"});
            m_portShape->setStyleSheet(kComboSS);
            m_portShape->setSizeAdjustPolicy(QComboBox::AdjustToContents);

            m_portFlare = new QComboBox;
            m_portFlare->addItems({"Straight", "One end flared", "Both ends flared"});
            m_portFlare->setStyleSheet(kComboSS);
            m_portFlare->setSizeAdjustPolicy(QComboBox::AdjustToContents);
            m_portFlare->setToolTip(
                "Flared ends reduce turbulence. Length is measured from the\n"
                "midpoint of the flare radius on each flared end.");

            m_portFbLabel = mkFormLabel("fb:");
            f->addRow(m_portFbLabel, m_inFb);
            m_portQLLabel = mkFormLabel("QL:");
            f->addRow(m_portQLLabel, m_inQL);
            f->addRow(mkFormLabel("# Ports:"), m_numPorts);
            f->addRow(mkFormLabel("Shape:"),   mkComboRow(m_portShape));
            f->addRow(mkFormLabel("Flare:"),   mkComboRow(m_portFlare));

            m_portColControls = new QWidget;
            m_portColControls->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            m_portColControls->setLayout(f);
        }

        // ── Column 2: shape-specific dimensions ────────────────
        // The dimension rows and the bracing row become movable member blocks;
        // m_portDiagram stays a standalone member. They are arranged into
        // m_portArrangeHost by rebuildPortArrangement() per enclosure type.
        {
            // Round section
            m_portDiamRow = new QWidget;
            {
                auto *f = new QFormLayout(m_portDiamRow);
                f->setLabelAlignment(Qt::AlignRight);
                f->setSpacing(2);
                f->setContentsMargins(0,0,0,0);

                m_inPortDiam = mkWheelSpin(10.0, 400.0, 0, 5.0, " mm");
                m_inPortDiam->setValue(75.0);
                m_inPortDiam->setToolTip("Inner (bore) diameter of the port tube");

                m_inPortWallThick = mkWheelSpin(0.5, 50.0, 1, 1.0, " mm");
                m_inPortWallThick->setValue(3.0);
                m_inPortWallThick->setToolTip("Wall thickness of the port tube");

                m_inPortInsert = mkParamSpin(0.0, 1000.0, 0, 5.0, " mm");
                m_inPortInsert->setValue(0.0);
                m_inPortInsert->setToolTip(
                    "How far the port tube protrudes into the box interior.\n"
                    "Affects the end correction (a fully inserted port behaves\n"
                    "as flanged on both ends, shortening the required length)\n"
                    "and the volume displaced inside the enclosure.");

                auto *insertSliderRow = new QWidget;
                {
                    auto *sh = new QHBoxLayout(insertSliderRow);
                    sh->setContentsMargins(0, 0, 0, 0);
                    sh->setSpacing(4);
                    m_portInsertSlider = new QSlider(Qt::Horizontal);
                    m_portInsertSlider->setRange(0, 100);
                    m_portInsertSlider->setValue(0);
                    m_portInsertSlider->setToolTip("Insertion depth as % of computed port length");
                    m_portInsertPctLbl = new QLabel("0%");
                    m_portInsertPctLbl->setFixedWidth(32);
                    m_portInsertPctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                    sh->addWidget(m_portInsertSlider, 1);
                    sh->addWidget(m_portInsertPctLbl);
                }

                f->addRow(mkFormLabel("Inner Ø:"),         m_inPortDiam);
                f->addRow(mkFormLabel("Wall thickness:"),   m_inPortWallThick);
                f->addRow(mkFormLabel("Extends into box:"), m_inPortInsert);
                f->addRow(mkFormLabel(""),                  insertSliderRow);
            }
            // Rect section (hidden by default)
            m_portRectRows = new QWidget;
            m_portRectRows->setVisible(false);
            {
                auto *f = new QFormLayout(m_portRectRows);
                f->setLabelAlignment(Qt::AlignRight);
                f->setSpacing(2);
                f->setContentsMargins(0,0,0,0);

                auto *whWidget = new QWidget;
                {
                    auto *h = new QHBoxLayout(whWidget);
                    h->setContentsMargins(0,0,0,0);
                    h->setSpacing(4);
                    m_inPortW = mkWheelSpin(10.0, 1000.0, 0, 1.0, " mm");
                    m_inPortW->setValue(100.0);
                    m_inPortH = mkWheelSpin(10.0, 1000.0, 0, 1.0, " mm");
                    m_inPortH->setValue(50.0);
                    h->addWidget(new QLabel("W:"));
                    h->addWidget(m_inPortW);
                    h->addWidget(new QLabel("H:"));
                    h->addWidget(m_inPortH);
                    h->addStretch();
                }
                f->addRow(mkFormLabel("W × H:"), whWidget);

                m_portWalls = new QComboBox;
                m_portWalls->addItems({
                    "0 – free-standing",
                    "1 – 1 wall",
                    "2 – 2 walls (edge)",
                    "3 – 3 walls (corner)"
                });
                m_portWalls->setStyleSheet(kComboSS);
                m_portWalls->setSizeAdjustPolicy(QComboBox::AdjustToContents);
                m_portWalls->setToolTip(
                    "Number of enclosure walls the inner end of the port shares.\n"
                    "End corrections: 0→0.732·De, 1→0.8216·De, 2→0.8730·De, 3→0.8860·De");
                f->addRow(mkFormLabel("Port walls:"), mkComboRow(m_portWalls));
            }
            // rear dimension rows (round + rect) as one movable block
            m_portDimsBlock = new QWidget;
            {
                auto *v = new QVBoxLayout(m_portDimsBlock);
                v->setContentsMargins(0,0,0,0);
                v->setSpacing(0);
                v->addWidget(m_portDiamRow);
                v->addWidget(m_portRectRows);
            }

            // Schematic port cross-section diagram.
            m_portDiagram = new DiagramView;

            // Extra surface area (optional, e.g. bracing) — always visible.
            // Wrapped as a movable member block.
            m_portBraceBlock = new QWidget;
            {
                auto *bv = new QVBoxLayout(m_portBraceBlock);
                bv->setContentsMargins(0,0,0,0);
                bv->setSpacing(0);
                auto *extraRow = new QWidget;
                auto *f = new QFormLayout(extraRow);
                f->setLabelAlignment(Qt::AlignRight);
                f->setSpacing(2);
                f->setContentsMargins(0, 4, 0, 0);
                m_inPortBraceSurf = mkParamSpin(0.0, 10000.0, 1, 10.0, " cm²");
                m_inPortBraceSurf->setValue(0.0);
                m_inPortBraceSurf->setSpecialValueText("–");
                m_inPortBraceSurf->setToolTip(
                    "Optional extra surface area (e.g. bracing obstructing the port).\n"
                    "Added to the computed inner surface area.");
                f->addRow(mkFormLabel("Bracing surf. area:"), m_inPortBraceSurf);
                bv->addWidget(extraRow);
            }
        }

        // ── Column 3: computed results ─────────────────────────
        {
            auto *g = new QGridLayout;
            g->setSpacing(2);
            g->setHorizontalSpacing(6);
            g->setContentsMargins(0,0,0,0);
            int row = 0;
            auto addR = [&](const QString &lbl, QLabel *&out) {
                out = mkValue("–");
                g->addWidget(mkFormLabel(lbl), row,   0, Qt::AlignRight);
                g->addWidget(out,              row++, 1, Qt::AlignLeft);
            };
            addR("Port area (each):",   m_portAreaLbl);
            addR("Inner surface area:", m_portSurfAreaLbl);
            addR("Port vol. (air):",    m_portVolInnerLbl);
            addR("Vol. in box:",        m_portVolDisplLbl);
            addR("Port length:",        m_portLenLbl);
            m_portLenLbl->setStyleSheet(themed(
                "color:%accentLt%; font-family:'IBM Plex Mono',monospace;"
                "font-size:11pt; font-weight:500;"));
            m_portLenEachRowLbl = mkFormLabel("(per port):");
            m_portLenEachLbl    = mkValue("–");
            g->addWidget(m_portLenEachRowLbl, row,   0, Qt::AlignRight);
            g->addWidget(m_portLenEachLbl,    row++, 1, Qt::AlignLeft);
            m_portLenEachLbl->setStyleSheet(themed(
                "color:%muted%; font-family:'IBM Plex Mono',monospace; font-size:8.5pt;"));
            addR("2nd harmonic:",       m_portF2HLbl);
            m_portF2HLbl->setToolTip(
                "2nd pipe harmonic of the port tube (open–open resonance):\n"
                "f₂H = c / Lp_eff  (= 2 × first pipe resonance)\n"
                "Above this frequency the port may produce pipe coloration.");

            m_portColResults = new QWidget;
            auto *cv3 = new QVBoxLayout(m_portColResults);
            cv3->setContentsMargins(0,0,0,0);
            cv3->addLayout(g);
            cv3->addStretch();
            m_portColResults->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        }

        // Host whose layout rebuildPortArrangement() rebuilds per enclosure type.
        m_portArrangeHost = new QWidget;
        vb->addWidget(m_portArrangeHost);

        // ── FRONT PORT SECTION (BP6 only) ─────────────────────────────
        m_frontPortSection = new QWidget;
        m_frontPortSection->setVisible(false);
        {
            auto *fpvb = new QVBoxLayout(m_frontPortSection);
            fpvb->setContentsMargins(0, 0, 0, 0);
            fpvb->setSpacing(4);

            auto *divLbl = new QLabel("FRONT PORT");
            divLbl->setStyleSheet(themed(
                "font-family:'IBM Plex Sans',sans-serif; font-weight:700;"
                "font-size:8pt; color:#7DD3FC; letter-spacing:2px;"
                "padding:4px 0 2px 0;"));
            fpvb->addWidget(divLbl);

            // Col 1: shape + # ports
            {
                auto *f = new QFormLayout;
                f->setLabelAlignment(Qt::AlignRight);
                f->setSpacing(2);
                f->setContentsMargins(0,0,0,0);

                m_portFrontShape = new QComboBox;
                m_portFrontShape->addItems({"Round", "Rectangular"});
                m_portFrontShape->setStyleSheet(kComboSS);
                m_portFrontShape->setSizeAdjustPolicy(QComboBox::AdjustToContents);

                m_portFrontFlare = new QComboBox;
                m_portFrontFlare->addItems({"Straight", "One end flared", "Both ends flared"});
                m_portFrontFlare->setStyleSheet(kComboSS);
                m_portFrontFlare->setSizeAdjustPolicy(QComboBox::AdjustToContents);
                m_portFrontFlare->setToolTip(
                    "Flared ends reduce turbulence. Length is measured from the\n"
                    "midpoint of the flare radius on each flared end.");

                m_numPortsFront = new WheelWhenFocusedIntSpinBox;
                m_numPortsFront->setRange(1, 8);
                m_numPortsFront->setValue(1);
                m_numPortsFront->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
                m_numPortsFront->setFixedWidth(55);

                m_inFbFrontPort = mkWheelSpin(1.0, 500.0, 1, 1.0, " Hz");
                m_inFbFrontPort->setValue(60.0);
                m_inQLFrontPort = mkWheelSpin(0.5, 50.0, 1, 0.1, "");
                m_inQLFrontPort->setValue(7.0);
                // Row order mirrors the rear port column: fb, QL, # Ports, Shape, Flare.
                f->addRow(mkFormLabel("Front fb:"), m_inFbFrontPort);
                f->addRow(mkFormLabel("Front QL:"), m_inQLFrontPort);
                f->addRow(mkFormLabel("# Ports:"), m_numPortsFront);
                f->addRow(mkFormLabel("Shape:"),   mkComboRow(m_portFrontShape));
                f->addRow(mkFormLabel("Flare:"),   mkComboRow(m_portFrontFlare));

                auto *col1fp = new QWidget;
                col1fp->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
                col1fp->setLayout(f);
                fpvb->addWidget(col1fp);
            }

            // Col 2: round / rect dimensions
            {
                auto *col2fp = new QWidget;
                col2fp->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
                auto *cv2fp = new QVBoxLayout(col2fp);
                cv2fp->setContentsMargins(0,0,0,0);
                cv2fp->setSpacing(0);

                m_portFrontDiamRow = new QWidget;
                {
                    auto *f = new QFormLayout(m_portFrontDiamRow);
                    f->setLabelAlignment(Qt::AlignRight);
                    f->setSpacing(2);
                    f->setContentsMargins(0,0,0,0);
                    m_inPortFrontDiam = mkWheelSpin(10.0, 400.0, 0, 5.0, " mm");
                    m_inPortFrontDiam->setValue(75.0);

                    m_inPortFrontWallThick = mkWheelSpin(0.5, 50.0, 1, 1.0, " mm");
                    m_inPortFrontWallThick->setValue(3.0);
                    m_inPortFrontWallThick->setToolTip("Wall thickness of the front port tube");

                    m_inPortFrontInsert = mkParamSpin(0.0, 1000.0, 0, 5.0, " mm");
                    m_inPortFrontInsert->setValue(0.0);
                    m_inPortFrontInsert->setToolTip(
                        "How far the port tube protrudes into the box interior.\n"
                        "Used to calculate volume displaced inside the enclosure.");

                    auto *frontInsertSliderRow = new QWidget;
                    {
                        auto *sh = new QHBoxLayout(frontInsertSliderRow);
                        sh->setContentsMargins(0, 0, 0, 0);
                        sh->setSpacing(4);
                        m_portFrontInsertSlider = new QSlider(Qt::Horizontal);
                        m_portFrontInsertSlider->setRange(0, 100);
                        m_portFrontInsertSlider->setValue(0);
                        m_portFrontInsertSlider->setToolTip("Insertion depth as % of computed port length");
                        m_portFrontInsertPctLbl = new QLabel("0%");
                        m_portFrontInsertPctLbl->setFixedWidth(32);
                        m_portFrontInsertPctLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                        sh->addWidget(m_portFrontInsertSlider, 1);
                        sh->addWidget(m_portFrontInsertPctLbl);
                    }

                    f->addRow(mkFormLabel("Inner Ø:"),          m_inPortFrontDiam);
                    f->addRow(mkFormLabel("Wall thickness:"),    m_inPortFrontWallThick);
                    f->addRow(mkFormLabel("Extends into box:"),  m_inPortFrontInsert);
                    f->addRow(mkFormLabel(""),                   frontInsertSliderRow);
                }
                cv2fp->addWidget(m_portFrontDiamRow);

                m_portFrontRectRows = new QWidget;
                m_portFrontRectRows->setVisible(false);
                {
                    auto *f = new QFormLayout(m_portFrontRectRows);
                    f->setLabelAlignment(Qt::AlignRight);
                    f->setSpacing(2);
                    f->setContentsMargins(0,0,0,0);

                    auto *whw = new QWidget;
                    auto *whh = new QHBoxLayout(whw);
                    whh->setContentsMargins(0,0,0,0); whh->setSpacing(4);
                    m_inPortFrontW = mkWheelSpin(10.0, 1000.0, 0, 1.0, " mm");
                    m_inPortFrontW->setValue(100.0);
                    m_inPortFrontH = mkWheelSpin(10.0, 1000.0, 0, 1.0, " mm");
                    m_inPortFrontH->setValue(50.0);
                    whh->addWidget(new QLabel("W:")); whh->addWidget(m_inPortFrontW);
                    whh->addWidget(new QLabel("H:")); whh->addWidget(m_inPortFrontH);
                    whh->addStretch();
                    f->addRow(mkFormLabel("W × H:"), whw);

                    m_portFrontWalls = new QComboBox;
                    m_portFrontWalls->addItems({"0 – free-standing","1 – 1 wall",
                                                "2 – 2 walls (edge)","3 – 3 walls (corner)"});
                    m_portFrontWalls->setStyleSheet(kComboSS);
                    m_portFrontWalls->setSizeAdjustPolicy(QComboBox::AdjustToContents);
                    f->addRow(mkFormLabel("Port walls:"), mkComboRow(m_portFrontWalls));
                }
                cv2fp->addWidget(m_portFrontRectRows);

                // Bracing surface area (always visible, like rear port)
                {
                    auto *extraRow = new QWidget;
                    auto *f = new QFormLayout(extraRow);
                    f->setLabelAlignment(Qt::AlignRight);
                    f->setSpacing(2);
                    f->setContentsMargins(0, 4, 0, 0);
                    m_inPortFrontBraceSurf = mkParamSpin(0.0, 10000.0, 1, 10.0, " cm²");
                    m_inPortFrontBraceSurf->setValue(0.0);
                    m_inPortFrontBraceSurf->setSpecialValueText("–");
                    m_inPortFrontBraceSurf->setToolTip(
                        "Optional extra surface area (e.g. bracing obstructing the port).\n"
                        "Added to the computed inner surface area.");
                    f->addRow(mkFormLabel("Bracing surf. area:"), m_inPortFrontBraceSurf);
                    cv2fp->addWidget(extraRow);
                }

                cv2fp->addStretch();
                fpvb->addWidget(col2fp);
            }

            // Col 3: computed results
            {
                auto *g = new QGridLayout;
                g->setSpacing(2); g->setHorizontalSpacing(6); g->setContentsMargins(0,0,0,0);
                int r = 0;
                auto addR2 = [&](const QString &lbl, QLabel *&out) {
                    out = mkValue("–");
                    g->addWidget(mkFormLabel(lbl), r,   0, Qt::AlignRight);
                    g->addWidget(out,              r++, 1, Qt::AlignLeft);
                };
                addR2("Port area (each):",   m_portFrontAreaLbl);
                addR2("Inner surface area:", m_portFrontSurfAreaLbl);
                addR2("Port vol. (air):",    m_portFrontVolInnerLbl);
                addR2("Vol. in box:",        m_portFrontVolDisplLbl);
                addR2("Port length:",        m_portFrontLenLbl);
                addR2("(per port):",         m_portFrontLenEachLbl);
                addR2("2nd harmonic:",       m_portFrontF2HLbl);
                if (m_portFrontLenLbl)
                    m_portFrontLenLbl->setStyleSheet(themed(
                        "color:%accentLt%; font-family:'IBM Plex Mono',monospace;"
                        "font-size:11pt; font-weight:500;"));
                auto *col3fp = new QWidget;
                col3fp->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
                auto *cv3fp = new QVBoxLayout(col3fp);
                cv3fp->setContentsMargins(0,0,0,0);
                cv3fp->addLayout(g);
                cv3fp->addStretch();
                fpvb->addWidget(col3fp);
            }
            fpvb->addStretch();
        }
        // m_frontPortSection is homed into m_portArrangeHost by
        // rebuildPortArrangement(); do not add it to vb directly.

        vb->addStretch();

        // Seed the standard (vented/BP4/sealed) arrangement.
        rebuildPortArrangement(false);

        // Wire up port tab signals
        for (auto *s : {m_inFb, m_inQL, m_inPortDiam, m_inPortWallThick,
                        m_inPortInsert, m_inPortW, m_inPortH, m_inPortBraceSurf})
            connect(s, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, &EnclosureWidget::onParamChanged);

        // Port tab m_inFb/m_inQL → sync Chambers tab counterpart for BP modes
        connect(m_inFb, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
            const auto &m = m_models[m_activeIdx];
            if (isBP4(m) && m_inFbFront)
                { m_inFbFront->blockSignals(true); m_inFbFront->setValue(v); m_inFbFront->blockSignals(false); }
            else if (isBP6(m) && m_inFbRearBp)
                { m_inFbRearBp->blockSignals(true); m_inFbRearBp->setValue(v); m_inFbRearBp->blockSignals(false); }
            else if (isVented(m) && m_chambersFb)
                { m_chambersFb->blockSignals(true); m_chambersFb->setValue(v); m_chambersFb->blockSignals(false); }
        });
        connect(m_inQL, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
            const auto &m = m_models[m_activeIdx];
            if (isBP4(m) && m_inQLFront)
                { m_inQLFront->blockSignals(true); m_inQLFront->setValue(v); m_inQLFront->blockSignals(false); }
            else if (isBP6(m) && m_inQLRearBp)
                { m_inQLRearBp->blockSignals(true); m_inQLRearBp->setValue(v); m_inQLRearBp->blockSignals(false); }
            else if (isVented(m) && m_chambersQL)
                { m_chambersQL->blockSignals(true); m_chambersQL->setValue(v); m_chambersQL->blockSignals(false); }
        });
        // Slider ↔ spinbox sync for insert depth
        connect(m_portInsertSlider, &QSlider::valueChanged, this, [this](int pct) {
            if (!m_inPortInsert) return;
            const double max = m_inPortInsert->maximum();
            m_inPortInsert->blockSignals(true);
            m_inPortInsert->setValue(pct / 100.0 * max);
            m_inPortInsert->blockSignals(false);
            if (m_portInsertPctLbl) m_portInsertPctLbl->setText(QString("%1%").arg(pct));
            onParamChanged();
        });
        connect(m_inPortInsert, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                this, [this](double v) {
            if (!m_portInsertSlider) return;
            const double max = m_inPortInsert->maximum();
            const int pct = max > 0 ? qRound(v / max * 100.0) : 0;
            m_portInsertSlider->blockSignals(true);
            m_portInsertSlider->setValue(pct);
            m_portInsertSlider->blockSignals(false);
            if (m_portInsertPctLbl) m_portInsertPctLbl->setText(QString("%1%").arg(pct));
        });

        connect(m_portShape, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &EnclosureWidget::onPortShapeChanged);
        connect(m_portWalls, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &EnclosureWidget::onParamChanged);
        connect(m_portFlare, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this](int){ onParamChanged(); });
        connect(m_numPorts, QOverload<int>::of(&QSpinBox::valueChanged),
                this, [this](int){ onParamChanged(); });

        // Front port section signals
        // fb/QL in front port section → sync Chambers tab m_inFbFront/m_inQLFront (authoritative)
        if (m_inFbFrontPort)
            connect(m_inFbFrontPort, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, [this](double v) {
                if (m_inFbFront) { m_inFbFront->blockSignals(true); m_inFbFront->setValue(v); m_inFbFront->blockSignals(false); }
                onParamChanged();
            });
        if (m_inQLFrontPort)
            connect(m_inQLFrontPort, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, [this](double v) {
                if (m_inQLFront) { m_inQLFront->blockSignals(true); m_inQLFront->setValue(v); m_inQLFront->blockSignals(false); }
                onParamChanged();
            });
        for (auto *s : {m_inPortFrontDiam, m_inPortFrontWallThick, m_inPortFrontW, m_inPortFrontH, m_inPortFrontBraceSurf})
            if (s) connect(s, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                           this, &EnclosureWidget::onParamChanged);
        if (m_inPortFrontInsert)
            connect(m_inPortFrontInsert, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, &EnclosureWidget::onParamChanged);
        // Front insert slider ↔ spinbox sync
        if (m_portFrontInsertSlider)
            connect(m_portFrontInsertSlider, &QSlider::valueChanged, this, [this](int pct) {
                if (!m_inPortFrontInsert) return;
                const double max = m_inPortFrontInsert->maximum();
                m_inPortFrontInsert->blockSignals(true);
                m_inPortFrontInsert->setValue(pct / 100.0 * max);
                m_inPortFrontInsert->blockSignals(false);
                if (m_portFrontInsertPctLbl) m_portFrontInsertPctLbl->setText(QString("%1%").arg(pct));
                onParamChanged();
            });
        if (m_inPortFrontInsert)
            connect(m_inPortFrontInsert, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
                    this, [this](double v) {
                if (!m_portFrontInsertSlider) return;
                const double max = m_inPortFrontInsert->maximum();
                const int pct = max > 0 ? qRound(v / max * 100.0) : 0;
                m_portFrontInsertSlider->blockSignals(true);
                m_portFrontInsertSlider->setValue(pct);
                m_portFrontInsertSlider->blockSignals(false);
                if (m_portFrontInsertPctLbl) m_portFrontInsertPctLbl->setText(QString("%1%").arg(pct));
            });
        if (m_portFrontShape)
            connect(m_portFrontShape, QOverload<int>::of(&QComboBox::currentIndexChanged),
                    this, [this](int idx) {
                        if (m_portFrontDiamRow)  m_portFrontDiamRow ->setVisible(idx == 0);
                        if (m_portFrontRectRows) m_portFrontRectRows->setVisible(idx == 1);
                        if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
                            m_models[m_activeIdx].portFrontShape = idx;
                        onParamChanged();
                    });
        if (m_portFrontWalls)
            connect(m_portFrontWalls, QOverload<int>::of(&QComboBox::currentIndexChanged),
                    this, &EnclosureWidget::onParamChanged);
        if (m_numPortsFront)
            connect(m_numPortsFront, QOverload<int>::of(&QSpinBox::valueChanged),
                    this, [this](int){ onParamChanged(); });
        if (m_portFrontFlare)
            connect(m_portFrontFlare, QOverload<int>::of(&QComboBox::currentIndexChanged),
                    this, [this](int){ onParamChanged(); });
    }

    // ── PARAM TABS ────────────────────────────────────────────────
    m_paramTabs = new QTabWidget;
    m_paramTabs->setObjectName("encParamTabs");
    // Uniform input height across all three tabs (incl. the BP6 front-port
    // section, which is detached from m_portTabContent at build time).
    unifyInputs(paramPanel);
    unifyInputs(chambersPanel);
    unifyInputs(m_portTabContent);
    unifyInputs(m_frontPortSection);

    // Each tab page scrolls instead of squashing its form when the param panel
    // is made too short. setWidgetResizable keeps the page at its natural size
    // (inputs are fixed-height, so they never autoscale) and shows a scrollbar
    // only when the viewport is smaller than the content.
    auto wrapScroll = [](QWidget *content) -> QScrollArea * {
        auto *sa = new QScrollArea;
        sa->setWidget(content);
        sa->setWidgetResizable(true);
        sa->setFrameShape(QFrame::NoFrame);
        sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        sa->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        // Use palette, not a stylesheet: a selector-less stylesheet on the
        // viewport cascades to every descendant and would override the themed
        // spinbox/combo backgrounds.
        sa->setAutoFillBackground(false);
        sa->viewport()->setAutoFillBackground(false);
        return sa;
    };
    m_paramTabs->addTab(wrapScroll(paramPanel),       "DRIVER");
    m_paramTabs->addTab(wrapScroll(chambersPanel),    "CHAMBERS");
    m_paramTabs->addTab(wrapScroll(m_portTabContent), "PORT");
    m_paramTabs->setMinimumHeight(160);

    // Right side: vertical splitter with plot tabs + param tabs
    auto *rightSplit = new QSplitter(Qt::Vertical);
    rightSplit->addWidget(m_plotTabs);
    rightSplit->addWidget(m_paramTabs);
    rightSplit->setStretchFactor(0, 4);
    rightSplit->setStretchFactor(1, 0);
    rightSplit->setCollapsible(0, false);
    rightSplit->setCollapsible(1, false);
    rightSplit->setHandleWidth(1);
    rightSplit->setSizes({540, 380});   // params get enough initial height
    rightSplit->setStyleSheet(themed("QSplitter::handle{background:%border%;}"
                              "QSplitter::handle:hover{background:%accent%;}"));

    // Main horizontal splitter: left panel + right area
    auto *mainSplit = new QSplitter(Qt::Horizontal, this);
    mainSplit->addWidget(leftPanel);
    mainSplit->addWidget(rightSplit);
    mainSplit->setStretchFactor(0, 0);
    mainSplit->setStretchFactor(1, 1);
    mainSplit->setCollapsible(0, false);
    mainSplit->setCollapsible(1, false);
    mainSplit->setHandleWidth(1);
    mainSplit->setStyleSheet(themed("QSplitter::handle{background:%border%;}"
                             "QSplitter::handle:hover{background:%accent%;}"));
    mainSplit->setSizes({200, 900});

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0,0,0,0);
    outer->addWidget(mainSplit);

    // Connect model list selection
    connect(m_modelList, &QListWidget::currentRowChanged,
            this, &EnclosureWidget::onModelSelected);

    // Clicks on the colour swatch toggle visibility (handled in
    // eventFilter); clicks on the rest of the row pass through to the
    // default selection machinery (currentRowChanged → onModelSelected).
    m_modelList->viewport()->installEventFilter(this);

    // Right-click on model list → change plot colour
    m_modelList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_modelList, &QListWidget::customContextMenuRequested,
            this, [this](const QPoint &pos) {
        const int row = m_modelList->row(m_modelList->itemAt(pos));
        if (row < 0 || row >= m_models.size()) return;
        const QColor chosen = QColorDialog::getColor(
            m_models[row].color, this, "Choose plot colour");
        if (!chosen.isValid()) return;
        m_models[row].color = chosen;
        updateModelList();
        updatePlot();
    });
}

// ── Model list management ────────────────────────────────────────

void EnclosureWidget::updateModelList()
{
    m_modelList->blockSignals(true);
    m_modelList->clear();
    for (int i = 0; i < m_models.size(); ++i) {
        const auto &m = m_models[i];
        QString tag;
        if (isBandpass(m)) {
            const char *typeTag = isBP6(m) ? "BP6" : "BP4";
            tag = QString("[%1 %2–%3 Hz]")
                .arg(typeTag)
                .arg(m.f3Low  > 0 ? QString::number(m.f3Low,  'f', 0) : "–")
                .arg(m.f3High > 0 ? QString::number(m.f3High, 'f', 0) : "–");
        } else if (isVented(m)) {
            tag = QString("[fb=%1, F3=%2]")
                .arg(m.fb > 0 ? QString::number(m.fb, 'f', 1) : "–")
                .arg(m.f3 > 0 ? QString::number(m.f3, 'f', 1) : "–");
        } else if (isTL(m)) {
            tag = QString("[f¼=%1, F3=%2]")
                .arg(m.Fc > 0 ? QString::number(m.Fc, 'f', 1) : "–")
                .arg(m.f3 > 0 ? QString::number(m.f3, 'f', 1) : "–");
        } else {
            tag = QString("[Fc=%1, Qtc=%2]")
                .arg(m.Fc  > 0 ? QString::number(m.Fc,  'f', 1) : "–")
                .arg(m.Qtc > 0 ? QString::number(m.Qtc, 'f', 3) : "–");
        }

        // Dim the swatch and grey the text when the model is hidden.
        QColor swatchColor = m.color;
        if (!m.visible) {
            swatchColor.setHsl(swatchColor.hslHue(),
                               swatchColor.hslSaturation() / 4,
                               swatchColor.lightness() / 2 + 30);
        }
        const QString fullText = QString("%1  %2").arg(m.name, tag);
        auto *item = new QListWidgetItem(QIcon(colorSwatch(swatchColor, 14)), fullText);
        item->setData(Qt::UserRole, i);
        if (!m.visible) {
            item->setForeground(Theme::instance().textDisabled());
            QFont f = item->font(); f.setItalic(true); item->setFont(f);
            item->setToolTip(fullText + "\nHidden — click the swatch to show on plots");
        } else {
            item->setForeground(Theme::instance().textPrimary());
            item->setToolTip(fullText + "\nVisible — click the swatch to hide from plots");
        }
        m_modelList->addItem(item);
    }
    if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
        m_modelList->setCurrentRow(m_activeIdx);
    m_modelList->blockSignals(false);

    // No models → grey out the whole parameter area instead of showing
    // placeholder minima that read like real values.
    if (m_paramTabs) m_paramTabs->setEnabled(!m_models.isEmpty());
}

void EnclosureWidget::onModelSelected(int row)
{
    if (row < 0 || row >= m_models.size()) {
        m_activeIdx = -1;
        clearFields();
        updatePlot();
        updateParamWarnings();
        return;
    }
    m_activeIdx = row;
    loadModelIntoFields(row);
    updatePlot();
    updateParamWarnings();
}

void EnclosureWidget::onAddModel()
{
    BoxModel m;
    m.autoName = true;
    m.color    = nextColor();
    m.volumeL  = 40.0;
    m_models.append(m);
    m_activeIdx = m_models.size() - 1;
    refreshAutoName(m_activeIdx);
    updateModelList();
    loadModelIntoFields(m_activeIdx);
    updatePlot();
}

void EnclosureWidget::onDuplicateModel()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    BoxModel copy = m_models[m_activeIdx];
    copy.color = nextColor();
    if (!copy.autoName) copy.name += " (copy)";
    const int insertAt = m_activeIdx + 1;
    m_models.insert(insertAt, copy);
    m_activeIdx = insertAt;
    refreshAutoName(m_activeIdx);
    recalculate(m_activeIdx);
    updateModelList();
    loadModelIntoFields(m_activeIdx);
    updatePlot();
}

void EnclosureWidget::addDriverModel(int driverId)
{
    if (!m_db || !m_db->isOpen()) return;
    const auto r = m_db->loadDriver(driverId);
    if (!r.isValid() || !r.hasResults()) return;

    BoxModel m;
    m.autoName  = true;
    m.color     = nextColor();
    m.volumeL   = 40.0;
    m.driverId  = driverId;
    m.fs        = r.fs;
    m.Vas_L     = r.Vas * 1000.0;
    m.Qts       = r.Qts;
    m.Qes       = r.Qes;
    m.Qms       = r.Qms;
    m.Re        = r.Re;
    m.mms_g     = r.mms * 1000.0;
    m.BL        = r.BL;
    m.Sd_cm2    = r.Sd * 10000.0;
    m.xmax_mm   = r.Xmax;
    m.xlim_mm   = r.Xlim;
    m.pe_W      = r.Pe;
    m.isDVC     = r.isDVC;
    m.dvcWiring = r.dvcWiring;
    m_models.append(m);
    m_activeIdx = m_models.size() - 1;
    refreshAutoName(m_activeIdx);
    recalculate(m_activeIdx);
    updateModelList();
    loadModelIntoFields(m_activeIdx);
    updatePlot();
}

void EnclosureWidget::setSpeedOfSound(double c)
{
    if (c <= 0) return;
    pp::setSpeedOfSound(c);
    recalculateAll();
    updatePortLength();
    updatePlot();
}

void EnclosureWidget::setPlotRanges(const PlotRangeSettings &r)
{
    m_plotRanges = r;
    auto applyRange = [](auto *plot, auto minOpt, auto maxOpt) {
        if (minOpt.has_value() && maxOpt.has_value())
            plot->setYRange(*minOpt, *maxOpt);
        else
            plot->resetYRange();
    };
    applyRange(m_splPlot, r.splMin,  r.splMax);
    applyRange(m_gdPlot,  r.gdMin,   r.gdMax);
    applyRange(m_vpPlot,  r.voltMin, r.voltMax);
    applyRange(m_excPlot, r.excMin,  r.excMax);
}

void EnclosureWidget::onRemoveModel()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    m_models.removeAt(m_activeIdx);
    if (m_models.isEmpty()) {
        m_activeIdx = -1;
        clearFields();
    } else {
        m_activeIdx = std::min(m_activeIdx, int(m_models.size()) - 1);
        loadModelIntoFields(m_activeIdx);
    }
    updateModelList();
    updatePlot();
}

void EnclosureWidget::onRenameModel()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, "Rename Model", "Name:",
        QLineEdit::Normal, m_models[m_activeIdx].name, &ok);
    if (ok && !name.trimmed().isEmpty()) {
        m_models[m_activeIdx].name     = name.trimmed();
        m_models[m_activeIdx].autoName = false;
        updateModelList();
        updatePlot();
    }
}

// ── Driver selection ─────────────────────────────────────────────

void EnclosureWidget::refreshDriverList()
{
    m_driverCombo->blockSignals(true);
    const int prevDriverId = (m_activeIdx >= 0 && m_activeIdx < m_models.size())
                             ? m_models[m_activeIdx].driverId : -1;

    m_driverCombo->clear();
    m_driverIds.clear();
    m_driverCombo->addItem("(manual entry)");
    m_driverIds.append(-1);

    const auto records = m_db->isOpen() ? m_db->allDrivers() : QList<DriverRecord>{};
    for (const auto &r : records) {
        if (!r.hasResults()) continue;
        m_driverCombo->addItem(
            QString("%1 %2  (fₛ=%3, Qts=%4)")
                .arg(r.make, r.model)
                .arg(r.fs, 0, 'f', 1)
                .arg(r.Qts, 0, 'f', 3));
        m_driverIds.append(r.id);
    }

    // Restore selection
    if (prevDriverId >= 0) {
        int idx = m_driverIds.indexOf(prevDriverId);
        if (idx >= 0) m_driverCombo->setCurrentIndex(idx);
    }
    m_driverCombo->blockSignals(false);
}

void EnclosureWidget::onDriverChanged(int index)
{
    if (m_updating) return;
    if (index < 0 || index >= m_driverIds.size()) return;

    const int driverId = m_driverIds[index];

    // Auto-add a model when the list is empty and a real driver is chosen
    if (m_models.isEmpty() && driverId >= 0)
        onAddModel();

    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    auto &model = m_models[m_activeIdx];
    model.driverId = driverId;

    if (m_btnViewDriver) m_btnViewDriver->setEnabled(driverId >= 0);

    if (driverId < 0) return;   // manual — don't touch fields

    const auto r = m_db->loadDriver(driverId);
    if (!r.isValid() || !r.hasResults()) return;

    m_updating = true;

    model.fs    = r.fs;
    model.Vas_L = r.Vas * 1000.0;
    model.Qts   = r.Qts;
    model.Qes   = r.Qes;
    model.Qms   = r.Qms;
    model.Re     = r.Re;
    model.mms_g  = r.mms * 1000.0;
    model.BL     = r.BL;
    model.Sd_cm2 = r.Sd * 10000.0;
    model.xmax_mm= r.Xmax;
    model.xlim_mm= r.Xlim;
    model.pe_W   = r.Pe;
    model.isDVC     = r.isDVC;
    model.dvcWiring = r.dvcWiring;

    refreshAutoName(m_activeIdx);
    loadModelIntoFields(m_activeIdx);
    recalculate(m_activeIdx);
    updateModelList();
    updatePlot();

    m_updating = false;
}

void EnclosureWidget::onResetToDriver()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    const int driverId = m_models[m_activeIdx].driverId;
    if (driverId < 0) return;

    // Re-trigger driver load
    const int comboIdx = m_driverIds.indexOf(driverId);
    if (comboIdx >= 0) {
        m_driverCombo->blockSignals(true);
        m_driverCombo->setCurrentIndex(comboIdx);
        m_driverCombo->blockSignals(false);
        onDriverChanged(comboIdx);
    }
}

void EnclosureWidget::onViewDriverParams()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    const int driverId = m_models[m_activeIdx].driverId;
    if (driverId < 0 || !m_db) return;

    const auto r = m_db->loadDriver(driverId);
    if (!r.isValid()) return;

    QDialog dlg(this);
    dlg.setWindowTitle(r.make + " " + r.model + " — Driver Parameters");
    dlg.setMinimumWidth(520);

    auto *detail = new DriverDetailWidget(&dlg);
    detail->loadDriver(r);

    connect(detail, &DriverDetailWidget::editRequested, this, [&dlg, this](int id){
        dlg.accept();
        emit editDriverRequested(id);
    });

    auto *btnClose = new QPushButton("Close");
    btnClose->setStyleSheet(themed(
        "QPushButton{background:%accent%;color:%page%;"
        "border:1px solid %accent%;border-radius:0px;"
        "padding:5px 18px;font-weight:600;}"
        "QPushButton:hover{background:%accentHov%;border-color:%accentHov%;}"));
    connect(btnClose, &QPushButton::clicked, &dlg, &QDialog::accept);

    auto *vb = new QVBoxLayout(&dlg);
    vb->setContentsMargins(0, 0, 0, 8);
    vb->setSpacing(0);
    vb->addWidget(detail, 1);
    auto *bb = new QHBoxLayout;
    bb->addStretch();
    bb->addWidget(btnClose);
    bb->setContentsMargins(0, 0, 8, 0);
    vb->addLayout(bb);

    dlg.exec();
}

// ── Parameter editing ────────────────────────────────────────────

// TL bore rows: Ø for round, W/H for rectangular, plus the cross-section
// readout — the number a rectangular build is actually sized by.
void EnclosureWidget::refreshLineShapeRows()
{
    const bool tl = m_activeIdx >= 0 && m_activeIdx < m_models.size()
                 && isTL(m_models[m_activeIdx]);
    const bool rect = m_lineShape && m_lineShape->currentIndex() == 1;
    if (m_lineShapeLbl) m_lineShapeLbl->setVisible(tl);
    if (m_lineShape)    m_lineShape   ->setVisible(tl);
    if (m_lineDiaLabel) m_lineDiaLabel->setVisible(tl && !rect);
    if (m_lineDiameter) m_lineDiameter->setVisible(tl && !rect);
    if (m_lineWLabel)   m_lineWLabel  ->setVisible(tl && rect);
    if (m_lineW)        m_lineW       ->setVisible(tl && rect);
    if (m_lineHLabel)   m_lineHLabel  ->setVisible(tl && rect);
    if (m_lineH)        m_lineH       ->setVisible(tl && rect);
    if (m_lineMouthLabel)  m_lineMouthLabel ->setVisible(tl && !rect);
    if (m_lineMouth)       m_lineMouth      ->setVisible(tl && !rect);
    if (m_lineMouthWLabel) m_lineMouthWLabel->setVisible(tl && rect);
    if (m_lineMouthW)      m_lineMouthW     ->setVisible(tl && rect);
    if (m_lineMouthHLabel) m_lineMouthHLabel->setVisible(tl && rect);
    if (m_lineMouthH)      m_lineMouthH     ->setVisible(tl && rect);

    // Far-end mode: plain checkbox normally; for an isobaric TL the radio trio
    // takes over (open / closed / drivers-at-each-end + second driver position).
    const bool iso  = m_mounting && m_mounting->currentIndex() == 1;
    const bool dual = tl && iso && m_lineEndDual && m_lineEndDual->isChecked();
    if (m_lineClosedChk) m_lineClosedChk->setVisible(tl && !iso);
    if (m_lineEndRow)    m_lineEndRow   ->setVisible(tl && iso);
    if (m_lineOff2Label) m_lineOff2Label->setVisible(dual);
    if (m_lineOffset2)   m_lineOffset2  ->setVisible(dual);
    if (m_lineFlipChk)   m_lineFlipChk  ->setVisible(dual);

    if (m_lineOffsetInfo) {
        m_lineOffsetInfo->setVisible(tl);
        if (tl && m_lineOffset && m_lineLength) {
            const double L     = m_lineLength->value();
            const double pos_m = L * m_lineOffset->value() / 100.0;
            if (dual && m_lineOffset2) {
                const double pos2_m = L * m_lineOffset2->value() / 100.0;
                m_lineOffsetInfo->setText(
                    QString("drivers %1 m / %2 m from their ends")
                        .arg(pos_m, 0, 'f', 3).arg(pos2_m, 0, 'f', 3));
            } else {
                m_lineOffsetInfo->setText(pos_m > 0.0
                    ? QString("driver %1 m from the closed end").arg(pos_m, 0, 'f', 3)
                    : QStringLiteral("driver at the closed end"));
            }
        }
    }
}

void EnclosureWidget::onEncTypeChanged(int index)
{
    if (m_updating) return;
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    using ET = BoxModel::EncType;
    // Combo order: Sealed(0), Vented(1), BP4(2), BP6(3), IB(4), TL(5)
    static const ET kComboToType[] = { ET::Sealed, ET::Vented, ET::Bandpass4, ET::Bandpass6,
                                       ET::IB, ET::TransmissionLine };
    m_models[m_activeIdx].encType = kComboToType[std::clamp(index, 0, 5)];
    const BoxModel &cur = m_models[m_activeIdx];
    const bool sealed = isSealed(cur);
    const bool vented = isVented(cur);
    const bool ib     = isIB(cur);
    const bool tl     = isTL(cur);
    const bool ported = isPorted(cur);  // vented or bandpass
    const bool bandpass = isBandpass(cur);
    const bool bp4 = isBP4(cur);
    const bool bp6 = isBP6(cur);

    if (m_volLabel) {
        m_volLabel->setVisible(!ib && !tl);
        if (bp4)      m_volLabel->setText("REAR (sealed)");
        else if (bp6) m_volLabel->setText("REAR");
        else          m_volLabel->setText("BOX VOL");
    }
    if (m_volume)   m_volume  ->setVisible(!ib && !tl);
    if (m_boxDimsLabel) m_boxDimsLabel->setVisible(!ib && !tl);     // types that are a box
    if (m_boxDimsRow)   m_boxDimsRow  ->setVisible(!ib && !tl);
    if (m_lineLenLabel)   m_lineLenLabel  ->setVisible(tl);
    if (m_lineLength)     m_lineLength    ->setVisible(tl);
    if (m_lineMouthLabel) m_lineMouthLabel->setVisible(tl);
    if (m_lineMouth)      m_lineMouth     ->setVisible(tl);
    if (m_lineStuffLabel)  m_lineStuffLabel ->setVisible(tl);
    if (m_lineStuffing)    m_lineStuffing   ->setVisible(tl);
    if (m_lineOffsetLabel) m_lineOffsetLabel->setVisible(tl);
    if (m_lineOffset)      m_lineOffset     ->setVisible(tl);
    if (m_lineClosedChk)   m_lineClosedChk  ->setVisible(tl);
    refreshLineShapeRows();
    if (m_volFrontLabel) {
        m_volFrontLabel->setVisible(bandpass);
        m_volFrontLabel->setText(bp6 ? "FRONT VOL" : "FRONT VOL (ported)");
    }
    if (m_volumeFront)   m_volumeFront  ->setVisible(bandpass);
    if (m_fbFrontLabel)  { m_fbFrontLabel ->setVisible(bandpass); m_fbFrontLabel->setText("FRONT fb"); }
    if (m_inFbFront)     m_inFbFront    ->setVisible(bandpass);
    if (m_qlFrontLabel)  { m_qlFrontLabel ->setVisible(bandpass); m_qlFrontLabel->setText("FRONT QL"); }
    if (m_inQLFront)     m_inQLFront    ->setVisible(bandpass);
    if (m_ibInfinityLbl) m_ibInfinityLbl->setVisible(ib);

    // Rear port tuning in Chambers tab (BP6 only)
    if (m_fbRearBpLabel) m_fbRearBpLabel->setVisible(bp6);
    if (m_inFbRearBp)    m_inFbRearBp   ->setVisible(bp6);
    if (m_qlRearBpLabel) m_qlRearBpLabel->setVisible(bp6);
    if (m_inQLRearBp)    m_inQLRearBp   ->setVisible(bp6);

    // Port tab: show fb/QL for all ported modes; label reflects which port
    if (m_portFbLabel) { m_portFbLabel->setVisible(ported);
        m_portFbLabel->setText(bp4 ? "Front fb:" : bp6 ? "Rear fb:" : "fb:"); }
    if (m_inFb)        m_inFb->setVisible(ported);
    if (m_portQLLabel) { m_portQLLabel->setVisible(ported);
        m_portQLLabel->setText(bp4 ? "Front QL:" : bp6 ? "Rear QL:" : "QL:"); }
    if (m_inQL)        m_inQL->setVisible(ported);
    // Chambers tab: vented fb/QL only for vented mode
    if (m_chambersFbLabel) m_chambersFbLabel->setVisible(vented);
    if (m_chambersFb)      m_chambersFb     ->setVisible(vented);
    if (m_chambersQLLabel) m_chambersQLLabel->setVisible(vented);
    if (m_chambersQL)      m_chambersQL     ->setVisible(vented);

    // Port tab section header and front port section
    if (m_portSectionHdr) {
        // BP6 uses inline per-column headers (built in rebuildPortArrangement),
        // so the outer spanning header is only for the single-column BP4 layout.
        m_portSectionHdr->setVisible(bp4);
        if (bp4) m_portSectionHdr->setText("FRONT PORT");
    }
    rebuildPortArrangement(bp6);
    if (m_btnBessel) m_btnBessel->setVisible(sealed);
    if (m_btnB2)     m_btnB2    ->setVisible(sealed);
    if (m_btnB4)     m_btnB4    ->setVisible(vented);
    if (m_btnBP4)    m_btnBP4   ->setVisible(bp4);
    if (m_btnBP6)    m_btnBP6   ->setVisible(bp6);
    if (m_paramTabs) {
        m_paramTabs->setTabEnabled(2, ported);
        if (!ported && m_paramTabs->currentIndex() == 2)
            m_paramTabs->setCurrentIndex(0);
    }
    if (m_plotTabs) {
        m_plotTabs->setTabEnabled(4, ported);
        if (!ported && m_plotTabs->currentIndex() == 4)
            m_plotTabs->setCurrentIndex(0);
    }
    refreshAutoName(m_activeIdx);
    updatePortLength();
    recalculate(m_activeIdx);
    updateModelList();
    updatePlot();
    if (m_resLblFc)  m_resLblFc ->setText(isBandpass(cur) ? "fb_f:"
                                          : tl ? "f¼:" : (ported ? "fb:"  : "Fc:"));
    if (m_resLblAlpha) {
        m_resLblAlpha->setText(tl ? "Area:" : "α:");
        m_resLblAlpha->setToolTip(tl
            ? "Internal cross-section area of the line bore."
            : "Compliance ratio α = Vas / Vb — air-spring stiffness relative "
              "to the driver suspension.");
    }
    if (m_resAlphaUnit) m_resAlphaUnit->setText(tl ? "cm²" : "");
    for (QWidget *w : {static_cast<QWidget*>(m_resLblEq),
                       static_cast<QWidget*>(m_resEq),
                       static_cast<QWidget*>(m_resEqUnit),
                       static_cast<QWidget*>(m_resLblWalls),
                       static_cast<QWidget*>(m_resWalls),
                       static_cast<QWidget*>(m_resWallsUnit)})
        if (w) w->setVisible(tl);
    if (m_resLblQtc) m_resLblQtc->setText(isBandpass(cur) ? "Ripple:" : (ported ? "–:" : "Qtc:"));
    if (m_resLblQtc) m_resLblQtc->setVisible(sealed || isBandpass(cur));
    if (m_resQtc)    m_resQtc   ->setVisible(sealed || isBandpass(cur));
    updateOptSealedHint();
}

// Surface driver-parameter sanity warnings for the active model — e.g. a
// placeholder Rₑ or a slipped decimal point that the physics identities in
// paramcheck.h can detect. Cheap enough to run on every recalculation.
void EnclosureWidget::updateParamWarnings()
{
    if (!m_paramWarnLbl) return;
    QStringList w;
    if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
        w = paramcheck::driverParamWarnings(
                paramcheck::fromModel(m_models[m_activeIdx]));
    if (w.isEmpty()) {
        m_paramWarnLbl->clear();
        m_paramWarnLbl->setVisible(false);
    } else {
        for (auto &s : w) s.prepend(QStringLiteral("⚠ "));
        m_paramWarnLbl->setText(w.join(QStringLiteral("\n\n")));
        m_paramWarnLbl->setVisible(true);
    }
}

// ── Cabin-gain environments ──────────────────────────────────────
// Named {f0, Q} environments persisted app-wide in QSettings — they
// belong to a vehicle, not to any one project.

struct NamedCabinEnv { QString name; cabingain::CabinEnv env; };

static QList<NamedCabinEnv> loadCabinEnvs()
{
    QList<NamedCabinEnv> out;
    QSettings s;
    const auto doc = QJsonDocument::fromJson(s.value("cabin/envs").toByteArray());
    const auto arr = doc.array();
    for (const auto &v : arr) {
        const auto o = v.toObject();
        NamedCabinEnv e{o["name"].toString(),
                        {o["f0"].toDouble(30.0), o["Q"].toDouble(3.0),
                         o["gain"].toDouble(6.0)}};
        if (!e.name.isEmpty()) out.append(e);
    }
    return out;
}

static void saveCabinEnvs(const QList<NamedCabinEnv> &envs)
{
    QJsonArray arr;
    for (const auto &e : envs) {
        QJsonObject o;
        o["name"] = e.name; o["f0"] = e.env.f0; o["Q"] = e.env.Q;
        o["gain"] = e.env.gain;
        arr.append(o);
    }
    QSettings().setValue("cabin/envs",
                         QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

void EnclosureWidget::rebuildCabinCombo()
{
    if (!m_cabinCombo) return;
    const auto envs = loadCabinEnvs();
    const QString active = QSettings().value("cabin/active").toString();
    m_cabinCombo->blockSignals(true);
    m_cabinCombo->clear();
    m_cabinCombo->addItem("Off");
    int sel = 0;
    for (int i = 0; i < envs.size(); ++i) {
        m_cabinCombo->addItem(envs[i].name);
        if (envs[i].name == active) sel = i + 1;
    }
    m_cabinCombo->addItem("Manage…");
    m_cabinCombo->setCurrentIndex(sel);
    m_cabinCombo->blockSignals(false);

    std::optional<cabingain::CabinEnv> env;
    if (sel > 0) env = envs[sel - 1].env;
    if (m_splPlot) m_splPlot->setCabinEnv(env);
}

void EnclosureWidget::onCabinComboChanged(int index)
{
    if (!m_cabinCombo) return;
    if (index == m_cabinCombo->count() - 1) {          // Manage…
        showCabinManager();
        rebuildCabinCombo();
        return;
    }
    QSettings().setValue("cabin/active",
                         index <= 0 ? QString() : m_cabinCombo->itemText(index));
    rebuildCabinCombo();
}

void EnclosureWidget::showCabinManager()
{
    auto envs = loadCabinEnvs();

    QDialog dlg(this);
    dlg.setWindowTitle("Cabin environments");
    dlg.setMinimumWidth(460);
    auto *vb = new QVBoxLayout(&dlg);

    auto *list = new QListWidget;
    auto refill = [&] {
        list->clear();
        for (const auto &e : envs)
            list->addItem(QString("%1  —  f0 %2 Hz · Q %3 · gain %4%5 dB")
                          .arg(e.name)
                          .arg(e.env.f0, 0, 'f', 1)
                          .arg(e.env.Q, 0, 'f', 2)
                          .arg(e.env.gain >= 0 ? "+" : "")
                          .arg(e.env.gain, 0, 'f', 1));
    };
    refill();
    vb->addWidget(list);

    auto *form = new QFormLayout;
    auto *name = new QLineEdit;
    auto *f0   = new FlexibleDoubleSpinBox;
    f0->setRange(10.0, 120.0); f0->setDecimals(1);
    f0->setValue(30.0); f0->setSuffix(" Hz");
    auto *q    = new FlexibleDoubleSpinBox;
    q->setRange(0.2, 10.0); q->setDecimals(2); q->setValue(3.0);
    auto *gain = new FlexibleDoubleSpinBox;
    gain->setRange(-10.0, 30.0); gain->setDecimals(1);
    gain->setValue(6.0); gain->setSuffix(" dB");
    gain->setToolTip("Pressure-zone floor relative to the 150–400 Hz midband\n"
                     "average — measured automatically by Import && fit.");
    form->addRow("Name:", name);
    form->addRow("Resonance f0:", f0);
    form->addRow("Damping Q:", q);
    form->addRow("Gain (vs midband):", gain);
    vb->addLayout(form);

    auto *status = new QLabel;
    status->setWordWrap(true);
    status->setStyleSheet(themed("color:%muted%; font-size:8.5pt;"));
    status->setText("Import && fit reads a nearfield + listening-position REW "
                    "text-export pair from the same session and level — power, "
                    "chain and crossover cancel in the pairing.");
    vb->addWidget(status);

    connect(list, &QListWidget::currentRowChanged, &dlg, [&](int row) {
        if (row < 0 || row >= envs.size()) return;
        name->setText(envs[row].name);
        f0->setValue(envs[row].env.f0);
        q->setValue(envs[row].env.Q);
        gain->setValue(envs[row].env.gain);
    });

    auto *hb = new QHBoxLayout;
    auto *btnFit = new QPushButton("Import && fit…");
    auto *btnAdd = new QPushButton("Add / update");
    auto *btnDel = new QPushButton("Delete selected");
    hb->addWidget(btnFit); hb->addWidget(btnAdd); hb->addWidget(btnDel);
    vb->addLayout(hb);

    connect(btnFit, &QPushButton::clicked, &dlg, [&] {
        const QString nfPath = QFileDialog::getOpenFileName(
            &dlg, "Nearfield sweep (REW text export)",
            QDir::homePath(), "Text files (*.txt)");
        if (nfPath.isEmpty()) return;
        const QString seatPath = QFileDialog::getOpenFileName(
            &dlg, "Listening-position sweep (same session && level)",
            QFileInfo(nfPath).absolutePath(), "Text files (*.txt)");
        if (seatPath.isEmpty()) return;
        QFile fn(nfPath), fs(seatPath);
        if (!fn.open(QIODevice::ReadOnly | QIODevice::Text) ||
            !fs.open(QIODevice::ReadOnly | QIODevice::Text)) {
            status->setText("Could not open the selected files.");
            return;
        }
        const auto r = cabingain::fitFromSweepPair(
            QString::fromUtf8(fn.readAll()), QString::fromUtf8(fs.readAll()));
        if (!r.ok) {
            status->setText("Fit failed — are these REW text exports with "
                            "data below 80 Hz?");
            return;
        }
        f0->setValue(r.env.f0);
        q->setValue(r.env.Q);
        gain->setValue(r.env.gain);
        if (name->text().trimmed().isEmpty())
            name->setText(QFileInfo(seatPath).baseName());
        status->setText(QString("Fitted f0 = %1 Hz, Q = %2, gain %3 dB vs "
                                "midband — RMS %4 dB over 10–80 Hz. Name it "
                                "and press Add / update.")
                        .arg(r.env.f0, 0, 'f', 1)
                        .arg(r.env.Q, 0, 'f', 2)
                        .arg(r.env.gain, 0, 'f', 1)
                        .arg(r.rms, 0, 'f', 2));
    });

    connect(btnAdd, &QPushButton::clicked, &dlg, [&] {
        const QString n = name->text().trimmed();
        if (n.isEmpty()) { status->setText("Give the environment a name first."); return; }
        bool updated = false;
        for (auto &e : envs)
            if (e.name == n) { e.env = {f0->value(), q->value(), gain->value()}; updated = true; }
        if (!updated) envs.append({n, {f0->value(), q->value(), gain->value()}});
        saveCabinEnvs(envs);
        refill();
        status->setText(QString("%1 %2.").arg(updated ? "Updated" : "Added", n));
    });

    connect(btnDel, &QPushButton::clicked, &dlg, [&] {
        const int row = list->currentRow();
        if (row < 0 || row >= envs.size()) return;
        envs.removeAt(row);
        saveCabinEnvs(envs);
        refill();
    });

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
    vb->addWidget(bb);
    dlg.exec();
}

void EnclosureWidget::updateOptSealedHint()
{
    if (!m_lblOptSealed) return;
    const bool isSealedSel = m_activeIdx >= 0 && m_activeIdx < m_models.size()
                          && isSealed(m_models[m_activeIdx]);
    const double Qts = m_inQts ? m_inQts->value() : 0.0;
    const double Vas = m_inVas ? m_inVas->value() : 0.0;
    constexpr double TARGET_QTC = 0.707;
    if (isSealedSel && Qts > 0.0 && Qts < TARGET_QTC && Vas > 0.0) {
        const double alpha = (TARGET_QTC / Qts) * (TARGET_QTC / Qts) - 1.0;
        const double Vb = Vas / alpha;
        m_lblOptSealed->setText(QString("Closed Qtc 0.707: %1 L").arg(Vb, 0, 'f', 1));
        m_lblOptSealed->setVisible(true);
    } else {
        m_lblOptSealed->setVisible(false);
    }
}

// ── Alignment suggestions ─────────────────────────────────────────

static void applyVolumeToModel(EnclosureWidget *w, BoxModel &m,
                                QDoubleSpinBox *volSpin, double Vb_L)
{
    m.volumeL = Vb_L;
    volSpin->blockSignals(true);
    volSpin->setValue(Vb_L);
    volSpin->blockSignals(false);
    (void)w;
}

void EnclosureWidget::onAlignBessel()   // Qtc = 1/√3 ≈ 0.577
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    auto &m = m_models[m_activeIdx];
    // Align against the driver the simulation actually sees: added cone mass
    // and mounting baked in, N drivers sharing the box (same as recalculate()).
    const BoxModel me = mounting::withMounting(withEffectiveMass(m));
    const double VasEff = me.Vas_L * std::max(1, me.numDrivers);
    constexpr double Qtc = 0.5774;
    if (me.Qts <= 0 || me.Qts >= Qtc) {
        QMessageBox::information(this, "Bessel alignment",
            QString("Requires Qts < %1 (effective Qts = %2).")
            .arg(Qtc).arg(me.Qts, 0, 'f', 3));
        return;
    }
    const double alpha = (Qtc / me.Qts) * (Qtc / me.Qts) - 1.0;
    const double Vb    = VasEff / alpha;
    applyVolumeToModel(this, m, m_volume, Vb);
    recalculate(m_activeIdx); updateModelList(); updatePlot();
}

void EnclosureWidget::onAlignB2()       // Butterworth: Qtc = 1/√2 ≈ 0.707
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    auto &m = m_models[m_activeIdx];
    const BoxModel me = mounting::withMounting(withEffectiveMass(m));
    const double VasEff = me.Vas_L * std::max(1, me.numDrivers);
    constexpr double Qtc = 0.7071;
    if (me.Qts <= 0 || me.Qts >= Qtc) {
        QMessageBox::information(this, "Butterworth alignment",
            QString("Requires Qts < %1 (effective Qts = %2).")
            .arg(Qtc).arg(me.Qts, 0, 'f', 3));
        return;
    }
    const double alpha = (Qtc / me.Qts) * (Qtc / me.Qts) - 1.0;
    const double Vb    = VasEff / alpha;
    applyVolumeToModel(this, m, m_volume, Vb);
    recalculate(m_activeIdx); updateModelList(); updatePlot();
}

void EnclosureWidget::onAlignB4()
{
    // 4th-order Butterworth vented (B4) starting point.
    // Uses α ≈ (0.4/Qts)^2.87, h ≈ (Qts/0.4)^0.32 (fits to Small 1973 tables, QL=7).
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    auto &m = m_models[m_activeIdx];
    const BoxModel me = mounting::withMounting(withEffectiveMass(m));
    const double VasEff = me.Vas_L * std::max(1, me.numDrivers);
    if (me.Qts <= 0 || me.Qts > 0.6 || VasEff <= 0 || me.fs <= 0) {
        QMessageBox::information(this, "B4 vented alignment",
            "B4 alignment requires an effective Qts in approximately the 0.2–0.5 range.");
        return;
    }
    const double ratio = 0.4 / me.Qts;
    const double alpha = std::pow(ratio, 2.87);
    const double h     = std::pow(1.0 / ratio, 0.32);   // h = (Qts/0.4)^0.32
    const double Vb    = VasEff / alpha;
    const double fb    = me.fs * h;

    applyVolumeToModel(this, m, m_volume, Vb);
    m.fb = fb;
    if (m_inFb) { m_inFb->blockSignals(true); m_inFb->setValue(fb); m_inFb->blockSignals(false); }
    recalculate(m_activeIdx); updateModelList(); updatePlot();
}

void EnclosureWidget::onAlignBP4Flat()
{
    // Maximally-flat 4th-order bandpass: pin the rear sealed chamber at
    // Butterworth loading (Qbc = 1/√2) and refine the vented front chamber for
    // the flattest passband. Fills rear volume, front volume and front tuning;
    // the user can tweak any of them afterward.
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    auto &m = m_models[m_activeIdx];

    // Feed the alignment the same effective driver the simulation sees
    // (added cone mass + mounting); pp scales for numDrivers internally.
    const BoxModel me = mounting::withMounting(withEffectiveMass(m));
    const pp::BP4FlatResult res = pp::bp4MaxFlat(me);
    if (!res.ok) {
        QMessageBox::information(this, "BP4 flat alignment",
            QString("Maximally-flat BP4 needs valid driver fs/Vas and Qts < 0.707 "
                    "(effective Qts = %1).").arg(me.Qts, 0, 'f', 3));
        return;
    }

    m.volumeL       = res.Vr_L;
    m.volumeFront_L = res.Vf_L;
    m.fbFront       = res.fbFront;

    auto setSpin = [](QDoubleSpinBox *s, double v) {
        if (!s) return;
        s->blockSignals(true); s->setValue(v); s->blockSignals(false);
    };
    setSpin(m_volume,       res.Vr_L);       // rear sealed chamber
    setSpin(m_volumeFront,  res.Vf_L);       // front vented chamber
    setSpin(m_inFbFront,    res.fbFront);    // front tuning (authoritative)
    setSpin(m_inFb,         res.fbFront);    // Port-tab mirror (BP4 "Front fb:")
    setSpin(m_inFbFrontPort, res.fbFront);   // front-port section mirror

    recalculate(m_activeIdx); updateModelList(); updatePlot();
}

void EnclosureWidget::onAlignBP6Flat()
{
    // Maximally-flat 6th-order bandpass: both chambers pinned to Butterworth
    // loading (Qbc = 1/√2, symmetric Vf = Vr) and the two port tunings refined
    // for the flattest passband (rear low, front high). Fills both volumes and
    // both tunings; the user can tweak any of them afterward.
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    auto &m = m_models[m_activeIdx];

    const BoxModel me = mounting::withMounting(withEffectiveMass(m));
    const pp::BP6FlatResult res = pp::bp6MaxFlat(me);
    if (!res.ok) {
        QMessageBox::information(this, "BP6 flat alignment",
            QString("Maximally-flat BP6 needs valid driver fs/Vas and Qts < 0.707 "
                    "(effective Qts = %1).").arg(me.Qts, 0, 'f', 3));
        return;
    }

    m.volumeL       = res.Vr_L;
    m.volumeFront_L = res.Vf_L;
    m.fb            = res.fbRear;
    m.fbFront       = res.fbFront;

    auto setSpin = [](QDoubleSpinBox *s, double v) {
        if (!s) return;
        s->blockSignals(true); s->setValue(v); s->blockSignals(false);
    };
    setSpin(m_volume,       res.Vr_L);       // rear vented chamber
    setSpin(m_volumeFront,  res.Vf_L);       // front vented chamber
    setSpin(m_inFbRearBp,   res.fbRear);     // rear tuning (authoritative)
    setSpin(m_inFb,         res.fbRear);     // Port-tab mirror (BP6 "fb:" = rear)
    setSpin(m_inFbFront,    res.fbFront);    // front tuning (authoritative)
    setSpin(m_inFbFrontPort, res.fbFront);   // front-port section mirror

    recalculate(m_activeIdx); updateModelList(); updatePlot();
}

void EnclosureWidget::rebuildPortArrangement(bool bp6)
{
    if (!m_portArrangeHost) return;

    // Detach persistent blocks from whatever layout currently holds them.
    QWidget *blocks[] = { m_portColControls, m_portDimsBlock, m_portDiagram,
                          m_portBraceBlock, m_portColResults, m_frontPortSection };
    for (QWidget *b : blocks) if (b) b->setParent(nullptr);

    // Delete the old host layout (and any transient wrapper widgets it owned).
    if (QLayout *old = m_portArrangeHost->layout()) {
        QLayoutItem *it;
        while ((it = old->takeAt(0)) != nullptr) {
            if (QWidget *w = it->widget()) w->deleteLater();  // transient wrappers only (blocks already detached)
            delete it;
        }
        delete old;
    }

    auto mkVDiv = [] {
        auto *d = new QFrame;
        d->setFrameShape(QFrame::VLine);
        d->setStyleSheet(themed("color:%border%; background:%border%; max-width:1px;"));
        return d;
    };

    if (bp6) {
        // REAR (inputs then results) | diagram | FRONT
        auto *row = new QHBoxLayout(m_portArrangeHost);
        row->setContentsMargins(0,0,0,0); row->setSpacing(6);
        auto *left = new QWidget; auto *lv = new QVBoxLayout(left);
        lv->setContentsMargins(0,0,0,0); lv->setSpacing(6);
        // Inline "REAR PORT" header mirrors the front section's "FRONT PORT"
        // header so the two columns start at the same level (the outer
        // m_portSectionHdr is suppressed for BP6).
        auto *rearHdr = new QLabel("REAR PORT");
        rearHdr->setStyleSheet(themed(
            "font-family:'IBM Plex Sans',sans-serif; font-weight:700;"
            "font-size:8pt; color:#94A3B8; letter-spacing:2px; padding:4px 0 2px 0;"));
        lv->addWidget(rearHdr);
        if (m_portColControls) lv->addWidget(m_portColControls);
        if (m_portDimsBlock)   lv->addWidget(m_portDimsBlock);
        if (m_portBraceBlock)  lv->addWidget(m_portBraceBlock);
        if (m_portColResults)  lv->addWidget(m_portColResults);
        lv->addStretch();
        row->addWidget(left, 0, Qt::AlignTop);
        row->addWidget(mkVDiv());
        if (m_portDiagram) {
            // Fixed, roughly-square middle column for the chamber illustration.
            m_portDiagram->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            m_portDiagram->setFixedWidth(240);
            m_portDiagram->setMinimumHeight(220);
            row->addWidget(m_portDiagram, 0, Qt::AlignTop); // no stretch — middle column stays fixed
        }
        row->addWidget(mkVDiv());
        if (m_frontPortSection) { m_frontPortSection->setVisible(true); row->addWidget(m_frontPortSection, 0, Qt::AlignTop); }
    } else {
        // Standard (vented/BP4/sealed): [controls] | [dims/diagram/brace] | [results]
        auto *cols = new QHBoxLayout(m_portArrangeHost);
        cols->setContentsMargins(0,0,0,0); cols->setSpacing(0);
        if (m_portColControls) cols->addWidget(m_portColControls);
        cols->addWidget(mkVDiv()); cols->addSpacing(6);
        auto *mid = new QWidget; auto *mv = new QVBoxLayout(mid);
        mv->setContentsMargins(0,0,0,0); mv->setSpacing(0);
        if (m_portDimsBlock)  mv->addWidget(m_portDimsBlock);
        if (m_portDiagram) {
            // Restore the default landscape sizing for the vented port cross-section.
            m_portDiagram->setMinimumWidth(0);
            m_portDiagram->setMaximumWidth(QWIDGETSIZE_MAX);
            m_portDiagram->setMinimumHeight(120);
            m_portDiagram->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            mv->addWidget(m_portDiagram);
        }
        if (m_portBraceBlock) mv->addWidget(m_portBraceBlock);
        mv->addStretch();
        cols->addWidget(mid);
        cols->addSpacing(6); cols->addWidget(mkVDiv()); cols->addSpacing(6);
        if (m_portColResults) cols->addWidget(m_portColResults);
        cols->addStretch();
        if (m_frontPortSection) m_frontPortSection->setVisible(false);
    }
}

void EnclosureWidget::onPortShapeChanged(int index)
{
    if (m_portDiamRow)  m_portDiamRow ->setVisible(index == 0);
    if (m_portRectRows) m_portRectRows->setVisible(index == 1);
    if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
        m_models[m_activeIdx].portShape = index;
    updatePortLength();
    // Vol-in-box display only makes sense for round (we have insertion depth there)
    if (m_portVolDisplLbl) m_portVolDisplLbl->setVisible(index == 0);
}

void EnclosureWidget::updatePortGroup()
{
    const bool ported = (m_activeIdx >= 0 && m_activeIdx < m_models.size())
                        && isPorted(m_models[m_activeIdx]);
    if (m_paramTabs) {
        m_paramTabs->setTabEnabled(2, ported);
        if (!ported && m_paramTabs->currentIndex() == 2)
            m_paramTabs->setCurrentIndex(0);
    }
    if (m_plotTabs) {
        m_plotTabs->setTabEnabled(4, ported);
        if (!ported && m_plotTabs->currentIndex() == 4)
            m_plotTabs->setCurrentIndex(0);
    }
    updatePortLength();
}

// The selected enclosure, drawn to scale: dimensioned and with its findings on
// the Chambers tab, as a plain section beside the port controls.
void EnclosureWidget::updateEnclosureDiagram()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) {
        if (m_encDiagram)  m_encDiagram->setDraw(nullptr);
        if (m_portDiagram) m_portDiagram->setDraw(nullptr);
        return;
    }
    const BoxModel diag = m_models[m_activeIdx];      // copy for the draw callbacks
    EnclosureDrawOptions full, section;
    full.accent    = section.accent = diag.color;
    section.detail = EnclosureDrawOptions::Detail::Section;
    if (m_encDiagram)
        m_encDiagram->setDraw([diag, full](DiagramPainter &d){ drawEnclosure(d, diag, full); });
    if (m_portDiagram)
        m_portDiagram->setDraw([diag, section](DiagramPainter &d){ drawEnclosure(d, diag, section); });
}

void EnclosureWidget::updatePortLength()
{
    auto clearOut = [this]{
        if (m_portLenLbl)      m_portLenLbl     ->setText("–");
        if (m_portLenEachLbl)  { m_portLenEachLbl->setText("–"); m_portLenEachLbl->setVisible(false); }
        if (m_portLenEachRowLbl) m_portLenEachRowLbl->setVisible(false);
        if (m_portAreaLbl)     m_portAreaLbl    ->setText("–");
        if (m_portSurfAreaLbl) m_portSurfAreaLbl->setText("–");
        if (m_portVolInnerLbl) m_portVolInnerLbl->setText("–");
        if (m_portVolDisplLbl) m_portVolDisplLbl->setText("–");
    };

    updateEnclosureDiagram();
    if (!m_portLenLbl) return;
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) { clearOut(); return; }
    const auto &m = m_models[m_activeIdx];

    // For BP4, use front-chamber tuning with existing rear-port geometry controls
    if (isBP4(m)) {
        if (m.volumeFront_L <= 0 || m.fbFront <= 0) { clearOut(); return; }
    } else if (!isVented(m) && !isBP6(m)) {
        clearOut(); return;
    } else if (m.volumeL <= 0 || m.fb <= 0) {
        clearOut(); return;
    }

    // Effective tuning & volume: for BP4 use front chamber, others use rear/main
    const double calcVb = isBP4(m) ? m.volumeFront_L : m.volumeL;
    const double calcFb = isBP4(m) ? m.fbFront        : m.fb;

    const int N = std::max(1, m.numPorts);

    // Per-port cross-sectional area and equivalent diameter
    double Ap, De;
    if (m.portShape == 0) {
        // Round port: use inner diameter
        const double Dp = m_inPortDiam ? m_inPortDiam->value() / 1000.0 : 0.075;
        Ap = PI * (Dp / 2.0) * (Dp / 2.0);
        De = Dp;
    } else {
        const double W = m_inPortW ? m_inPortW->value() / 1000.0 : 0.1;
        const double H = m_inPortH ? m_inPortH->value() / 1000.0 : 0.05;
        Ap = W * H;
        De = 2.0 * std::sqrt(Ap / PI);
    }

    if (m_portAreaLbl)
        m_portAreaLbl->setText(QString("%1 cm²").arg(Ap * 1e4, 0, 'f', 1));

    // Acoustic mass and required physical port length
    const double Vb      = calcVb * 1e-3;
    const double Cab     = Vb / (RHO * g_C * g_C);
    const double omega_b = 2.0 * PI * calcFb;
    const double Map_total = 1.0 / (omega_b * omega_b * Cab);

    const double Lp_eff = N * Map_total * Ap / RHO;  // acoustic effective length = Lp + endCorr

    // End correction (total, both ends)
    // Round port: interpolate between outer-flanged/inner-unflanged (0% insert, 0.732·De)
    // and both-flanged/shared-wall (100% insert, 0.8216·De).
    // Two-pass: use the 0%-insertion Lp estimate to resolve the insertion ratio without
    // a circular dependency.
    // Rect port: depends on shared-wall count (portWalls).
    double endCorr;
    if (m.portShape == 0) {
        const double endCorr0   = 0.732  * De;   // outer flanged, inner unflanged
        const double endCorr100 = 0.8216 * De;   // both flanged (shared wall)
        const double Lp_base    = Lp_eff - endCorr0;
        const double insertM    = m.portInsertDepth_mm / 1000.0;
        const double r          = (Lp_base > 0) ? std::clamp(insertM / Lp_base, 0.0, 1.0) : 0.0;
        endCorr = endCorr0 + (endCorr100 - endCorr0) * r;
    } else {
        static constexpr double kEndCorr[] = { 0.732, 0.8216, 0.8730, 0.8860 };
        endCorr = kEndCorr[std::clamp(m.portWalls, 0, 3)] * De;
    }

    const double Lp = Lp_eff - endCorr;

    // Clamp "extends into box" spinbox maximum to the computed port length
    if (m_inPortInsert) {
        const double Lp_mm_max = Lp > 0 ? Lp * 1000.0 : 0.0;
        m_inPortInsert->blockSignals(true);
        m_inPortInsert->setMaximum(Lp_mm_max);
        if (m_inPortInsert->value() > Lp_mm_max)
            m_inPortInsert->setValue(Lp_mm_max);
        m_inPortInsert->blockSignals(false);
        // Sync slider to new value/range
        if (m_portInsertSlider) {
            const double v = m_inPortInsert->value();
            const int pct = Lp_mm_max > 0 ? qRound(v / Lp_mm_max * 100.0) : 0;
            m_portInsertSlider->blockSignals(true);
            m_portInsertSlider->setValue(pct);
            m_portInsertSlider->blockSignals(false);
            if (m_portInsertPctLbl) m_portInsertPctLbl->setText(QString("%1%").arg(pct));
        }
        // Keep model in sync if value was clamped
        if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
            m_models[m_activeIdx].portInsertDepth_mm = m_inPortInsert->value();
    }

    // ── Inner lateral surface area (per port + optional extra) ──────
    if (m_portSurfAreaLbl && Lp > 0) {
        double surfArea;
        if (m.portShape == 0) {
            const double Dp = m_inPortDiam ? m_inPortDiam->value() / 1000.0 : 0.075;
            surfArea = PI * Dp * Lp;  // π·D·L per port
        } else {
            const double W = m_inPortW ? m_inPortW->value() / 1000.0 : 0.1;
            const double H = m_inPortH ? m_inPortH->value() / 1000.0 : 0.05;
            surfArea = 2.0 * (W + H) * Lp;  // perimeter·L per port
        }
        double total_cm2 = surfArea * 1e4 + m.portExtraSurfArea_cm2;
        QString txt = QString("%1 cm²").arg(total_cm2, 0, 'f', 1);
        if (m.portExtraSurfArea_cm2 > 0)
            txt += QString(" (+%1)").arg(m.portExtraSurfArea_cm2, 0, 'f', 1);
        m_portSurfAreaLbl->setText(txt);
    } else if (m_portSurfAreaLbl) {
        m_portSurfAreaLbl->setText("–");
    }

    // ── Port air volume (bore × length, all ports combined) ──────
    if (m_portVolInnerLbl && Lp > 0) {
        const double V_air_L = N * Ap * Lp * 1000.0;  // m³ → litres
        m_portVolInnerLbl->setText(QString("%1 L").arg(V_air_L, 0, 'f', 3));
    } else if (m_portVolInnerLbl) {
        m_portVolInnerLbl->setText("–");
    }

    // ── Volume displaced inside box (round port only) ────────────
    if (m_portVolDisplLbl) {
        if (m.portShape == 0) {
            const double r_inner = (m_inPortDiam ? m_inPortDiam->value() : 75.0) / 2000.0; // m
            const double t       = m.portWallThick_mm / 1000.0;
            const double r_outer = r_inner + t;
            const double insertM = m.portInsertDepth_mm / 1000.0;
            const double V_L = N * PI * r_outer * r_outer * insertM * 1000.0;  // m³ → litres
            m_portVolDisplLbl->setText(insertM > 0.0
                ? QString("%1 L").arg(V_L, 0, 'f', 3)
                : "0 L");
            m_portVolDisplLbl->setVisible(true);
        } else {
            m_portVolDisplLbl->setText("–");
            m_portVolDisplLbl->setVisible(false);
        }
    }

    // ── Port length display ──────────────────────────────────────
    // The "(per port)" row only exists with several ports; for a single
    // port it is hidden rather than showing a dash.
    const bool perPortRow = (Lp > 0 && N > 1);
    if (m_portLenEachLbl)    m_portLenEachLbl   ->setVisible(perPortRow);
    if (m_portLenEachRowLbl) m_portLenEachRowLbl->setVisible(perPortRow);
    if (Lp <= 0) {
        m_portLenLbl->setText("<span style='color:#c0392b;'>Dimensions too large</span>");
        if (m_portLenEachLbl) m_portLenEachLbl->setText("–");
    } else {
        const double Lp_mm = Lp * 1000.0;
        m_portLenLbl->setText(QString("<b>%1 mm</b>").arg(Lp_mm, 0, 'f', 0));
        if (m_portLenEachLbl && N > 1)
            m_portLenEachLbl->setText(QString("%1 mm each").arg(Lp_mm, 0, 'f', 0));
    }

    // ── 2nd pipe harmonic ────────────────────────────────────────
    // f₂H = c / Lp_eff  (open–open tube, 2nd resonance mode)
    if (m_portF2HLbl) {
        if (Lp_eff > 0) {
            const double f2h = g_C / Lp_eff;
            m_portF2HLbl->setText(QString("%1 Hz").arg(f2h, 0, 'f', 1));
            // Store on the model so the SPL plot can mark it
            if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
                m_models[m_activeIdx].portF2H = f2h;
        } else {
            m_portF2HLbl->setText("–");
            if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
                m_models[m_activeIdx].portF2H = 0.0;
        }
    }

    // ── BP6 front port length ────────────────────────────────────
    if (isBP6(m) && m_portFrontLenLbl) {
        auto clearFront = [this] {
            if (m_portFrontLenLbl)     m_portFrontLenLbl    ->setText("–");
            if (m_portFrontAreaLbl)    m_portFrontAreaLbl   ->setText("–");
            if (m_portFrontSurfAreaLbl) m_portFrontSurfAreaLbl->setText("–");
            if (m_portFrontVolDisplLbl) m_portFrontVolDisplLbl->setText("–");
            if (m_portFrontVolInnerLbl) m_portFrontVolInnerLbl->setText("–");
            if (m_portFrontLenEachLbl)  m_portFrontLenEachLbl ->setText("–");
            if (m_portFrontF2HLbl)      m_portFrontF2HLbl     ->setText("–");
        };
        if (m.volumeFront_L <= 0 || m.fbFront <= 0) { clearFront(); return; }

        const int Nf = std::max(1, m.numPortsFront);
        double Apf, Def;
        if (m.portFrontShape == 0) {
            const double Dp = m_inPortFrontDiam ? m_inPortFrontDiam->value() / 1000.0 : 0.075;
            Apf = PI * (Dp / 2.0) * (Dp / 2.0);
            Def = Dp;
        } else {
            const double Wf = m_inPortFrontW ? m_inPortFrontW->value() / 1000.0 : 0.1;
            const double Hf = m_inPortFrontH ? m_inPortFrontH->value() / 1000.0 : 0.05;
            Apf = Wf * Hf;
            Def = 2.0 * std::sqrt(Apf / PI);
        }
        if (m_portFrontAreaLbl)
            m_portFrontAreaLbl->setText(QString("%1 cm²").arg(Apf * 1e4, 0, 'f', 1));

        const double VbF      = m.volumeFront_L * 1e-3;
        const double CabF     = VbF / (RHO * g_C * g_C);
        const double omegaF   = 2.0 * PI * m.fbFront;
        const double Map_totF = 1.0 / (omegaF * omegaF * CabF);
        const double Lp_effF  = Nf * Map_totF * Apf / RHO;

        // End correction — same interpolation logic as rear port
        double endCorrF;
        if (m.portFrontShape == 0) {
            const double ec0    = 0.732  * Def;
            const double ec100  = 0.8216 * Def;
            const double Lp_base = Lp_effF - ec0;
            const double insertM = m.portFrontInsertDepth_mm / 1000.0;
            const double r = (Lp_base > 0) ? std::clamp(insertM / Lp_base, 0.0, 1.0) : 0.0;
            endCorrF = ec0 + (ec100 - ec0) * r;
        } else {
            static constexpr double kEC[] = { 0.732, 0.8216, 0.8730, 0.8860 };
            endCorrF = kEC[std::clamp(m.portFrontWalls, 0, 3)] * Def;
        }
        const double LpF = Lp_effF - endCorrF;

        // Front port air volume (bore × length, all front ports).
        if (m_portFrontVolInnerLbl) {
            if (LpF > 0)
                m_portFrontVolInnerLbl->setText(QString("%1 L").arg(Nf * Apf * LpF * 1000.0, 0, 'f', 3));
            else
                m_portFrontVolInnerLbl->setText("–");
        }
        // Front per-port length.
        if (m_portFrontLenEachLbl) {
            if (LpF > 0 && Nf > 1)
                m_portFrontLenEachLbl->setText(QString("%1 mm each").arg(LpF * 1000.0, 0, 'f', 0));
            else
                m_portFrontLenEachLbl->setText("–");
        }
        // Front 2nd pipe harmonic: f2H = c / Lp_eff.
        if (m_portFrontF2HLbl) {
            if (Lp_effF > 0)
                m_portFrontF2HLbl->setText(QString("%1 Hz").arg(g_C / Lp_effF, 0, 'f', 1));
            else
                m_portFrontF2HLbl->setText("–");
        }

        // Clamp insert spinbox max to computed length
        if (m_inPortFrontInsert) {
            const double maxMm = LpF > 0 ? LpF * 1000.0 : 0.0;
            m_inPortFrontInsert->blockSignals(true);
            m_inPortFrontInsert->setMaximum(maxMm);
            if (m_inPortFrontInsert->value() > maxMm)
                m_inPortFrontInsert->setValue(maxMm);
            m_inPortFrontInsert->blockSignals(false);
            if (m_portFrontInsertSlider) {
                const double v = m_inPortFrontInsert->value();
                const int pct = maxMm > 0 ? qRound(v / maxMm * 100.0) : 0;
                m_portFrontInsertSlider->blockSignals(true);
                m_portFrontInsertSlider->setValue(pct);
                m_portFrontInsertSlider->blockSignals(false);
                if (m_portFrontInsertPctLbl) m_portFrontInsertPctLbl->setText(QString("%1%").arg(pct));
            }
            if (m_activeIdx >= 0 && m_activeIdx < m_models.size())
                m_models[m_activeIdx].portFrontInsertDepth_mm = m_inPortFrontInsert->value();
        }

        // Inner surface area + bracing
        if (m_portFrontSurfAreaLbl && LpF > 0) {
            double surfArea;
            if (m.portFrontShape == 0) {
                const double Dp = m_inPortFrontDiam ? m_inPortFrontDiam->value() / 1000.0 : 0.075;
                surfArea = PI * Dp * LpF;
            } else {
                const double Wf = m_inPortFrontW ? m_inPortFrontW->value() / 1000.0 : 0.1;
                const double Hf = m_inPortFrontH ? m_inPortFrontH->value() / 1000.0 : 0.05;
                surfArea = 2.0 * (Wf + Hf) * LpF;
            }
            const double total_cm2 = surfArea * 1e4 + m.portFrontExtraSurfArea_cm2;
            QString txt = QString("%1 cm²").arg(total_cm2, 0, 'f', 1);
            if (m.portFrontExtraSurfArea_cm2 > 0)
                txt += QString(" (+%1)").arg(m.portFrontExtraSurfArea_cm2, 0, 'f', 1);
            m_portFrontSurfAreaLbl->setText(txt);
        } else if (m_portFrontSurfAreaLbl) {
            m_portFrontSurfAreaLbl->setText("–");
        }

        // Vol displaced in box (round only, insert depth)
        if (m_portFrontVolDisplLbl) {
            if (m.portFrontShape == 0) {
                const double r_inner = (m_inPortFrontDiam ? m_inPortFrontDiam->value() : 75.0) / 2000.0;
                const double t       = m.portFrontWallThick_mm / 1000.0;   // tube displaces its outer volume
                const double r_outer = r_inner + t;
                const double insertM = m.portFrontInsertDepth_mm / 1000.0;
                const double V_L = Nf * PI * r_outer * r_outer * insertM * 1000.0;
                m_portFrontVolDisplLbl->setText(insertM > 0.0
                    ? QString("%1 L").arg(V_L, 0, 'f', 3) : "0 L");
                m_portFrontVolDisplLbl->setVisible(true);
            } else {
                m_portFrontVolDisplLbl->setText("–");
                m_portFrontVolDisplLbl->setVisible(false);
            }
        }

        if (LpF <= 0)
            m_portFrontLenLbl->setText("<span style='color:#c0392b;'>Too large</span>");
        else
            m_portFrontLenLbl->setText(QString("<b>%1 mm</b>").arg(LpF * 1000.0, 0, 'f', 0));
    } else if (m_portFrontLenLbl) {
        m_portFrontLenLbl->setText("–");
        if (m_portFrontAreaLbl)    m_portFrontAreaLbl   ->setText("–");
        if (m_portFrontSurfAreaLbl) m_portFrontSurfAreaLbl->setText("–");
        if (m_portFrontVolDisplLbl) m_portFrontVolDisplLbl->setText("–");
        if (m_portFrontVolInnerLbl) m_portFrontVolInnerLbl->setText("–");
        if (m_portFrontLenEachLbl)  m_portFrontLenEachLbl ->setText("–");
        if (m_portFrontF2HLbl)      m_portFrontF2HLbl     ->setText("–");
    }
}

void EnclosureWidget::onParamChanged()
{
    if (m_updating) return;
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) return;
    refreshLineShapeRows();   // mounting/shape-dependent TL rows follow every change

    auto &model = m_models[m_activeIdx];
    model.fs      = m_inFs->value();
    model.Vas_L   = m_inVas->value();
    model.Qts     = m_inQts->value();
    model.Qes     = m_inQes->value();
    model.volumeL = m_volume->value();
    if (m_boxW) model.boxWidth_mm  = m_boxW->value();
    if (m_boxH) model.boxHeight_mm = m_boxH->value();
    if (m_boxD) model.boxDepth_mm  = m_boxD->value();
    model.Qms     = m_dpQms->value();
    model.Re      = m_dpRe->value();
    model.mms_g   = m_dpMms->value();
    model.BL      = m_dpBL->value();
    model.Sd_cm2  = m_dpSd->value();
    // For BP modes fb/QL come from Chambers tab; Port tab fb/QL only used for vented
    if (!isBandpass(model)) {
        if (m_inFb) model.fb = m_inFb->value();
        if (m_inQL) model.QL = m_inQL->value();
    }
    // BP6: rear port tuning from dedicated Chambers tab spinboxes
    if (isBP6(model)) {
        if (m_inFbRearBp) model.fb = m_inFbRearBp->value();
        if (m_inQLRearBp) model.QL = m_inQLRearBp->value();
    }
    if (m_volumeFront) model.volumeFront_L = m_volumeFront->value();
    if (m_inFbFront)   model.fbFront       = m_inFbFront->value();
    if (m_inQLFront)   model.QLFront       = m_inQLFront->value();
    if (m_portShape)  model.portShape  = m_portShape->currentIndex();
    if (m_portFlare)  model.portFlare  = m_portFlare->currentIndex();
    if (m_portWalls)  model.portWalls  = m_portWalls->currentIndex();
    if (m_numPorts)   model.numPorts   = m_numPorts->value();
    if (m_numDrivers) model.numDrivers = m_numDrivers->value();
    if (m_mounting)   model.mounting   = m_mounting->currentIndex() == 1
                                             ? BoxModel::Mounting::Isobaric
                                             : BoxModel::Mounting::Normal;
    if (m_wiringGroup) model.wiringMode = static_cast<BoxModel::WiringMode>(m_wiringGroup->checkedId());
    // portWidth_mm stores round diameter (shape=0) OR rectangular width (shape=1)
    if (model.portShape == 0 && m_inPortDiam)
        model.portWidth_mm  = m_inPortDiam->value();
    else if (model.portShape == 1 && m_inPortW)
        model.portWidth_mm  = m_inPortW->value();
    if (m_inPortH)         model.portHeight_mm      = m_inPortH->value();
    if (m_inPortWallThick)  model.portWallThick_mm        = m_inPortWallThick->value();
    if (m_inPortInsert)     model.portInsertDepth_mm      = m_inPortInsert->value();
    if (m_inPortBraceSurf)  model.portExtraSurfArea_cm2   = m_inPortBraceSurf->value();
    if (m_lineLength)    model.lineLength_cm        = m_lineLength->value() * 100.0;  // m → cm
    if (m_lineShape)     model.lineShape            = m_lineShape->currentIndex();
    if (m_lineDiameter)  model.lineDiameter_mm      = m_lineDiameter->value();
    if (m_lineW)         model.lineWidth_mm         = m_lineW->value();
    if (m_lineH)         model.lineHeight_mm        = m_lineH->value();
    if (m_lineMouth)     model.lineMouthDiameter_mm = m_lineMouth->value();
    if (m_lineMouthW)    model.lineMouthWidth_mm    = m_lineMouthW->value();
    if (m_lineMouthH)    model.lineMouthHeight_mm   = m_lineMouthH->value();
    if (m_lineStuffing)  model.lineStuffing_kgm3    = m_lineStuffing->value();
    if (m_lineOffset)    model.lineDriverOffset_pct = m_lineOffset->value();
    if (m_lineOffset2)   model.lineDriver2Offset_pct = m_lineOffset2->value();
    if (isTL(model) && model.mounting == BoxModel::Mounting::Isobaric && m_lineEndDual) {
        // Radio trio governs the far end for an isobaric TL.
        model.lineDualDriver = m_lineEndDual->isChecked() ? 1 : 0;
        model.lineClosedEnd  = (m_lineEndClosed->isChecked()
                                || m_lineEndDual->isChecked()) ? 1 : 0;
    } else {
        model.lineDualDriver = 0;
        if (m_lineClosedChk) model.lineClosedEnd = m_lineClosedChk->isChecked() ? 1 : 0;
    }
    if (m_lineFlipChk)   model.lineDualFlip = m_lineFlipChk->isChecked() ? 1 : 0;
    if (m_inAddedMass)      model.addedMass_g             = m_inAddedMass->value();
    if (m_hpfOrder)         model.hpfOrder                = m_hpfOrder->currentIndex() * 2;
    if (m_hpfFreq)          model.hpfFreq                 = m_hpfFreq->value();
    // BP6 front port geometry
    if (isBP6(model)) {
        if (m_portFrontShape) model.portFrontShape = m_portFrontShape->currentIndex();
        if (m_portFrontFlare) model.portFrontFlare = m_portFrontFlare->currentIndex();
        if (m_portFrontWalls) model.portFrontWalls = m_portFrontWalls->currentIndex();
        if (m_numPortsFront)  model.numPortsFront  = m_numPortsFront->value();
        if (model.portFrontShape == 0 && m_inPortFrontDiam)
            model.portFrontWidth_mm  = m_inPortFrontDiam->value();
        else if (model.portFrontShape == 1 && m_inPortFrontW)
            model.portFrontWidth_mm  = m_inPortFrontW->value();
        if (m_inPortFrontH)         model.portFrontHeight_mm        = m_inPortFrontH->value();
        if (m_inPortFrontWallThick) model.portFrontWallThick_mm     = m_inPortFrontWallThick->value();
        if (m_inPortFrontInsert)    model.portFrontInsertDepth_mm   = m_inPortFrontInsert->value();
        if (m_inPortFrontBraceSurf) model.portFrontExtraSurfArea_cm2 = m_inPortFrontBraceSurf->value();
    }

    // Update the "→ fs ≈ X Hz" hint next to the added-mass spinbox
    if (m_addedMassEffLbl) {
        if (model.addedMass_g > 0.0 && model.mms_g > 0.0 && model.fs > 0.0) {
            const double r  = (model.mms_g + model.addedMass_g) / model.mms_g;
            const double fe = model.fs / std::sqrt(r);
            m_addedMassEffLbl->setText(
                QString("→ fₛ ≈ %1 Hz, mₘₛ ≈ %2 g")
                    .arg(fe, 0, 'f', 2)
                    .arg(model.mms_g + model.addedMass_g, 0, 'f', 2));
            m_addedMassEffLbl->setVisible(true);
        } else {
            m_addedMassEffLbl->setVisible(false);
        }
    }

    refreshAutoName(m_activeIdx);
    updateOptSealedHint();
    updatePortLength();
    recalculate(m_activeIdx);
    updateModelList();
    updatePlot();
}

void EnclosureWidget::loadModelIntoFields(int index)
{
    if (index < 0 || index >= m_models.size()) { clearFields(); return; }

    lockTsFields();
    m_updating = true;
    const auto &model = m_models[index];

    m_inFs ->setValue(model.fs);
    m_inVas->setValue(model.Vas_L);
    m_inQts->setValue(model.Qts);
    m_inQes->setValue(model.Qes);
    m_volume->setValue(model.volumeL);
    if (m_boxW) m_boxW->setValue(model.boxWidth_mm);
    if (m_boxH) m_boxH->setValue(model.boxHeight_mm);
    if (m_boxD) m_boxD->setValue(model.boxDepth_mm);

    m_dpQms->setValue(model.Qms);
    m_dpRe ->setValue(model.Re);
    m_dpMms->setValue(model.mms_g);
    m_dpBL ->setValue(model.BL);
    m_dpSd ->setValue(model.Sd_cm2);

    if (m_inAddedMass) {
        m_inAddedMass->blockSignals(true);
        m_inAddedMass->setValue(model.addedMass_g);
        m_inAddedMass->blockSignals(false);
    }
    if (m_hpfOrder) {
        m_hpfOrder->blockSignals(true);
        m_hpfOrder->setCurrentIndex(model.hpfOrder / 2);   // 0/2/4 -> 0/1/2
        m_hpfOrder->blockSignals(false);
    }
    if (m_hpfFreq) {
        m_hpfFreq->blockSignals(true);
        m_hpfFreq->setValue(model.hpfFreq);
        m_hpfFreq->setEnabled(model.hpfOrder >= 2);
        m_hpfFreq->blockSignals(false);
    }
    if (m_addedMassEffLbl) {
        if (model.addedMass_g > 0.0 && model.mms_g > 0.0 && model.fs > 0.0) {
            const double r  = (model.mms_g + model.addedMass_g) / model.mms_g;
            const double fe = model.fs / std::sqrt(r);
            m_addedMassEffLbl->setText(
                QString("→ fₛ ≈ %1 Hz, mₘₛ ≈ %2 g")
                    .arg(fe, 0, 'f', 2)
                    .arg(model.mms_g + model.addedMass_g, 0, 'f', 2));
            m_addedMassEffLbl->setVisible(true);
        } else {
            m_addedMassEffLbl->setVisible(false);
        }
    }

    // Enclosure type + ported inputs
    if (m_encType) {
        m_encType->blockSignals(true);
        // Combo order: Sealed(0), Vented(1), BP4(2), BP6(3), IB(4), TL(5)
        // EncType enum: Sealed=0, Vented=1, IB=2, Bandpass4=3, Bandpass6=4, TL=5
        static const int kTypeToCombo[] = { 0, 1, 4, 2, 3, 5 };
        m_encType->setCurrentIndex(kTypeToCombo[std::clamp(static_cast<int>(model.encType), 0, 5)]);
        m_encType->blockSignals(false);
    }
    if (m_lineLength)    m_lineLength  ->setValue(model.lineLength_cm / 100.0);  // cm → m
    if (m_lineShape) {
        m_lineShape->blockSignals(true);
        m_lineShape->setCurrentIndex(model.lineShape == 1 ? 1 : 0);
        m_lineShape->blockSignals(false);
    }
    if (m_lineDiameter)  m_lineDiameter->setValue(model.lineDiameter_mm);
    if (m_lineW)         m_lineW       ->setValue(model.lineWidth_mm);
    if (m_lineH)         m_lineH       ->setValue(model.lineHeight_mm);
    if (m_lineMouth)     m_lineMouth   ->setValue(model.lineMouthDiameter_mm);
    if (m_lineMouthW)    m_lineMouthW  ->setValue(model.lineMouthWidth_mm);
    if (m_lineMouthH)    m_lineMouthH  ->setValue(model.lineMouthHeight_mm);
    if (m_lineStuffing)  m_lineStuffing->setValue(model.lineStuffing_kgm3);
    if (m_lineOffset)    m_lineOffset  ->setValue(model.lineDriverOffset_pct);
    if (m_lineClosedChk) {
        m_lineClosedChk->blockSignals(true);
        m_lineClosedChk->setChecked(model.lineClosedEnd != 0);
        m_lineClosedChk->blockSignals(false);
    }
    if (m_lineEndOpen && m_lineEndClosed && m_lineEndDual) {
        for (auto *rb : {m_lineEndOpen, m_lineEndClosed, m_lineEndDual})
            rb->blockSignals(true);
        (model.lineDualDriver          ? m_lineEndDual
         : model.lineClosedEnd         ? m_lineEndClosed
                                       : m_lineEndOpen)->setChecked(true);
        for (auto *rb : {m_lineEndOpen, m_lineEndClosed, m_lineEndDual})
            rb->blockSignals(false);
    }
    if (m_lineOffset2)   m_lineOffset2 ->setValue(model.lineDriver2Offset_pct);
    if (m_lineFlipChk) {
        m_lineFlipChk->blockSignals(true);
        m_lineFlipChk->setChecked(model.lineDualFlip != 0);
        m_lineFlipChk->blockSignals(false);
    }
    {
        const bool ib     = isIB(model);
        const bool tl     = isTL(model);
        const bool bp     = isBandpass(model);
        const bool bp4    = isBP4(model);
        const bool bp6    = isBP6(model);
        const bool vented = isVented(model);
        const bool ported = isPorted(model);
        if (m_volLabel) {
            m_volLabel->setVisible(!ib && !tl);
            if (bp4)      m_volLabel->setText("REAR (sealed)");
            else if (bp6) m_volLabel->setText("REAR");
            else          m_volLabel->setText("BOX VOL");
        }
        if (m_volume)   m_volume  ->setVisible(!ib && !tl);
        if (m_boxDimsLabel) m_boxDimsLabel->setVisible(!ib && !tl);
        if (m_boxDimsRow)   m_boxDimsRow  ->setVisible(!ib && !tl);
        if (m_lineLenLabel)   m_lineLenLabel  ->setVisible(tl);
        if (m_lineLength)     m_lineLength    ->setVisible(tl);
        if (m_lineMouthLabel) m_lineMouthLabel->setVisible(tl);
        if (m_lineMouth)      m_lineMouth     ->setVisible(tl);
        if (m_lineStuffLabel)  m_lineStuffLabel ->setVisible(tl);
        if (m_lineStuffing)    m_lineStuffing   ->setVisible(tl);
        if (m_lineOffsetLabel) m_lineOffsetLabel->setVisible(tl);
        if (m_lineOffset)      m_lineOffset     ->setVisible(tl);
        if (m_lineClosedChk)   m_lineClosedChk  ->setVisible(tl);
        refreshLineShapeRows();
        if (m_volFrontLabel) {
            m_volFrontLabel->setVisible(bp);
            m_volFrontLabel->setText(bp6 ? "FRONT VOL" : "FRONT VOL (ported)");
        }
        if (m_volumeFront)   m_volumeFront  ->setVisible(bp);
        if (m_fbFrontLabel)  m_fbFrontLabel ->setVisible(bp);
        if (m_inFbFront)     m_inFbFront    ->setVisible(bp);
        if (m_qlFrontLabel)  m_qlFrontLabel ->setVisible(bp);
        if (m_inQLFront)     m_inQLFront    ->setVisible(bp);
        if (m_ibInfinityLbl) m_ibInfinityLbl->setVisible(ib);
        // Rear port tuning in Chambers tab (BP6 only)
        if (m_fbRearBpLabel) m_fbRearBpLabel->setVisible(bp6);
        if (m_inFbRearBp)    m_inFbRearBp   ->setVisible(bp6);
        if (m_qlRearBpLabel) m_qlRearBpLabel->setVisible(bp6);
        if (m_inQLRearBp)    m_inQLRearBp   ->setVisible(bp6);
        // Port tab: show fb/QL for all ported modes; label reflects which port
        if (m_portFbLabel) { m_portFbLabel->setVisible(ported);
            m_portFbLabel->setText(bp4 ? "Front fb:" : bp6 ? "Rear fb:" : "fb:"); }
        if (m_inFb)        m_inFb->setVisible(ported);
        if (m_portQLLabel) { m_portQLLabel->setVisible(ported);
            m_portQLLabel->setText(bp4 ? "Front QL:" : bp6 ? "Rear QL:" : "QL:"); }
        if (m_inQL)        m_inQL->setVisible(ported);
        // Chambers tab: vented fb/QL only for vented mode
        if (m_chambersFbLabel) m_chambersFbLabel->setVisible(vented);
        if (m_chambersFb)      m_chambersFb     ->setVisible(vented);
        if (m_chambersQLLabel) m_chambersQLLabel->setVisible(vented);
        if (m_chambersQL)      m_chambersQL     ->setVisible(vented);
        // Port tab section header and front port section
        if (m_portSectionHdr) {
            m_portSectionHdr->setVisible(bp4);   // BP6 uses inline per-column headers
            if (bp4) m_portSectionHdr->setText("FRONT PORT");
        }
        rebuildPortArrangement(bp6);
    }
    if (m_inFb) { m_inFb->blockSignals(true); m_inFb->setValue(isBP4(model) ? model.fbFront : model.fb); m_inFb->blockSignals(false); }
    if (m_inQL) { m_inQL->blockSignals(true); m_inQL->setValue(isBP4(model) ? model.QLFront : model.QL); m_inQL->blockSignals(false); }
    if (m_chambersFb) { m_chambersFb->blockSignals(true); m_chambersFb->setValue(model.fb);      m_chambersFb->blockSignals(false); }
    if (m_chambersQL) { m_chambersQL->blockSignals(true); m_chambersQL->setValue(model.QL);      m_chambersQL->blockSignals(false); }
    if (m_inFbFrontPort) { m_inFbFrontPort->blockSignals(true); m_inFbFrontPort->setValue(model.fbFront);  m_inFbFrontPort->blockSignals(false); }
    if (m_inQLFrontPort) { m_inQLFrontPort->blockSignals(true); m_inQLFrontPort->setValue(model.QLFront);  m_inQLFrontPort->blockSignals(false); }
    if (m_volumeFront) { m_volumeFront->blockSignals(true); m_volumeFront->setValue(model.volumeFront_L); m_volumeFront->blockSignals(false); }
    if (m_inFbFront)   { m_inFbFront  ->blockSignals(true); m_inFbFront  ->setValue(model.fbFront);       m_inFbFront  ->blockSignals(false); }
    if (m_inQLFront)   { m_inQLFront  ->blockSignals(true); m_inQLFront  ->setValue(model.QLFront);       m_inQLFront  ->blockSignals(false); }
    // Rear port tuning for BP6
    if (m_inFbRearBp) { m_inFbRearBp->blockSignals(true); m_inFbRearBp->setValue(model.fb);    m_inFbRearBp->blockSignals(false); }
    if (m_inQLRearBp) { m_inQLRearBp->blockSignals(true); m_inQLRearBp->setValue(model.QL);    m_inQLRearBp->blockSignals(false); }
    // Front port geometry for BP6
    if (m_portFrontShape) {
        m_portFrontShape->blockSignals(true);
        m_portFrontShape->setCurrentIndex(model.portFrontShape);
        m_portFrontShape->blockSignals(false);
        if (m_portFrontDiamRow)  m_portFrontDiamRow ->setVisible(model.portFrontShape == 0);
        if (m_portFrontRectRows) m_portFrontRectRows->setVisible(model.portFrontShape == 1);
    }
    if (m_inPortFrontDiam) { m_inPortFrontDiam->blockSignals(true); m_inPortFrontDiam->setValue(model.portFrontWidth_mm); m_inPortFrontDiam->blockSignals(false); }
    if (m_inPortFrontW)    { m_inPortFrontW   ->blockSignals(true); m_inPortFrontW   ->setValue(model.portFrontShape == 1 ? model.portFrontWidth_mm : m_inPortFrontW->value()); m_inPortFrontW->blockSignals(false); }
    if (m_inPortFrontH)    { m_inPortFrontH   ->blockSignals(true); m_inPortFrontH   ->setValue(model.portFrontHeight_mm); m_inPortFrontH->blockSignals(false); }
    if (m_inPortFrontWallThick) { m_inPortFrontWallThick->blockSignals(true); m_inPortFrontWallThick->setValue(model.portFrontWallThick_mm); m_inPortFrontWallThick->blockSignals(false); }
    if (m_portFrontWalls)  { m_portFrontWalls ->blockSignals(true); m_portFrontWalls ->setCurrentIndex(std::clamp(model.portFrontWalls, 0, 3)); m_portFrontWalls->blockSignals(false); }
    if (m_portFrontFlare)  { m_portFrontFlare ->blockSignals(true); m_portFrontFlare ->setCurrentIndex(std::clamp(model.portFrontFlare, 0, 2)); m_portFrontFlare->blockSignals(false); }
    if (m_numPortsFront)   { m_numPortsFront  ->blockSignals(true); m_numPortsFront  ->setValue(std::max(1, model.numPortsFront)); m_numPortsFront->blockSignals(false); }
    if (m_inPortFrontInsert) {
        m_inPortFrontInsert->blockSignals(true);
        m_inPortFrontInsert->setValue(model.portFrontInsertDepth_mm);
        m_inPortFrontInsert->blockSignals(false);
    }
    if (m_inPortFrontBraceSurf) {
        m_inPortFrontBraceSurf->blockSignals(true);
        m_inPortFrontBraceSurf->setValue(model.portFrontExtraSurfArea_cm2);
        m_inPortFrontBraceSurf->blockSignals(false);
    }

    // Port tab fields
    if (m_portShape) {
        m_portShape->blockSignals(true);
        m_portShape->setCurrentIndex(model.portShape);
        m_portShape->blockSignals(false);
        if (m_portDiamRow)  m_portDiamRow ->setVisible(model.portShape == 0);
        if (m_portRectRows) m_portRectRows->setVisible(model.portShape == 1);
    }
    if (m_inPortDiam && model.portShape == 0) {
        m_inPortDiam->blockSignals(true);
        m_inPortDiam->setValue(model.portWidth_mm);
        m_inPortDiam->blockSignals(false);
    }
    if (m_inPortW) {
        m_inPortW->blockSignals(true);
        m_inPortW->setValue(model.portShape == 1 ? model.portWidth_mm : m_inPortW->value());
        m_inPortW->blockSignals(false);
    }
    if (m_inPortH) {
        m_inPortH->blockSignals(true);
        m_inPortH->setValue(model.portHeight_mm);
        m_inPortH->blockSignals(false);
    }
    if (m_portWalls) {
        m_portWalls->blockSignals(true);
        m_portWalls->setCurrentIndex(std::clamp(model.portWalls, 0, 3));
        m_portWalls->blockSignals(false);
    }
    if (m_numPorts) {
        m_numPorts->blockSignals(true);
        m_numPorts->setValue(std::max(1, model.numPorts));
        m_numPorts->blockSignals(false);
    }
    if (m_numDrivers) {
        m_numDrivers->blockSignals(true);
        m_numDrivers->setValue(std::max(1, model.numDrivers));
        m_numDrivers->blockSignals(false);
    }
    if (m_mounting) {
        const bool iso = mounting::isIsobaric(model);
        m_mounting->blockSignals(true);
        m_mounting->setCurrentIndex(iso ? 1 : 0);
        m_mounting->blockSignals(false);
        if (m_numDriversLbl) m_numDriversLbl->setText(iso ? "# Pairs:" : "# Drivers:");
        if (m_isoInfoLbl)    m_isoInfoLbl->setVisible(iso);
    }
    if (m_wiringBtnSeries && m_wiringBtnParallel && m_wiringBtnSeparate) {
        m_wiringBtnSeries  ->blockSignals(true);
        m_wiringBtnParallel->blockSignals(true);
        m_wiringBtnSeparate->blockSignals(true);
        switch (model.wiringMode) {
            case BoxModel::WiringMode::Parallel:  m_wiringBtnParallel->setChecked(true); break;
            case BoxModel::WiringMode::Separate:  m_wiringBtnSeparate->setChecked(true); break;
            default:                              m_wiringBtnSeries  ->setChecked(true); break;
        }
        m_wiringBtnSeries  ->blockSignals(false);
        m_wiringBtnParallel->blockSignals(false);
        m_wiringBtnSeparate->blockSignals(false);
    }
    if (m_portFlare) {
        m_portFlare->blockSignals(true);
        m_portFlare->setCurrentIndex(std::clamp(model.portFlare, 0, 2));
        m_portFlare->blockSignals(false);
    }
    if (m_inPortWallThick) {
        m_inPortWallThick->blockSignals(true);
        m_inPortWallThick->setValue(model.portWallThick_mm);
        m_inPortWallThick->blockSignals(false);
    }
    if (m_inPortInsert) {
        m_inPortInsert->blockSignals(true);
        m_inPortInsert->setValue(model.portInsertDepth_mm);
        m_inPortInsert->blockSignals(false);
    }
    if (m_inPortBraceSurf) {
        m_inPortBraceSurf->blockSignals(true);
        m_inPortBraceSurf->setValue(model.portExtraSurfArea_cm2);
        m_inPortBraceSurf->blockSignals(false);
    }
    if (m_portVolDisplLbl) m_portVolDisplLbl->setVisible(model.portShape == 0);
    if (m_paramTabs) {
        m_paramTabs->setTabEnabled(2, isPorted(model));
        if (!isPorted(model) && m_paramTabs->currentIndex() == 2)
            m_paramTabs->setCurrentIndex(0);
    }
    if (m_plotTabs) {
        m_plotTabs->setTabEnabled(4, isPorted(model));
        if (!isPorted(model) && m_plotTabs->currentIndex() == 4)
            m_plotTabs->setCurrentIndex(0);
    }
    if (m_resLblFc)  m_resLblFc ->setText(isBandpass(model) ? "fb_f:"
                                          : isTL(model) ? "f¼:"
                                          : (isPorted(model) ? "fb:" : "Fc:"));
    if (m_resLblQtc) { m_resLblQtc->setText(isBandpass(model) ? "Ripple:" : (isPorted(model) ? "–:" : "Qtc:"));
                       m_resLblQtc->setVisible(isSealed(model) || isBandpass(model)); }
    if (m_resQtc)    m_resQtc->setVisible(isSealed(model) || isBandpass(model));
    {
        const bool tl = isTL(model);
        if (m_resLblAlpha) {
            m_resLblAlpha->setText(tl ? "Area:" : "α:");
            m_resLblAlpha->setToolTip(tl
                ? "Internal cross-section area of the line bore."
                : "Compliance ratio α = Vas / Vb — air-spring stiffness relative "
                  "to the driver suspension.");
        }
        if (m_resAlphaUnit) m_resAlphaUnit->setText(tl ? "cm²" : "");
        for (QWidget *w : {static_cast<QWidget*>(m_resLblEq),
                           static_cast<QWidget*>(m_resEq),
                           static_cast<QWidget*>(m_resEqUnit),
                           static_cast<QWidget*>(m_resLblWalls),
                           static_cast<QWidget*>(m_resWalls),
                           static_cast<QWidget*>(m_resWallsUnit)})
            if (w) w->setVisible(tl);
    }
    updatePortLength();

    auto fmt = [](double v, int d){ return QString::number(v,'f',d); };

    // Driver combo
    m_driverCombo->blockSignals(true);
    int comboIdx = (model.driverId >= 0) ? m_driverIds.indexOf(model.driverId) : 0;
    m_driverCombo->setCurrentIndex(std::max(0, comboIdx));
    m_driverCombo->blockSignals(false);

    if (m_btnViewDriver) m_btnViewDriver->setEnabled(model.driverId >= 0);

    if (m_vcTypeLbl) {
        if (!model.isDVC)
            m_vcTypeLbl->setText("Voice coil: SVC");
        else
            m_vcTypeLbl->setText(model.dvcWiring == 0
                ? "Voice coil: DVC – Series"
                : "Voice coil: DVC – Parallel");
    }

    // Show results
    if (isBandpass(model)) {
        m_resAlpha->setText("–");
        m_resFc   ->setText(model.Fc > 0 ? fmt(model.Fc, 2) : "–");      // front fb
        m_resQtc  ->setText(model.passbandRippleDb > 0
                            ? QString("%1 dB").arg(model.passbandRippleDb, 0, 'f', 2) : "–");
        m_resF3   ->setText(model.f3Low > 0 && model.f3High > 0
                            ? QString("%1 – %2").arg(model.f3Low,  0, 'f', 1)
                                                 .arg(model.f3High, 0, 'f', 1)
                            : "–");
        m_resEta  ->setText("–");
        m_resSpl  ->setText(model.peakSpl > 0 ? fmt(model.peakSpl, 2) : "–");
    } else {
        m_resAlpha->setText(isTL(model)
                            ? fmt(lineArea_m2(model) * 1e4, 1)
                            : isIB(model) ? "–" : (model.alpha > 0 ? fmt(model.alpha, 3) : "–"));
        m_resFc   ->setText(model.Fc > 0 ? fmt(model.Fc, 2) : "–");
        m_resQtc  ->setText(isVented(model) ? "–"
                            : (model.Qtc > 0 ? fmt(model.Qtc, 3) + qtcQualitySuffix(model.Qtc) : "–"));
        m_resF3   ->setText(model.f3 > 0 ? fmt(model.f3, 2) : "–");
        m_resEta  ->setText(model.eta > 0 ? fmt(model.eta * 100.0, 3) : "–");
        m_resSpl  ->setText(model.spl > 0 ? fmt(model.spl, 2) : "–");
    }
    if (isTL(model)) {
        if (m_resEq)    m_resEq   ->setText(fmt(lineThroatDiameter_m(model) * 1000.0, 0));
        if (m_resWalls) m_resWalls->setText(fmt(lineWallArea_m2(model), 2));
    }

    m_updating = false;
    updateOptSealedHint();
    updateParamWarnings();
}

void EnclosureWidget::clearFields()
{
    lockTsFields();
    m_updating = true;
    for (auto *s : {m_inFs, m_inVas, m_inQts, m_inQes})
        s->setValue(0.0);
    m_volume->setValue(40.0);
    for (auto *s : {m_boxW, m_boxH, m_boxD})
        if (s) s->setValue(0.0);
    for (auto *s : {m_dpQms, m_dpRe, m_dpMms, m_dpBL, m_dpSd})
        s->setValue(0.0);
    if (m_inAddedMass) {
        m_inAddedMass->blockSignals(true);
        m_inAddedMass->setValue(0.0);
        m_inAddedMass->blockSignals(false);
    }
    if (m_hpfOrder) { m_hpfOrder->blockSignals(true); m_hpfOrder->setCurrentIndex(0); m_hpfOrder->blockSignals(false); }
    if (m_hpfFreq)  { m_hpfFreq->blockSignals(true);  m_hpfFreq->setValue(20.0); m_hpfFreq->setEnabled(false); m_hpfFreq->blockSignals(false); }
    if (m_addedMassEffLbl) m_addedMassEffLbl->setVisible(false);
    if (m_encType)  { m_encType->blockSignals(true); m_encType->setCurrentIndex(0); m_encType->blockSignals(false); }
    if (m_volLabel) m_volLabel->setVisible(true);
    if (m_volume)   m_volume  ->setVisible(true);
    if (m_inFb)          { m_inFb->blockSignals(true);          m_inFb->setValue(35.0);          m_inFb->blockSignals(false); }
    if (m_inQL)          { m_inQL->blockSignals(true);          m_inQL->setValue(7.0);           m_inQL->blockSignals(false); }
    if (m_chambersFb)    { m_chambersFb->blockSignals(true);    m_chambersFb->setValue(35.0);    m_chambersFb->blockSignals(false); }
    if (m_chambersQL)    { m_chambersQL->blockSignals(true);    m_chambersQL->setValue(7.0);     m_chambersQL->blockSignals(false); }
    if (m_inFbFrontPort) { m_inFbFrontPort->blockSignals(true); m_inFbFrontPort->setValue(60.0); m_inFbFrontPort->blockSignals(false); }
    if (m_inQLFrontPort) { m_inQLFrontPort->blockSignals(true); m_inQLFrontPort->setValue(7.0);  m_inQLFrontPort->blockSignals(false); }
    if (m_paramTabs) {
        m_paramTabs->setTabEnabled(2, false);
        if (m_paramTabs->currentIndex() == 2)
            m_paramTabs->setCurrentIndex(0);
    }
    if (m_plotTabs) {
        m_plotTabs->setTabEnabled(4, false);
        if (m_plotTabs->currentIndex() == 4)
            m_plotTabs->setCurrentIndex(0);
    }
    if (m_resLblFc)   m_resLblFc ->setText("Fc:");
    if (m_resLblQtc) { m_resLblQtc->setText("Qtc:"); m_resLblQtc->setVisible(true); }
    if (m_resQtc)     m_resQtc->setVisible(true);
    if (m_vcTypeLbl)  m_vcTypeLbl->setText("Voice coil: –");
    if (m_portLenLbl)      m_portLenLbl->setText("–");
    if (m_portLenEachLbl)  { m_portLenEachLbl->setText(""); m_portLenEachLbl->setVisible(false); }
    if (m_portLenEachRowLbl) m_portLenEachRowLbl->setVisible(false);
    if (m_portF2HLbl)      m_portF2HLbl->setText("–");
    if (m_portAreaLbl)     m_portAreaLbl->setText("–");
    if (m_portSurfAreaLbl) m_portSurfAreaLbl->setText("–");
    if (m_portVolInnerLbl) m_portVolInnerLbl->setText("–");
    if (m_portVolDisplLbl) m_portVolDisplLbl->setText("–");
    if (m_portWalls)   { m_portWalls->blockSignals(true);   m_portWalls->setCurrentIndex(0);  m_portWalls->blockSignals(false); }
    if (m_numPorts)    { m_numPorts->blockSignals(true);    m_numPorts->setValue(1);           m_numPorts->blockSignals(false); }
    if (m_numDrivers)  { m_numDrivers->blockSignals(true);  m_numDrivers->setValue(1);         m_numDrivers->blockSignals(false); }
    if (m_mounting)    { m_mounting->blockSignals(true);    m_mounting->setCurrentIndex(0);    m_mounting->blockSignals(false); }
    if (m_numDriversLbl) m_numDriversLbl->setText("# Drivers:");
    if (m_isoInfoLbl)    m_isoInfoLbl->setVisible(false);
    if (m_wiringBtnSeries) { m_wiringBtnSeries->blockSignals(true); m_wiringBtnSeries->setChecked(true); m_wiringBtnSeries->blockSignals(false); }
    if (m_portFlare)   { m_portFlare->blockSignals(true);   m_portFlare->setCurrentIndex(0);   m_portFlare->blockSignals(false); }
    if (m_portFrontFlare) { m_portFrontFlare->blockSignals(true); m_portFrontFlare->setCurrentIndex(0); m_portFrontFlare->blockSignals(false); }
    if (m_inPortWallThick){ m_inPortWallThick->blockSignals(true); m_inPortWallThick->setValue(3.0); m_inPortWallThick->blockSignals(false); }
    if (m_inPortFrontWallThick){ m_inPortFrontWallThick->blockSignals(true); m_inPortFrontWallThick->setValue(3.0); m_inPortFrontWallThick->blockSignals(false); }
    if (m_inPortInsert)   { m_inPortInsert->blockSignals(true);    m_inPortInsert->setValue(0.0);    m_inPortInsert->blockSignals(false); }
    if (m_portInsertSlider) { m_portInsertSlider->blockSignals(true); m_portInsertSlider->setValue(0); m_portInsertSlider->blockSignals(false); }
    if (m_portInsertPctLbl) m_portInsertPctLbl->setText("0%");
    if (m_inPortBraceSurf) { m_inPortBraceSurf->blockSignals(true); m_inPortBraceSurf->setValue(0.0); m_inPortBraceSurf->blockSignals(false); }
    if (m_portDiagram)     m_portDiagram->setDraw(nullptr);
    if (m_encDiagram)      m_encDiagram->setDraw(nullptr);
    if (m_portFrontLenLbl)  m_portFrontLenLbl ->setText("–");
    if (m_portFrontAreaLbl) m_portFrontAreaLbl->setText("–");
    if (m_portFrontSurfAreaLbl) m_portFrontSurfAreaLbl->setText("–");
    if (m_portFrontVolInnerLbl) m_portFrontVolInnerLbl->setText("–");
    if (m_portFrontVolDisplLbl) m_portFrontVolDisplLbl->setText("–");
    if (m_portFrontLenEachLbl)  m_portFrontLenEachLbl ->setText("–");
    if (m_portFrontF2HLbl)      m_portFrontF2HLbl     ->setText("–");
    if (m_volLabel) m_volLabel->setText("BOX VOL");
    if (m_portSectionHdr)   m_portSectionHdr->setVisible(false);
    if (m_frontPortSection) m_frontPortSection->setVisible(false);
    if (m_portFbLabel) { m_portFbLabel->setVisible(false); m_portFbLabel->setText("fb:"); }
    if (m_inFb)          m_inFb       ->setVisible(false);
    if (m_portQLLabel) { m_portQLLabel->setVisible(false); m_portQLLabel->setText("QL:"); }
    if (m_inQL)          m_inQL       ->setVisible(false);
    if (m_chambersFbLabel) m_chambersFbLabel->setVisible(false);
    if (m_chambersFb)      m_chambersFb     ->setVisible(false);
    if (m_chambersQLLabel) m_chambersQLLabel->setVisible(false);
    if (m_chambersQL)      m_chambersQL     ->setVisible(false);
    if (m_fbRearBpLabel) m_fbRearBpLabel->setVisible(false);
    if (m_inFbRearBp)    m_inFbRearBp   ->setVisible(false);
    if (m_qlRearBpLabel) m_qlRearBpLabel->setVisible(false);
    if (m_inQLRearBp)    m_inQLRearBp   ->setVisible(false);
    for (QLabel *l : {m_resAlpha, m_resFc, m_resQtc, m_resF3, m_resEta, m_resSpl})
        l->setText("–");
    m_driverCombo->blockSignals(true);
    m_driverCombo->setCurrentIndex(0);
    m_driverCombo->blockSignals(false);
    m_updating = false;
}

// ── Auto-naming ──────────────────────────────────────────────────

// −3 dB bass corner of a transmission-line model, relative to the driver's
// piston band (cone @ 1 kHz — the same anchor the SPL plot normalizes to).
// Finds the lowest frequency where the total output first climbs to within
// 3 dB and stays a rising crossing; comb notches higher up are ignored.
static double lineF3(const BoxModel &m)
{
    if (!pp::hasLineData(m)) return 0.0;
    const double ref = pp::lineSplRef(m);
    if (ref <= 0.0) return 0.0;
    const double target = ref * std::pow(10.0, -3.0 / 20.0);

    constexpr int    N   = 400;
    constexpr double fLo = 10.0, fHi = 400.0;
    double fPrev = fLo, sPrev = pp::lineSplRaw(m, fLo);
    for (int i = 1; i <= N; ++i) {
        const double f = fLo * std::pow(fHi / fLo, double(i) / N);
        const double s = pp::lineSplRaw(m, f);
        if (sPrev < target && s >= target) {
            double lo = fPrev, hi = f;               // bisect the crossing
            for (int k = 0; k < 30; ++k) {
                const double mid = std::sqrt(lo * hi);
                (pp::lineSplRaw(m, mid) < target ? lo : hi) = mid;
            }
            return std::sqrt(lo * hi);
        }
        fPrev = f; sPrev = s;
    }
    return 0.0;
}

void EnclosureWidget::refreshAutoName(int index)
{
    if (index < 0 || index >= m_models.size()) return;
    auto &m = m_models[index];
    if (!m.autoName) return;

    // Driver label: combo text up to the first '(' or the full text
    QString driverPart;
    if (m.driverId >= 0) {
        const int ci = m_driverIds.indexOf(m.driverId);
        if (ci >= 0) {
            QString txt = m_driverCombo->itemText(ci);
            const int paren = txt.indexOf('(');
            driverPart = (paren > 0 ? txt.left(paren) : txt).trimmed();
        }
    }
    if (driverPart.isEmpty())
        driverPart = "Driver";

    // Volume
    QString volPart;
    if (isIB(m))             volPart = "IB";
    else if (isTL(m))        volPart = (m.lineShape == 1)
                                          ? QString("%1m %2×%3")
                                                .arg(m.lineLength_cm / 100.0, 0, 'f', 2)
                                                .arg(m.lineWidth_mm,  0, 'f', 0)
                                                .arg(m.lineHeight_mm, 0, 'f', 0)
                                          : QString("%1m Ø%2")
                                                .arg(m.lineLength_cm / 100.0, 0, 'f', 2)
                                                .arg(m.lineDiameter_mm, 0, 'f', 0);
    else if (isBandpass(m))  volPart = QString("%1+%2 L")
                                          .arg(m.volumeL,       0, 'f', 0)
                                          .arg(m.volumeFront_L, 0, 'f', 0);
    else                     volPart = QString("%1 L").arg(m.volumeL, 0, 'f', 0);

    // Type
    QString typePart;
    if      (isIB(m))     typePart = "IB";
    else if (isTL(m))     typePart = m.lineDualDriver ? "TL dual"
                                     : m.lineClosedEnd ? "TL closed" : "TL";
    else if (isBP4(m))    typePart = "BP4";
    else if (isBP6(m))    typePart = "BP6";
    else if (isVented(m)) typePart = "vented";
    else                  typePart = "sealed";
    if (mounting::isIsobaric(m)) typePart += " iso";

    m.name = QString("%1 / %2 / %3").arg(driverPart, volPart, typePart);
}

// ── Calculation ──────────────────────────────────────────────────

void EnclosureWidget::recalculate(int index)
{
    if (index < 0 || index >= m_models.size()) return;
    auto &m = m_models[index];

    // Effective driver after baking in any added cone mass, then the
    // mounting mode (isobaric pair: Vas/2, mms×2, BL/Rₑ×2, Pe×2). All
    // scalar results (Fc, Qtc, η, SPL, f3) are computed against this so
    // the displayed numbers reflect the loaded composite driver.
    const BoxModel me = mounting::withMounting(withEffectiveMass(m));

    const double N       = static_cast<double>(me.numDrivers);
    const double Vas_raw = me.Vas_L * 1e-3;
    const double Vas_eff = Vas_raw * N;          // N series drivers share one box
    const double Vb_m3   = me.volumeL * 1e-3;

    if (isIB(me)) {
        // ── Infinite baffle ── Vb → ∞, α → 0; driver sees no box restoring force
        if (me.fs <= 0 || me.Qts <= 0 || me.Qes <= 0 || Vas_raw <= 0) {
            m.alpha = m.Fc = m.Qtc = m.f3 = m.eta = m.spl = 0;
            return;
        }
        m.alpha = 0.0;
        m.eta   = (4.0*PI*PI) * (me.fs*me.fs*me.fs) * Vas_eff / (g_C*g_C*g_C * me.Qes);
        m.spl   = SPL_REF_DB + 10.0 * std::log10(std::max(m.eta, 1e-30));
        m.Fc    = me.fs;
        m.Qtc   = me.Qts;
        const double a   = 1.0/(m.Qtc*m.Qtc) - 2.0;
        const double xsq = (a + std::sqrt(a*a + 4.0)) / 2.0;
        m.f3    = (xsq > 0) ? (m.Fc * std::sqrt(xsq)) : 0.0;
    } else {
        if (me.fs <= 0 || me.Qts <= 0 || me.Qes <= 0 || Vas_raw <= 0 || Vb_m3 <= 0) {
            m.alpha = m.Fc = m.Qtc = m.f3 = m.eta = m.spl = 0;
            return;
        }
        m.alpha = Vas_eff / Vb_m3;
        // Series wiring: Qes unchanged, η scales as N (not N²)
        m.eta   = (4.0*PI*PI) * (me.fs*me.fs*me.fs) * Vas_eff / (g_C*g_C*g_C * me.Qes);
        m.spl   = SPL_REF_DB + 10.0 * std::log10(std::max(m.eta, 1e-30));

        if (isBandpass(me)) {
            // ── Bandpass (BP4 / BP6) ──────────────────────────────────
            m.Fc  = me.fbFront;   // show front-port tuning in Fc slot
            m.Qtc = 0.0;
            const auto bm = bandpassMetrics(me);
            m.f3Low            = bm.f3Low;
            m.f3High           = bm.f3High;
            m.peakSpl          = bm.peakDb;
            m.passbandRippleDb = bm.ripple;
            m.f3               = bm.f3Low;  // legacy field
            m.alpha = 0.0;                  // not meaningful for BP
        } else if (isTL(me)) {
            // ── Transmission line (open pipe) ─────────────────────────
            m.alpha = 0.0;    // no lumped compliance ratio for a waveguide
            m.Qtc   = 0.0;
            if (me.lineDualDriver) {
                // Drivers at each end: withMounting() skips the composite
                // transform for this mode, so η/SPL above are ONE driver's.
                // Two cones radiate — the pair's reference efficiency is
                // twice that (+3 dB at equal total power), which is the level
                // pp::lineSplRef() anchors the curves to.
                m.eta *= 2.0;
                m.spl  = SPL_REF_DB + 10.0 * std::log10(std::max(m.eta, 1e-30));
            }
            m.Fc    = me.lineClosedEnd ? 0.0 : pp::lineQuarterWave(me);
            m.f3    = lineF3(me);
        } else if (isSealed(me)) {
            // ── Sealed box ───────────────────────────────────────────
            const double k = std::sqrt(m.alpha + 1.0);
            m.Fc  = me.fs  * k;
            m.Qtc = me.Qts * k;
            const double a   = 1.0/(m.Qtc*m.Qtc) - 2.0;
            const double xsq = (a + std::sqrt(a*a + 4.0)) / 2.0;
            m.f3  = (xsq > 0) ? (m.Fc * std::sqrt(xsq)) : 0.0;
        } else {
            // ── Vented (ported) box ───────────────────────────────────
            m.Fc  = me.fb;  // store port tuning in Fc slot for display
            m.Qtc = 0.0;    // no single Qtc for a vented system
            m.f3  = portedF3(me, 0.0 /* power: small-signal f3 */);
        }
    }

    // Update result labels if this is the active model
    if (index == m_activeIdx) {
        auto fmt = [](double v, int d){ return QString::number(v,'f',d); };
        m_resAlpha->setText(isTL(m) ? fmt(lineArea_m2(m) * 1e4, 1)
                                    : isIB(m) ? "–" : fmt(m.alpha, 3));
        if (isTL(m)) {
            if (m_resEq)    m_resEq   ->setText(fmt(lineThroatDiameter_m(m) * 1000.0, 0));
            if (m_resWalls) m_resWalls->setText(fmt(lineWallArea_m2(m), 2));
        }
        m_resFc   ->setText(m.Fc > 0 ? fmt(m.Fc, 2) : "–");
        m_resQtc  ->setText(isVented(m) ? "–"
                            : (m.Qtc > 0 ? fmt(m.Qtc, 3) + qtcQualitySuffix(m.Qtc) : "–"));
        m_resF3   ->setText(m.f3 > 0 ? fmt(m.f3, 2) : "–");
        m_resEta  ->setText(fmt(m.eta * 100.0, 3));
        m_resSpl  ->setText(fmt(m.spl, 2));
    }
}

void EnclosureWidget::recalculateAll()
{
    for (int i = 0; i < m_models.size(); ++i)
        recalculate(i);
}

void EnclosureWidget::updatePlot()
{
    // Bake any added cone mass and the mounting mode into a per-model
    // effective copy before handing to the plots — they read
    // fs/Qms/mms/etc. directly and have no notion of addedMass_g or
    // isobaric pairs.
    QList<BoxModel> eff;
    eff.reserve(m_models.size());
    for (const auto &m : m_models)
        eff.append(effmodel::simulated(m));
    // Filter out models the user has hidden via the model list.
    // Visibility is per-EnclosureWidget state — the plots never see
    // the flag, so their existing index logic (cursor, legend, active
    // highlight) keeps working unchanged.
    QList<BoxModel> visible;
    int visActive = -1;
    visible.reserve(eff.size());
    for (int i = 0; i < eff.size(); ++i) {
        if (!eff[i].visible) continue;
        if (i == m_activeIdx) visActive = visible.size();
        visible.append(eff[i]);
    }
    m_splPlot ->setModels(visible, visActive);
    m_gdPlot  ->setModels(visible, visActive);
    m_vpPlot  ->setModels(visible, visActive);
    m_excPlot ->setModels(visible, visActive);
    m_pvPlot  ->setModels(visible, visActive);
    m_maxPlot ->setModels(visible, visActive);
}

// ── T/S field locking ────────────────────────────────────────────

void EnclosureWidget::lockTsFields()
{
    m_tsLocked = true;
    const QString s = themed(
        "QDoubleSpinBox{"
        "  background:%sunken%; color:%disabled%;"
        "  border:1px solid %border%; border-radius:0px;"
        "  font-family:'IBM Plex Mono',monospace; padding:4px 8px;"
        "}");
    for (auto *sp : {m_inFs, m_inVas, m_inQts, m_inQes,
                     m_dpQms, m_dpRe, m_dpMms, m_dpBL, m_dpSd}) {
        sp->setReadOnly(true);
        sp->setStyleSheet(s);
    }
}

void EnclosureWidget::unlockTsFields()
{
    m_tsLocked = false;
    const QString s = themed(
        "QDoubleSpinBox{"
        "  background:%inputFocus%; color:%accentLt%;"
        "  border:1px solid %border%; border-bottom:2px solid %accent%;"
        "  border-radius:0px;"
        "  font-family:'IBM Plex Mono',monospace; padding:4px 8px;"
        "}");
    for (auto *sp : {m_inFs, m_inVas, m_inQts, m_inQes,
                     m_dpQms, m_dpRe, m_dpMms, m_dpBL, m_dpSd}) {
        sp->setReadOnly(false);
        sp->setStyleSheet(s);
    }
}

bool EnclosureWidget::eventFilter(QObject *obj, QEvent *event)
{
    // After a drag-drop reorder completes, sync m_models to the new visual order.
    // We defer with a queued call so Qt's drop handling finishes first.
    if (m_modelList && obj == m_modelList->viewport()
        && event->type() == QEvent::Drop) {
        QMetaObject::invokeMethod(this, [this]() {
            if (m_modelList->count() != m_models.size()) return;
            QList<BoxModel> reordered;
            reordered.reserve(m_models.size());
            int newActive = -1;
            for (int i = 0; i < m_modelList->count(); ++i) {
                const int orig = m_modelList->item(i)->data(Qt::UserRole).toInt();
                if (orig < 0 || orig >= m_models.size()) return;
                if (orig == m_activeIdx) newActive = i;
                reordered.append(m_models[orig]);
            }
            m_models = reordered;
            m_activeIdx = newActive;
            updateModelList();
            updatePlot();
        }, Qt::QueuedConnection);
        return false;  // let Qt finish the drop
    }
    if (m_modelList && obj == m_modelList->viewport()
        && event->type() == QEvent::MouseButtonPress) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton) {
            QListWidgetItem *item = m_modelList->itemAt(me->pos());
            if (item) {
                const int row = m_modelList->row(item);
                const QRect r = m_modelList->visualItemRect(item);
                // Swatch icon occupies the leftmost ~22 px of the row
                // (14 px pixmap + small left/right padding).
                const QRect swatchHit(r.left(), r.top(), 22, r.height());
                if (swatchHit.contains(me->pos())
                    && row >= 0 && row < m_models.size()) {
                    m_models[row].visible = !m_models[row].visible;
                    updateModelList();
                    updatePlot();
                    return true;
                }
            }
        }
    }
    if (event->type() == QEvent::MouseButtonDblClick && m_tsLocked) {
        for (auto *s : {m_inFs, m_inVas, m_inQts, m_inQes,
                        m_dpQms, m_dpRe, m_dpMms, m_dpBL, m_dpSd}) {
            if (obj == s->findChild<QLineEdit*>()) {
                const auto ans = QMessageBox::warning(
                    this, "Edit T/S Parameters",
                    "You are about to manually override the Thiele/Small parameters.\n"
                    "This will not update the driver database record.\n\n"
                    "Allow editing?",
                    QMessageBox::Ok | QMessageBox::Cancel,
                    QMessageBox::Cancel);
                if (ans == QMessageBox::Ok)
                    unlockTsFields();
                return true;  // consume the event either way
            }
        }
    }
    return QWidget::eventFilter(obj, event);
}

// ── File save / load ─────────────────────────────────────────────
//  Model JSON lives in boxmodelio (unit-tested, versioned envelopes).

/// Warn once per load when the file came from a newer TSBoss build.
static void warnIfNewerFormat(QWidget *parent, const boxmodelio::LoadResult &res)
{
    if (res.version <= boxmodelio::kFormatVersion) return;
    QMessageBox::warning(parent, "Newer file format",
        QString("This file was saved by a newer TSBoss (format v%1; this build "
                "reads v%2). Unknown settings were ignored.")
        .arg(res.version).arg(boxmodelio::kFormatVersion));
}

static QString sanitizeFilename(const QString &s)
{
    QString out = s;
    out.replace(" / ", "_");
    out.replace(' ', '_');
    out.remove(QRegularExpression(R"([^A-Za-z0-9_\-+.])"));
    out.replace(QRegularExpression("_+"), "_");
    out.remove(QRegularExpression("^_+|_+$"));
    return out.isEmpty() ? "enclosure" : out;
}

void EnclosureWidget::onSaveModel()
{
    if (m_activeIdx < 0 || m_activeIdx >= m_models.size()) {
        QMessageBox::information(this, "No model selected",
            "Select a model from the list first.");
        return;
    }
    const auto &model = m_models[m_activeIdx];
    const QString path = QFileDialog::getSaveFileName(
        this, "Save Model",
        QDir::homePath() + "/" + sanitizeFilename(model.name) + ".tsbox",
        "TSBoss Model (*.tsbox)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::critical(this, "Save error", "Cannot open file for writing.");
        return;
    }
    f.write(QJsonDocument(boxmodelio::tsboxDocument(model))
                .toJson(QJsonDocument::Indented));
    m_statusLbl->setStyleSheet(
        "color:#A3E635; font-family:'IBM Plex Mono',monospace; font-size:8pt;");
    m_statusLbl->setText("Saved: " + QFileInfo(path).fileName());
}

void EnclosureWidget::onLoadModel()
{
    const QString path = QFileDialog::getOpenFileName(
        this, "Load Model", QDir::homePath(),
        "TSBoss Model (*.tsbox)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::critical(this, "Load error", "Cannot open file.");
        return;
    }
    const auto res = boxmodelio::loadTsbox(f.readAll());
    if (!res.ok) {
        QMessageBox::critical(this, "Load error", res.error);
        return;
    }
    warnIfNewerFormat(this, res);

    BoxModel m = res.models.first();
    m.color = nextColor();
    m_models.append(m);
    m_activeIdx = m_models.size() - 1;
    recalculate(m_activeIdx);
    updateModelList();
    loadModelIntoFields(m_activeIdx);
    updatePlot();

    m_statusLbl->setStyleSheet(
        "color:#A3E635; font-family:'IBM Plex Mono',monospace; font-size:8pt;");
    m_statusLbl->setText("Loaded: " + m.name);
}

QString EnclosureWidget::deriveProjectFileBaseName(const QList<BoxModel> &models,
                                                   DriverDatabase *db)
{
    QStringList brands;
    QSet<int> seenIds;
    for (const auto &m : models) {
        if (m.driverId >= 0 && !seenIds.contains(m.driverId) &&
            db && db->isOpen()) {
            seenIds.insert(m.driverId);
            const auto r = db->loadDriver(m.driverId);
            if (!r.make.isEmpty()) {
                QString b = sanitizeFilename(r.make);
                b.replace('-', '_');
                if (!brands.contains(b, Qt::CaseInsensitive))
                    brands.append(b);
            }
        }
    }
    brands.sort(Qt::CaseInsensitive);
    return brands.isEmpty()
        ? QStringLiteral("enclosure")
        : QString("%1x_%2").arg(models.size()).arg(brands.join('-'));
}

void EnclosureWidget::onSaveProject()
{
    if (m_models.isEmpty()) {
        QMessageBox::information(this, "No models",
            "Add at least one model before saving a project.");
        return;
    }
    const QString stem = deriveProjectFileBaseName(m_models, m_db);

    const QString path = QFileDialog::getSaveFileName(
        this, "Save Project", QDir::homePath() + "/" + stem + ".tsproj",
        "TSBoss Project (*.tsproj)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::critical(this, "Save error", "Cannot open file for writing.");
        return;
    }
    f.write(QJsonDocument(boxmodelio::tsprojDocument(m_models))
                .toJson(QJsonDocument::Indented));
    m_statusLbl->setStyleSheet(
        "color:#A3E635; font-family:'IBM Plex Mono',monospace; font-size:8pt;");
    m_statusLbl->setText("Project saved: " + QFileInfo(path).fileName());
}

void EnclosureWidget::onLoadProject()
{
    const QString path = QFileDialog::getOpenFileName(
        this, "Load Project", QDir::homePath(),
        "TSBoss Project (*.tsproj)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::critical(this, "Load error", "Cannot open file.");
        return;
    }
    const auto res = boxmodelio::loadTsproj(f.readAll());
    if (!res.ok) {
        QMessageBox::critical(this, "Load error", res.error);
        return;
    }
    warnIfNewerFormat(this, res);

    m_models = res.models;
    // Files without a color (very old saves) get a palette slot by position.
    for (int i = 0; i < m_models.size(); ++i)
        if (!m_models[i].color.isValid()) m_models[i].color = paletteColor(i);
    recalculateAll();
    m_activeIdx = m_models.isEmpty() ? -1 : 0;
    updateModelList();
    if (m_activeIdx >= 0) loadModelIntoFields(m_activeIdx);
    else clearFields();
    updatePlot();

    m_statusLbl->setStyleSheet(
        "color:#A3E635; font-family:'IBM Plex Mono',monospace; font-size:8pt;");
    m_statusLbl->setText("Project loaded: " + QFileInfo(path).fileName());
}

void EnclosureWidget::onExportPdf()
{
    if (m_models.isEmpty()) {
        QMessageBox::information(this, "No models",
            "Add at least one model before exporting a PDF report.");
        return;
    }

    PdfReportOptions opts;
    opts.projectName    = deriveProjectFileBaseName(m_models, m_db);
    opts.selectedIndices.reserve(m_models.size());
    for (int i = 0; i < m_models.size(); ++i)
        opts.selectedIndices.append(i);
    opts.appliedPower   = m_splPower ? m_splPower->value() : 1.0;
    opts.perDriverMode  = m_perDriverPower && m_perDriverPower->isChecked();
    // Mirror what is on screen: the in-cabin correction selected on the SPL
    // tab (combo: 0 = Off, 1..n = environments, last = Manage…) and any
    // fixed Y-axis ranges.
    if (m_cabinCombo) {
        const auto envs = loadCabinEnvs();
        const int sel = m_cabinCombo->currentIndex();
        if (sel >= 1 && sel <= envs.size()) {
            opts.cabin     = envs[sel - 1].env;
            opts.cabinName = envs[sel - 1].name;
        }
    }
    opts.ranges = m_plotRanges;

    PdfReport::exportToFile(this, m_models, opts, m_db);
}
