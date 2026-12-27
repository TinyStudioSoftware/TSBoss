// EnclosureWidget, part 2: calculations, the model list, cabin environments
// and files. The page itself is built in enclosurewidget_ui.cpp.
#include "enclosurewidget.h"
#include "boxmodelio.h"
#include "portgeometry.h"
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
// below and above.  Returns {f3Low, f3High, peakDb}.
// SPL is evaluated at power=0 (the linear small-signal limit) so they
// describe the box tuning and stay independent of the applied-power slider.
struct BPMetrics { double f3Low, f3High, peakDb; };
static BPMetrics bandpassMetrics(const BoxModel &m)
{
    BPMetrics out{0,0,0};
    const bool bp6 = isBP6(m);
    if (bp6 ? !hasBP6Data(m) : !hasBP4Data(m)) return out;
    // Sweep log-spaced search to locate the peak
    const int N = 400;
    double peak = 0.0; double fPeak = 1.0;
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
EnclosureWidget::EnclosureWidget(DriverDatabase *db, QWidget *parent)
    : QWidget(parent), m_db(db)
{
    buildUi();
    refreshDriverList();
    rebuildCabinCombo();   // restore persisted cabin-env selection
    // Project save/load — active only while this page has focus
    auto *scSave = new QShortcut(QKeySequence::Save, this);     // Ctrl+S
    scSave->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scSave, &QShortcut::activated, this, &EnclosureWidget::onSaveProject);
    auto *scOpen = new QShortcut(QKeySequence::Open, this);     // Ctrl+O
    scOpen->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scOpen, &QShortcut::activated, this, &EnclosureWidget::onLoadProject);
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

// ── Model list management ────────────────────────────────────────

void EnclosureWidget::onModelSelected(int row)
{
    if (row < 0 || row >= m_models.size()) {
        m_activeIdx = -1;
        clearFields();
        updatePlot();
        return;
    }
    m_activeIdx = row;
    loadModelIntoFields(row);
    updatePlot();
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
    m_suggestValid = false;
    updatePortReadouts();
    updateResults();
    updateSuggestions();
    updateModelList();
    updatePlot();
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
            QString("%1 %2  (fs %3 Hz, Qts %4)")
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

    if (driverId < 0) {          // manual entry: keep the values as they are
        loadModelIntoFields(m_activeIdx);
        activeModelEdited();
        return;
    }

    const auto r = m_db->loadDriver(driverId);
    if (!r.isValid() || !r.hasResults()) return;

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

    loadModelIntoFields(m_activeIdx);
    activeModelEdited();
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
        // Against the volume the box acts like: stuffing makes it larger.
        m.alpha = Vas_eff / (Vb_m3 * stuffing::apparentVolumeFactor(me.stuffing_kgm3));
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
            // Middle of the passband only. Measured edge to edge it would
            // include the −3 dB corners and never read below 3 dB.
            m.passbandRippleDb = pp::bandpassResponse(me).rippleDb;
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
            // Stuffing lowers Fc (larger apparent box) and Qtc (its loss).
            const pp::SealedSystem box = pp::sealedSystem(me);
            m.alpha = box.alpha;
            m.Fc    = box.Fc;
            m.Qtc   = box.Qtc;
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

    // Where the port rings like an organ pipe.
    const auto portLen = portgeo::portLength(portgeo::mainPort(m));
    m.portF1H = portgeo::pipeResonance(portLen, 1);
    m.portF2H = portgeo::pipeResonance(portLen, 2);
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
    // The drawing shows the same model state the plots do (colour included),
    // whichever path got here.
    updateEnclosureDiagram();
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
                // (the dot and the space around it, see ModelDelegate).
                const QRect swatchHit(r.left(), r.top(), 26, r.height());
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
        for (auto *s : tsFields()) {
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
    setStatus("Saved: " + QFileInfo(path).fileName());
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

    setStatus("Loaded: " + m.name);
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
    setStatus("Project saved: " + QFileInfo(path).fileName());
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

    setStatus("Project loaded: " + QFileInfo(path).fileName());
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
    opts.appliedPower   = m_power->value();
    opts.perDriverMode  = m_perDriver->isChecked();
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
