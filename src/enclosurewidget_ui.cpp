// EnclosureWidget, part 1: building the page, and moving values between the
// fields and the active model. Calculations, the model list and the files are
// in enclosurewidget.cpp.
#include "enclosurewidget.h"
#include "diagrams/enclosurediagram.h"
#include "linephysics.h"
#include "mounting.h"
#include "noscrollspinbox.h"
#include "paramcheck.h"
#include "plots/plotsupport.h"
#include "portgeometry.h"
#include "theme.h"
#include "ui/uikit.h"
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>
#include <cmath>
#include <tuple>

using namespace pp;
using ui::sym;

// Order of the enclosure type drop-down.
static constexpr BoxModel::EncType kTypes[] = {
    BoxModel::EncType::Sealed,    BoxModel::EncType::Vented,
    BoxModel::EncType::Bandpass4, BoxModel::EncType::Bandpass6,
    BoxModel::EncType::IB,        BoxModel::EncType::TransmissionLine };

// Roles of a model-list item beyond its name.
enum { RoleDetail = Qt::UserRole + 1, RoleColor, RoleShown };

// ─────────────────────────────────────────────────────────────────
//  Small helpers
// ─────────────────────────────────────────────────────────────────
template <class Spin = WheelWhenFocusedSpinBox>
static QDoubleSpinBox *mkSpin(double lo, double hi, int dec, double step,
                              const QString &unit, double value)
{
    auto *s = new Spin;
    s->setRange(lo, hi);
    s->setDecimals(dec);
    s->setSingleStep(step);
    if (!unit.isEmpty()) s->setSuffix(' ' + unit);
    s->setValue(value);
    s->setFixedHeight(ui::kFieldH);
    return s;
}

static QSpinBox *mkCount(int lo, int hi)
{
    auto *s = new WheelWhenFocusedIntSpinBox;
    s->setRange(lo, hi);
    s->setFixedHeight(ui::kFieldH);
    return s;
}

static QComboBox *mkCombo(const QStringList &items)
{
    auto *c = new QComboBox;
    c->addItems(items);
    c->setFixedHeight(ui::kFieldH);
    return c;
}

static QPushButton *mkQuiet(const QString &text, const QString &tip = {})
{
    auto *b = new QPushButton(text);
    b->setProperty("role", "quiet");
    b->setToolTip(tip);
    b->setFixedHeight(ui::kFieldH);
    return b;
}

static QFrame *mkRule()
{
    auto *f = new QFrame;
    f->setFrameShape(QFrame::HLine);
    f->setStyleSheet(themed("color:%border%; background:%border%; max-height:1px; border:none;"));
    return f;
}

static QSplitter *mkSplit(Qt::Orientation o, QWidget *a, QWidget *b,
                          const QList<int> &sizes, int grows)
{
    auto *s = new QSplitter(o);
    s->addWidget(a);
    s->addWidget(b);
    for (int i = 0; i < 2; ++i) {
        s->setCollapsible(i, false);
        s->setStretchFactor(i, grows == i ? 1 : 0);
    }
    s->setHandleWidth(1);
    s->setSizes(sizes);
    s->setStyleSheet(themed("QSplitter::handle{background:%border%;}"
                            "QSplitter::handle:hover{background:%accent%;}"));
    return s;
}

// Set a field without telling anyone.
static void put(QDoubleSpinBox *w, double v) { const QSignalBlocker q(w); w->setValue(v); }
static void put(QSpinBox *w, int v)          { const QSignalBlocker q(w); w->setValue(v); }
static void put(QSlider *w, int v)           { const QSignalBlocker q(w); w->setValue(v); }
static void put(QComboBox *w, int v)         { const QSignalBlocker q(w); w->setCurrentIndex(v); }

/// A page that scrolls rather than squashing its form in a short window.
static QScrollArea *scrollable(QWidget *content)
{
    auto *sa = new QScrollArea;
    sa->setWidget(content);
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    // Palette, not a stylesheet: a selector-less sheet on the viewport would
    // cascade into every field and override its themed background.
    sa->setAutoFillBackground(false);
    sa->viewport()->setAutoFillBackground(false);
    return sa;
}

/// Groups side by side, aligned to the top, spare width on the right.
static QWidget *rowOf(std::initializer_list<QWidget *> groups)
{
    auto *w = new QWidget;
    auto *h = new QHBoxLayout(w);
    h->setContentsMargins(ui::kPad, ui::kPad - 2, ui::kPad, ui::kPad - 2);
    h->setSpacing(ui::kGroupGap);
    for (QWidget *g : groups) h->addWidget(g, 0, Qt::AlignTop);
    h->addStretch();
    return w;
}

// ─────────────────────────────────────────────────────────────────
//  Model list rows: dot, name, one line of key figures
// ─────────────────────────────────────────────────────────────────
namespace {
class ModelDelegate : public QStyledItemDelegate
{
public:
    static constexpr int kDotW = 28, kRowH = 44;
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    { return {120, kRowH}; }

    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override
    {
        const Theme &t = Theme::instance();
        const bool sel = o.state & QStyle::State_Selected, shown = i.data(RoleShown).toBool();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (sel || (o.state & QStyle::State_MouseOver)) p->fillRect(o.rect, t.inputBg());
        if (sel) p->fillRect(QRect(o.rect.left(), o.rect.top(), 3, o.rect.height()), t.accent());

        // Filled = drawn in the plots, ring = hidden
        const QRectF dot(o.rect.left() + 10, o.rect.top() + 9, 11, 11);
        p->setPen(shown ? QPen(Qt::NoPen) : QPen(t.textMuted(), 1.4));
        p->setBrush(shown ? QBrush(i.data(RoleColor).value<QColor>()) : QBrush(Qt::NoBrush));
        p->drawEllipse(dot);

        const QRect text = o.rect.adjusted(kDotW, 5, -6, -5);
        QFont f = qApp->font();
        f.setPointSizeF(9.5);
        f.setWeight(sel ? QFont::DemiBold : QFont::Normal);
        p->setFont(f);
        p->setPen(shown ? t.textPrimary() : t.textMuted());
        p->drawText(text, Qt::AlignLeft | Qt::AlignTop,
                    QFontMetrics(f).elidedText(i.data(Qt::DisplayRole).toString(),
                                               Qt::ElideRight, text.width()));
        f.setPointSizeF(8.5);
        f.setWeight(QFont::Normal);
        p->setFont(f);
        p->setPen(t.textMuted());
        p->drawText(text, Qt::AlignLeft | Qt::AlignBottom,
                    QFontMetrics(f).elidedText(i.data(RoleDetail).toString(),
                                               Qt::ElideRight, text.width()));
        p->restore();
    }
};
} // namespace

// ═════════════════════════════════════════════════════════════════
//  Building the page
// ═════════════════════════════════════════════════════════════════
void EnclosureWidget::buildUi()
{
    m_paramTabs = new QTabWidget;
    m_paramTabs->setObjectName("encParamTabs");
    m_paramTabs->addTab(scrollable(buildDriverTab()),    "DRIVER");
    m_paramTabs->addTab(scrollable(buildEnclosureTab()), "ENCLOSURE");
    m_paramTabs->addTab(scrollable(buildPortTab()),      "PORT");
    m_paramTabs->setTabToolTip(0, "The driver, how many, how they are wired and mounted");
    m_paramTabs->setTabToolTip(1, "Type and size of the box, its tuning, and suggested sizes");
    m_paramTabs->setTabToolTip(2, "Size and shape of the port, and how long to make it");
    m_paramTabs->setMinimumSize(380, 160);

    QWidget *results = buildResultsPanel();
    QWidget *plots   = buildPlotPanel();
    auto *lower = mkSplit(Qt::Horizontal, m_paramTabs, results, {656, 784}, 1);
    auto *right = mkSplit(Qt::Vertical, plots, lower, {560, 370}, 0);
    auto *whole = mkSplit(Qt::Horizontal, buildModelPanel(), right, {240, 1200}, 1);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(whole);

    lockTsFields();
    showFieldsFor(BoxModel());
    onPlotTabChanged(0);
    clearFields();
    updateModelList();
}

// ── Models and files ─────────────────────────────────────────────
QWidget *EnclosureWidget::buildModelPanel()
{
    auto *panel = new QWidget;
    panel->setObjectName("encLeftPanel");
    panel->setMinimumWidth(190);
    panel->setMaximumWidth(420);
    auto *v = new QVBoxLayout(panel);
    v->setContentsMargins(10, 12, 10, 10);
    v->setSpacing(6);

    v->addWidget(ui::section("Models"));
    m_modelList = new QListWidget;
    m_modelList->setObjectName("encModelList");
    m_modelList->setItemDelegate(new ModelDelegate(m_modelList));
    m_modelList->setMouseTracking(true);
    m_modelList->setDragDropMode(QAbstractItemView::InternalMove);
    m_modelList->setDefaultDropAction(Qt::MoveAction);
    m_modelList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_modelList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    v->addWidget(m_modelList, 1);
    m_emptyHint = ui::hint("Add a model to start. Each one is a driver in a box; "
                           "they are drawn together so you can compare them.");
    v->addWidget(m_emptyHint);

    auto grid = [v](std::initializer_list<QPushButton *> btns) {
        auto *g = new QGridLayout;
        g->setSpacing(5);
        int i = 0;
        for (QPushButton *b : btns) { g->addWidget(b, i / 2, i % 2); ++i; }
        v->addLayout(g);
    };
    auto *add = mkQuiet("Add", "Add a new sealed box to the list");
    auto *dup = mkQuiet("Duplicate", "Copy the selected model, to try a variation");
    auto *ren = mkQuiet("Rename…");
    auto *rem = mkQuiet("Remove", "Take the selected model off the list");
    grid({add, dup, ren, rem});
    connect(add, &QPushButton::clicked, this, &EnclosureWidget::onAddModel);
    connect(dup, &QPushButton::clicked, this, &EnclosureWidget::onDuplicateModel);
    connect(ren, &QPushButton::clicked, this, &EnclosureWidget::onRenameModel);
    connect(rem, &QPushButton::clicked, this, &EnclosureWidget::onRemoveModel);

    v->addSpacing(8);
    v->addWidget(ui::section("Files"));
    auto *openP = mkQuiet("Open project…", "Open every model of a project (.tsproj, Ctrl+O)");
    auto *saveP = mkQuiet("Save project…", "Save every model in the list (.tsproj, Ctrl+S)");
    auto *openM = mkQuiet("Open model…",   "Add one saved model to the list (.tsbox)");
    auto *saveM = mkQuiet("Save model…",   "Save the selected model on its own (.tsbox)");
    for (auto *b : {openP, saveP, openM, saveM}) b->setStyleSheet("padding:3px 4px;");
    grid({openP, saveP, openM, saveM});
    m_btnExportPdf = mkQuiet("Export PDF report…", "A report comparing every model in the list");
    v->addWidget(m_btnExportPdf);
    connect(openP, &QPushButton::clicked, this, &EnclosureWidget::onLoadProject);
    connect(saveP, &QPushButton::clicked, this, &EnclosureWidget::onSaveProject);
    connect(openM, &QPushButton::clicked, this, &EnclosureWidget::onLoadModel);
    connect(saveM, &QPushButton::clicked, this, &EnclosureWidget::onSaveModel);
    connect(m_btnExportPdf, &QPushButton::clicked, this, &EnclosureWidget::onExportPdf);

    m_statusLbl = ui::text({}, "ok");
    m_statusLbl->setWordWrap(true);
    m_statusLbl->hide();
    v->addWidget(m_statusLbl);

    connect(m_modelList, &QListWidget::currentRowChanged,
            this, &EnclosureWidget::onModelSelected);
    // A click on the dot shows or hides the model (see eventFilter); a click
    // anywhere else on the row selects it.
    m_modelList->viewport()->installEventFilter(this);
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
    return panel;
}

// ── Plots ────────────────────────────────────────────────────────
PlotBase *EnclosureWidget::plot(int tab) const
{
    switch (tab) {
    case TabSpl:        return m_splPlot;
    case TabExcursion:  return m_excPlot;
    case TabPortSpeed:  return m_pvPlot;
    case TabAmpLoad:    return m_vpPlot;
    case TabGroupDelay: return m_gdPlot;
    case TabMaxSpl:     return m_maxPlot;
    }
    return nullptr;
}

QWidget *EnclosureWidget::buildPlotPanel()
{
    m_splPlot = new ResponsePlot;
    m_gdPlot  = new GroupDelayPlot;
    m_vpPlot  = new VoltagePlot;
    m_excPlot = new ExcursionPlot;
    m_pvPlot  = new PortVelocityPlot;
    m_pvPlot->setObjectName("encPortSpeedPlot");
    m_maxPlot = new MaxSplPlot;

    auto *panel = new QWidget;
    auto *v = new QVBoxLayout(panel);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    // Tabs: first the four that answer "what happens at this power", then the
    // two that do not depend on it.
    m_plotTabs = new QTabBar;
    m_plotTabs->setObjectName("encPlotTabs");
    m_plotTabs->setExpanding(false);
    m_plotTabs->setDrawBase(false);
    m_plotStack = new QStackedWidget;
    struct { const char *name, *tip; } const tabs[] = {
        {"SPL",         "Level against frequency at the applied power"},
        {"EXCURSION",   "How far the cone travels at the applied power, against Xmax"},
        {"PORT SPEED",  "Air speed in the port at the applied power, against its noise limit"},
        {"AMP LOAD",    "Voltage, current and impedance the amplifier sees"},
        {"GROUP DELAY", "How late each frequency arrives"},
        {"MAX SPL",     "The loudest the system can play before Xmax, port noise or heat"} };
    for (int i = 0; i < 6; ++i) {
        m_plotTabs->addTab(tabs[i].name);
        m_plotTabs->setTabToolTip(i, tabs[i].tip);
        m_plotStack->addWidget(plot(i));
        connect(plot(i), &PlotBase::scaleEdited, this,
                [this, i](bool done) { onScaleEdited(plot(i), done); });
    }
    m_plotTabs->setTabEnabled(TabPortSpeed, false);

    // Scale locks belong to the plot on show, so they sit with the tabs.
    m_lockLevel = new QCheckBox("dB");
    m_lockFreq  = new QCheckBox("Hz");
    m_lockLevel->setObjectName("encLockLevel");
    m_lockFreq->setObjectName("encLockFreq");
    m_lockLevel->setToolTip(
        "Ticked: this plot's scale stays where it is. Clear it to follow the curves.\n"
        "You can also drag the numbers beside the plot, or turn the wheel over them;\n"
        "that ticks this box. Double-click the numbers to go back to automatic.");
    m_lockFreq->setToolTip(
        "Ticked: the frequency range stays as set, on every plot.\n"
        "Drag the frequencies under the plot to change it; double-click them\n"
        "to go back to 10 Hz to 1 kHz.");
    auto *top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 16, 0);
    top->setSpacing(10);
    top->addWidget(m_plotTabs);
    top->addStretch();
    top->addWidget(ui::text("Lock scale", "field"));
    top->addWidget(m_lockLevel);
    top->addWidget(m_lockFreq);
    v->addLayout(top);
    v->addWidget(mkRule());

    // Operating conditions: one bar for all plots, so nothing jumps and there
    // is only one power to set.
    m_power = mkSpin<NoScrollSpinBox>(0.1, 10000.0, 1, 1.0, "W", 100.0);
    m_power->setObjectName("encPower");
    m_power->setFixedWidth(ui::kFieldW);
    m_perDriver = new QRadioButton("per driver");
    auto *total = new QRadioButton("in total");
    m_perDriver->setChecked(true);
    m_perDriver->setToolTip("Every driver gets this power");
    total->setToolTip("The drivers share this power");
    m_powerBox = new QWidget;
    {
        auto *h = new QHBoxLayout(m_powerBox);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(10);
        h->addWidget(ui::text("Applied power", "field"));
        h->addWidget(m_power);
        h->addWidget(m_perDriver);
        h->addWidget(total);
    }
    m_powerNote  = ui::text({}, "hint");
    m_cabinCombo = mkCombo({});
    m_cabinCombo->setFixedWidth(160);
    m_cabinCombo->setToolTip(
        "Add a vehicle's low-frequency gain to the SPL curves. Choose Manage…\n"
        "to make one from a nearfield and a listening-position REW sweep.\n"
        "Valid below 80 Hz.");
    m_cabinBox = new QWidget;
    {
        auto *h = new QHBoxLayout(m_cabinBox);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(10);
        h->addWidget(ui::text("Cabin gain", "field"));
        h->addWidget(m_cabinCombo);
    }
    auto *bar = new QWidget;
    bar->setFixedHeight(ui::kFieldH + 14);       // same height on every tab
    auto *h = new QHBoxLayout(bar);
    h->setContentsMargins(ui::kPad, 0, 16, 0);
    h->addWidget(m_powerBox);
    h->addWidget(m_powerNote);
    h->addStretch();
    h->addWidget(m_cabinBox);
    v->addWidget(bar);
    v->addWidget(m_plotStack, 1);

    connect(m_plotTabs,   &QTabBar::currentChanged, this, &EnclosureWidget::onPlotTabChanged);
    connect(m_power,      &QDoubleSpinBox::valueChanged, this, &EnclosureWidget::applyPower);
    connect(m_perDriver,  &QRadioButton::toggled, this, &EnclosureWidget::applyPerDriverMode);
    connect(m_cabinCombo, &QComboBox::currentIndexChanged,
            this, &EnclosureWidget::onCabinComboChanged);
    connect(m_lockLevel, &QCheckBox::clicked, this, [this](bool on) {
        PlotBase *p = plot(m_plotTabs->currentIndex());
        p->setLevelsLocked(on);
        onScaleEdited(p, true);
    });
    connect(m_lockFreq, &QCheckBox::clicked, this, [this](bool on) {
        PlotBase *p = plot(m_plotTabs->currentIndex());
        p->setFreqLocked(on);
        onScaleEdited(p, true);
    });
    applyPower(m_power->value());
    applyPerDriverMode(true);
    return panel;
}

void EnclosureWidget::applyPower(double watts)
{
    for (int i = TabSpl; i <= TabAmpLoad; ++i) plot(i)->setPower(watts);
}

void EnclosureWidget::applyPerDriverMode(bool on)
{
    for (int i = TabSpl; i <= TabAmpLoad; ++i) plot(i)->setPerDriverMode(on);
}

void EnclosureWidget::onPlotTabChanged(int tab)
{
    if (tab < 0) return;
    m_plotStack->setCurrentIndex(tab);
    const bool powered = tab <= TabAmpLoad;
    m_powerBox->setVisible(powered);
    m_powerNote->setVisible(!powered);
    m_powerNote->setText(tab == TabMaxSpl
        ? "The highest level the system can reach at each frequency. Applied power plays no part."
        : "Applied power plays no part in this plot.");
    m_cabinBox->setVisible(tab == TabSpl);
    updateScaleLocks();
}

void EnclosureWidget::onScaleEdited(PlotBase *source, bool done)
{
    // One frequency range for every plot; level scales belong to their plot.
    const auto freq = source->axisRange(AxisId::Freq);
    for (int i = 0; i < 6; ++i)
        if (plot(i) != source) plot(i)->setAxisRange(AxisId::Freq, freq);
    updateScaleLocks();
    if (!done) return;

    PlotRangeSettings r;
    auto store = [](const std::optional<axisscale::Range> &v,
                    std::optional<double> &lo, std::optional<double> &hi) {
        if (v) { lo = v->lo; hi = v->hi; }
    };
    store(m_splPlot->axisRange(AxisId::Y),  r.splMin,  r.splMax);
    store(m_gdPlot ->axisRange(AxisId::Y),  r.gdMin,   r.gdMax);
    store(m_vpPlot ->axisRange(AxisId::Y),  r.voltMin, r.voltMax);
    store(m_vpPlot ->axisRange(AxisId::Y2), r.ampMin,  r.ampMax);
    store(m_vpPlot ->axisRange(AxisId::Y3), r.ohmMin,  r.ohmMax);
    store(m_excPlot->axisRange(AxisId::Y),  r.excMin,  r.excMax);
    store(m_pvPlot ->axisRange(AxisId::Y),  r.pvMin,   r.pvMax);
    store(m_maxPlot->axisRange(AxisId::Y),  r.maxMin,  r.maxMax);
    store(freq, r.freqMin, r.freqMax);
    m_plotRanges = r;
    r.save();
}

void EnclosureWidget::setPlotRanges(const PlotRangeSettings &r)
{
    using R = PlotRangeSettings;
    m_plotRanges = r;
    m_splPlot->setAxisRange(AxisId::Y,  R::pair(r.splMin,  r.splMax));
    m_gdPlot ->setAxisRange(AxisId::Y,  R::pair(r.gdMin,   r.gdMax));
    m_vpPlot ->setAxisRange(AxisId::Y,  R::pair(r.voltMin, r.voltMax));
    m_vpPlot ->setAxisRange(AxisId::Y2, R::pair(r.ampMin,  r.ampMax));
    m_vpPlot ->setAxisRange(AxisId::Y3, R::pair(r.ohmMin,  r.ohmMax));
    m_excPlot->setAxisRange(AxisId::Y,  R::pair(r.excMin,  r.excMax));
    m_pvPlot ->setAxisRange(AxisId::Y,  R::pair(r.pvMin,   r.pvMax));
    m_maxPlot->setAxisRange(AxisId::Y,  R::pair(r.maxMin,  r.maxMax));
    for (int i = 0; i < 6; ++i)
        plot(i)->setAxisRange(AxisId::Freq, R::pair(r.freqMin, r.freqMax));
    updateScaleLocks();
}

void EnclosureWidget::updateScaleLocks()
{
    const PlotBase *p = plot(m_plotTabs->currentIndex());
    const QSignalBlocker a(m_lockLevel), b(m_lockFreq);
    m_lockLevel->setText(p->levelUnit());
    m_lockLevel->setChecked(p->levelsLocked());
    m_lockFreq->setChecked(p->freqLocked());
}

// ── Driver tab ───────────────────────────────────────────────────
QWidget *EnclosureWidget::buildDriverTab()
{
    auto changed = &EnclosureWidget::onParamChanged;

    auto *g = m_driverGrid = new ui::FormGrid(2);
    m_driverCombo = mkCombo({});
    m_driverCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    g->wide("Driver", m_driverCombo);
    m_numDrivers = mkCount(1, 16);
    m_vcTypeLbl  = ui::text({}, "hint");
    m_numDriversLbl = g->row("Quantity", {m_numDrivers, m_vcTypeLbl});

    auto *wiring = new QWidget;
    {
        auto *h = new QHBoxLayout(wiring);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(8);
        m_wiringGroup = new QButtonGroup(this);
        struct { const char *name, *tip; } const w[] = {
            {"Series",   "Voice coils one after another on one amplifier"},
            {"Parallel", "Voice coils side by side on one amplifier"},
            {"Separate", "Every driver on its own amplifier"} };
        for (int i = 0; i < 3; ++i) {
            auto *b = new QRadioButton(w[i].name);
            b->setToolTip(w[i].tip);
            m_wiringGroup->addButton(b, i);
            h->addWidget(b);
        }
        m_wiringGroup->button(0)->setChecked(true);
        h->addStretch();
    }
    g->wide("Wiring", wiring);

    m_mounting = mkCombo({"Normal", "Isobaric (pairs)"});
    g->wide("Mounting", m_mounting,
            "Isobaric: two drivers locked together by the air between them act as\n"
            "one. The same response in half the box volume, 3 dB less efficient,\n"
            "with twice the power handling.");
    m_isoInfoLbl = ui::text("Half the box, −3 dB, twice the power", "hint");
    g->wide("", m_isoInfoLbl);

    m_inAddedMass     = mkSpin<NoScrollSpinBox>(0.0, 999.0, 2, 0.5, "g", 0.0);
    m_addedMassEffLbl = ui::text({}, "hint");
    g->row("Added mass", {m_inAddedMass, m_addedMassEffLbl},
           "Extra mass on the cone, such as a felt ring.\n"
           "Lowers fs and raises Qts; Vas, BL, Sd and Re stay as they are.");

    m_hpfOrder = mkCombo({"Off", "12 dB/oct", "24 dB/oct"});
    m_hpfFreq  = mkSpin<NoScrollSpinBox>(5.0, 120.0, 1, 1.0, "Hz", 20.0);
    g->row("Subsonic filter", {m_hpfOrder, m_hpfFreq},
           "High-pass filter ahead of the amplifier. Cuts cone travel and port\n"
           "speed below its corner. All plots include it except Max SPL.");

    // Thiele/Small values
    struct P { QString label; QDoubleSpinBox *&out; double lo, hi; int dec; const char *unit, *tip; };
    const P left[] = {
        {sym("f", "s"),  m_inFs,  1.0,  2000.0,  2, "Hz", "Free-air resonance"},
        {sym("Q", "ts"), m_inQts, 0.01, 50.0,    3, "",   "Total Q: Qes and Qms together"},
        {sym("Q", "es"), m_inQes, 0.01, 50.0,    3, "",   "Electrical Q"},
        {sym("Q", "ms"), m_dpQms, 0.01, 500.0,   3, "",   "Mechanical Q"},
        {sym("V", "as"), m_inVas, 0.01, 99999.0, 2, "L",  "Air volume as springy as the suspension"} };
    const P right[] = {
        {sym("R", "e"),  m_dpRe,  0.01, 100.0,   2, "Ω",   "Voice coil DC resistance"},
        {"BL",           m_dpBL,  0.01, 200.0,   2, "Tm",  "Motor strength"},
        {sym("M", "ms"), m_dpMms, 0.01, 999.0,   2, "g",   "Moving mass, air load included"},
        {sym("S", "d"),  m_dpSd,  0.1,  9999.0,  1, "cm²", "Cone area"} };
    auto column = [&](const P *first, const P *last) {
        auto *f = new ui::FormGrid(1, 96);
        for (const P *p = first; p != last; ++p) {
            p->out = mkSpin<NoScrollSpinBox>(p->lo, p->hi, p->dec, p->dec > 1 ? 0.1 : 1.0,
                                             QString::fromUtf8(p->unit), p->lo);
            p->out->setSpecialValueText("–");             // nothing entered
            f->row(p->label, {p->out}, p->tip);
            if (auto *le = p->out->findChild<QLineEdit *>()) le->installEventFilter(this);
            connect(p->out, &QDoubleSpinBox::valueChanged, this, changed);
        }
        return f;
    };
    auto *values = new QWidget;
    {
        auto *h = new QHBoxLayout(values);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(18);
        h->addWidget(column(std::begin(left),  std::end(left)),  0, Qt::AlignTop);
        h->addWidget(column(std::begin(right), std::end(right)), 0, Qt::AlignTop);
    }
    m_btnViewDriver = mkQuiet("Details…", "Everything the database knows about this driver");
    m_btnEditTs  = mkQuiet("Edit values", "Change these values for this model only.\n"
                                          "The driver database stays as it is.");
    m_btnEditTs->setCheckable(true);
    m_btnResetTs = mkQuiet("Reset", "Go back to the values in the driver database");
    m_tsStateLbl = ui::text({}, "hint");
    auto *tools = new QWidget;
    {
        auto *h = new QHBoxLayout(tools);
        h->setContentsMargins(0, 2, 0, 0);
        h->setSpacing(ui::kColGap);
        h->addWidget(m_btnEditTs);
        h->addWidget(m_btnResetTs);
        h->addWidget(m_btnViewDriver);
    }

    connect(m_driverCombo,   &QComboBox::currentIndexChanged, this, &EnclosureWidget::onDriverChanged);
    connect(m_btnViewDriver, &QPushButton::clicked, this, &EnclosureWidget::onViewDriverParams);
    connect(m_btnResetTs,    &QPushButton::clicked, this, &EnclosureWidget::onResetToDriver);
    connect(m_btnEditTs, &QPushButton::toggled, this,
            [this](bool on) { on ? unlockTsFields() : lockTsFields(); });
    connect(m_numDrivers,  &QSpinBox::valueChanged,         this, changed);
    connect(m_wiringGroup, &QButtonGroup::idClicked,        this, changed);
    connect(m_mounting,    &QComboBox::currentIndexChanged, this, changed);
    connect(m_hpfOrder,    &QComboBox::currentIndexChanged, this, changed);
    connect(m_inAddedMass, &QDoubleSpinBox::valueChanged,   this, changed);
    connect(m_hpfFreq,     &QDoubleSpinBox::valueChanged,   this, changed);

    return rowOf({ui::group("Setup", {g}), ui::group("Driver values", {values, tools, m_tsStateLbl})});
}

// ── Enclosure tab ────────────────────────────────────────────────
QWidget *EnclosureWidget::buildEnclosureTab()
{
    auto changed = &EnclosureWidget::onParamChanged;

    auto *g = m_boxGrid = new ui::FormGrid(2);
    m_encType = mkCombo({"Sealed", "Vented (ported)", "Bandpass, 4th order",
                         "Bandpass, 6th order", "Infinite baffle", "Transmission line"});
    m_encType->setObjectName("encType");
    g->wide("Type", m_encType);

    m_colMain  = ui::text({}, "column");
    m_colFront = ui::text({}, "column");
    g->row("", {m_colMain, m_colFront});

    m_volume      = mkSpin(1.0, 10000.0, 2, 1.0, "L", 40.0);
    m_volumeFront = mkSpin(1.0, 10000.0, 2, 1.0, "L", 40.0);
    m_volume->setObjectName("encVolume");
    m_volumeFront->setObjectName("encVolumeFront");
    g->row("Volume", {m_volume, m_volumeFront},
           "Net air volume: without the driver, port and bracing");
    m_inFb      = mkSpin(1.0, 1000.0, 1, 0.5, "Hz", 35.0);
    m_inFbFront = mkSpin(1.0, 1000.0, 1, 0.5, "Hz", 60.0);
    m_inFb->setObjectName("encTuning");
    m_inFbFront->setObjectName("encTuningFront");
    g->row(QStringLiteral("Tuning ") + sym("f", "b"), {m_inFb, m_inFbFront},
           "Frequency the port is tuned to. The Port tab says how long that makes it.");
    m_inQL      = mkSpin(0.5, 50.0, 1, 0.5, "", 7.0);
    m_inQLFront = mkSpin(0.5, 50.0, 1, 0.5, "", 7.0);
    g->row(QStringLiteral("Losses ") + sym("Q", "L"), {m_inQL, m_inQLFront},
           "Air leaks and absorption. 7 suits most boxes; lower is leakier.");
    m_stuffing      = mkSpin(0.0, 30.0, 1, 1.0, "kg/m³", 0.0);
    m_stuffingFront = mkSpin(0.0, 30.0, 1, 1.0, "kg/m³", 0.0);
    for (auto *s : {m_stuffing, m_stuffingFront}) s->setSpecialValueText("none");
    m_stuffing->setObjectName("encStuffing");
    m_stuffingFront->setObjectName("encStuffingFront");
    g->row("Stuffing", {m_stuffing, m_stuffingFront},
           "Polyester wool spread evenly through the box, in kg/m³: the same\n"
           "number as grams per litre. The box then acts a little larger and its\n"
           "resonance is damped. 8 is light, 16 a normal fill, over 20 heavy.\n"
           "In a ported chamber it also takes a little off the port's output:\n"
           "line that one lightly, and keep the wool clear of the port.");

    m_boxDimsRow = new QWidget;
    {
        const QString tip =
            "Inside width, height and depth of the box in mm (optional).\n"
            "Any left on \"auto\" is worked out from the volume. They shape the\n"
            "drawing and its fit checks only: the simulation always uses the\n"
            "volume. For a bandpass they are the whole box, both chambers.";
        auto *h = new QHBoxLayout(m_boxDimsRow);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(ui::kColGap);
        struct { const char *axis; QDoubleSpinBox *&out; } const dims[] =
            { {"W", m_boxW}, {"H", m_boxH}, {"D", m_boxD} };
        for (auto &d : dims) {
            d.out = mkSpin(0.0, 5000.0, 0, 5.0, "", 0.0);
            d.out->setPrefix(QString(d.axis) + ' ');
            d.out->setSpecialValueText(QString(d.axis) + " auto");     // 0 = not entered
            d.out->setToolTip(tip);
            h->addWidget(d.out, 1);
        }
        g->wide("Inside size, mm", m_boxDimsRow, tip);
    }

    // Transmission line: the duct
    m_lineLength = mkSpin(0.10, 10.00, 2, 0.05, "m", 1.20);
    m_lineShape  = mkCombo({"Round", "Rectangular"});
    g->row("Line length", {m_lineLength, nullptr}, "Length of the air path, along its middle");
    g->row("Shape", {m_lineShape, nullptr});
    m_lineDiameter = mkSpin(20.0, 600.0, 1, 5.0, "mm", 100.0);
    m_lineW        = mkSpin(20.0, 1000.0, 0, 10.0, "mm", 200.0);
    m_lineH        = mkSpin(20.0, 1000.0, 0, 10.0, "mm", 100.0);
    g->row("Bore Ø", {m_lineDiameter, nullptr}, "Inside diameter at the driver end");
    g->row("Bore W × H", {m_lineW, m_lineH}, "Inside width and height at the driver end");
    m_lineMouth  = mkSpin(0.0, 600.0,  0, 5.0,  "mm", 0.0);
    m_lineMouthW = mkSpin(0.0, 1000.0, 0, 10.0, "mm", 0.0);
    m_lineMouthH = mkSpin(0.0, 1000.0, 0, 10.0, "mm", 0.0);
    for (auto *s : {m_lineMouth, m_lineMouthW, m_lineMouthH}) s->setSpecialValueText("same");
    const QString mouthTip = "Size of the open end. The line tapers from the bore to this.\n"
                             "\"same\" keeps it straight; smaller tunes the line lower.";
    g->row("Mouth Ø", {m_lineMouth, nullptr}, mouthTip);
    g->row("Mouth W × H", {m_lineMouthW, m_lineMouthH}, mouthTip);

    m_boxNote = ui::hint("No box to size: the driver works into an endless volume, "
                         "such as a wall with a large room behind it.");
    m_boxNote->setFixedWidth(ui::kSpan2W + 90);
    g->full(m_boxNote);

    // Suggested sizes
    auto *buttons = new QWidget;
    {
        auto *v = new QVBoxLayout(buttons);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(6);
        for (int i = 0; i < int(m_suggestBtn.size()); ++i) {
            auto *b = m_suggestBtn[i] = new ui::SuggestionButton;
            b->setObjectName(QString("encSuggest%1").arg(i));
            v->addWidget(b);
            connect(b, &QPushButton::clicked, this, [this, i] { applySuggestion(i); });
        }
        auto *target = new ui::FormGrid(2);
        m_loudFreq   = mkSpin(5.0, 200.0, 1, 1.0, "Hz", 30.0);
        m_loudVolume = mkSpin(1.0, 10000.0, 0, 5.0, "L", 50.0);
        m_loudVolume->setPrefix("max ");
        m_loudFreq->setObjectName("encLoudFreq");
        m_loudVolume->setObjectName("encLoudVolume");
        target->row("Loudest at", {m_loudFreq, m_loudVolume},
                    "The frequency to play as loud as possible, and the largest box\n"
                    "you have room for (net volume). The driver is taken to its Xmax,\n"
                    "its rated power or the air speed the port allows, whichever\n"
                    "comes first. The port is the one set on the Port tab.");
        m_loudRow = target;
        v->addWidget(target);
        m_suggestNote = ui::hint();
        m_suggestNote->setFixedWidth(ui::kSpan2W + 16);
        v->addWidget(m_suggestNote);
    }
    m_suggestGroup = ui::group("Size it for…", {buttons});

    // Transmission line: what is in it
    auto *l = m_lineGrid = new ui::FormGrid(2);
    m_lineStuffing = mkSpin(0.0, 30.0, 1, 1.0, "kg/m³", 0.0);
    m_lineStuffing->setSpecialValueText("none");
    m_lineStuffing->setObjectName("encLineStuffing");
    l->row("Stuffing", {m_lineStuffing, nullptr},
           "Polyester wool in the line. Smooths the ripples above the quarter-wave\n"
           "frequency. 8 to 16 kg/m³ is typical, 20 and up is heavy.");
    m_lineOffset      = mkSpin(0.0, 45.0, 2, 0.5, "%", 0.0);
    m_lineOffset2     = mkSpin(0.0, 45.0, 2, 0.5, "%", 0.0);
    m_lineOffsetInfo  = ui::text({}, "hint");
    m_lineOffset2Info = ui::text({}, "hint");
    for (auto *s : {m_lineOffset, m_lineOffset2}) s->setSpecialValueText("at end");
    l->row("Driver position", {m_lineOffset, m_lineOffsetInfo},
           "Distance from the closed end, in % of the length. Moving the driver\n"
           "along the line cancels some of its ripples; 33 % removes the third.");
    l->row("Driver 2 position", {m_lineOffset2, m_lineOffset2Info},
           "Second driver, measured from its own end of the line");
    m_lineEnd = mkCombo({"Open", "Closed"});
    l->wide("Far end", m_lineEnd,
            "Open: the rear wave leaves through the mouth (quarter-wave line).\n"
            "Closed: a sealed box the shape of a pipe.\n"
            "Drivers at each end (isobaric mounting only): a closed line with a\n"
            "driver at both ends, both fronts facing the room.");
    m_lineFlipChk = new QCheckBox("Reverse the second driver");
    l->wide("", m_lineFlipChk,
            "Push-pull: the drivers move air through the line instead of\n"
            "compressing it. A symmetric pair then cancels itself in the room.");
    m_lineGroup = ui::group("Driver and filling", {l});

    for (auto *s : {m_volume, m_volumeFront, m_inFb, m_inFbFront, m_inQL, m_inQLFront,
                    m_stuffing, m_stuffingFront,
                    m_loudFreq, m_loudVolume,
                    m_boxW, m_boxH, m_boxD, m_lineLength, m_lineDiameter, m_lineW, m_lineH,
                    m_lineMouth, m_lineMouthW, m_lineMouthH, m_lineStuffing,
                    m_lineOffset, m_lineOffset2})
        connect(s, &QDoubleSpinBox::valueChanged, this, changed);
    connect(m_encType,     &QComboBox::currentIndexChanged, this, &EnclosureWidget::onEncTypeChanged);
    connect(m_lineShape,   &QComboBox::currentIndexChanged, this, changed);
    connect(m_lineEnd,     &QComboBox::currentIndexChanged, this, changed);
    connect(m_lineFlipChk, &QCheckBox::toggled,             this, changed);

    return rowOf({ui::group("Enclosure", {g}), m_suggestGroup, m_lineGroup});
}

// ── Port tab ─────────────────────────────────────────────────────
void EnclosureWidget::buildPortColumn(int i)
{
    PortColumn &c = m_port[i];
    c.head  = ui::text({}, "column");
    c.fb    = mkSpin(1.0, 1000.0, 1, 0.5, "Hz", 35.0);
    c.count = mkCount(1, 8);
    c.shape = mkCombo({"Round", "Rectangular"});
    c.diam  = mkSpin(10.0, 400.0, 0, 5.0, "mm", 75.0);
    c.w     = mkSpin(10.0, 1000.0, 0, 1.0, "", 100.0);
    c.h     = mkSpin(10.0, 1000.0, 0, 1.0, "", 50.0);
    c.rect  = new QWidget;
    auto *rh = new QHBoxLayout(c.rect);
    rh->setContentsMargins(0, 0, 0, 0);
    rh->setSpacing(4);
    rh->addWidget(c.w, 1);
    rh->addWidget(c.h, 1);
    c.wall   = mkSpin(0.5, 50.0, 1, 1.0, "mm", 3.0);
    c.walls  = mkCombo({"None", "1", "2", "3"});
    c.flare  = mkCombo({"None", "One", "Both"});
    c.insert = mkSpin<NoScrollSpinBox>(0.0, 1000.0, 0, 5.0, "mm", 0.0);
    c.slider = new QSlider(Qt::Horizontal);
    c.slider->setRange(0, 100);
    c.slider->setFixedHeight(14);
    c.brace  = mkSpin<NoScrollSpinBox>(0.0, 10000.0, 1, 10.0, "cm²", 0.0);
    c.brace->setSpecialValueText("none");

    c.outHead    = ui::text({}, "column");
    c.outLength  = ui::text("–", "key");
    c.outArea    = ui::text("–", "value");
    c.outAir     = ui::text("–", "value");
    c.outDispl   = ui::text("–", "value");
    c.outSurface = ui::text("–", "value");
    c.outPipe1   = ui::text("–", "value");
    c.outPipe2   = ui::text("–", "value");
    if (i == 0) {
        c.shape->setObjectName("encPortShape");
        c.diam->setObjectName("encPortDiameter");
        c.outLength->setObjectName("encPortLength");
        c.slider->setObjectName("encPortInsertSlider");
        c.insert->setObjectName("encPortInsert");
        c.fb->setObjectName("encPortTuning");
    }

    auto changed = &EnclosureWidget::onParamChanged;
    for (auto *s : {c.diam, c.w, c.h, c.wall, c.insert, c.brace})
        connect(s, &QDoubleSpinBox::valueChanged, this, changed);
    for (auto *s : {c.shape, c.walls, c.flare})
        connect(s, &QComboBox::currentIndexChanged, this, changed);
    connect(c.count, &QSpinBox::valueChanged, this, changed);
    // The tuning lives on the Enclosure tab; this is the same value again,
    // here because it decides the length.
    connect(c.fb, &QDoubleSpinBox::valueChanged, this, [this, i](double v) {
        const BoxModel *m = active();
        if (!m) return;
        put(i == 1 || isBP4(*m) ? m_inFbFront : m_inFb, v);
        onParamChanged();
    });
    connect(c.slider, &QSlider::valueChanged, this, [this, i](int pct) {
        put(m_port[i].insert, pct / 100.0 * m_port[i].insert->maximum());
        onParamChanged();
    });
}

QWidget *EnclosureWidget::buildPortTab()
{
    buildPortColumn(0);
    buildPortColumn(1);
    PortColumn &a = m_port[0], &b = m_port[1];

    auto *g = m_portGrid = new ui::FormGrid(2);
    g->row("", {a.head, b.head});
    g->row(QStringLiteral("Tuning ") + sym("f", "b"), {a.fb, b.fb},
           "Same value as on the Enclosure tab");
    g->row("Number of ports", {a.count, b.count}, "Identical ports, all in the same chamber");
    g->row("Shape", {a.shape, b.shape});
    g->row("Inner Ø", {a.diam, b.diam}, "Bore of the tube");
    g->row("W × H, mm", {a.rect, b.rect}, "Inside width and height of the slot");
    g->row("Tube wall", {a.wall, b.wall}, "Wall thickness of the tube");
    g->row("Box walls shared", {a.walls, b.walls},
           "How many walls of the box the inner end of the slot runs along.\n"
           "Each one makes the port act a little longer.");
    g->row("Flared ends", {a.flare, b.flare},
           "Rounded ends allow about 65 % more air speed before the port is heard.\n"
           "The length is measured from the middle of each flare.");
    g->row("Inside the box", {a.insert, b.insert},
           "How much of the tube is inside the box. The rest sticks out of the front.");
    g->row("", {a.slider, b.slider}, "Share of the port length that is inside the box");
    g->row("Bracing surface", {a.brace, b.brace},
           "Optional: extra surface in the port, such as a brace.\n"
           "Only added to the inner surface shown on the right.");

    auto *o = m_portOut = new ui::FormGrid(2);
    o->row("", {a.outHead, b.outHead});
    o->row("Length", {a.outLength, b.outLength}, "Cut the port to this length");
    o->row("Area", {a.outArea, b.outArea}, "Cross-section of one port");
    o->row("Air inside", {a.outAir, b.outAir}, "Air volume in the bore, all ports");
    o->row("Taken from box", {a.outDispl, b.outDispl},
           "Space the tube takes up inside the box. Add it to the box volume.");
    o->row("Inner surface", {a.outSurface, b.outSurface}, "Of one port");
    o->row("1st pipe resonance", {a.outPipe1, b.outPipe1},
           "The port rings like an organ pipe from here up.\n"
           "Keep it well above the range you use.");
    o->row("2nd pipe resonance", {a.outPipe2, b.outPipe2},
           "The next one, at twice the first.");

    return rowOf({ui::group("Port", {g}), ui::group("To build", {o})});
}

// ── Results and drawing ──────────────────────────────────────────
QWidget *EnclosureWidget::buildResultsPanel()
{
    auto *w = new QWidget;
    w->setObjectName("encParamPanel");
    auto *h = new QHBoxLayout(w);
    h->setContentsMargins(ui::kPad, ui::kPad - 2, 0, 0);
    h->setSpacing(ui::kPad);

    auto *left = new QWidget;
    auto *v = new QVBoxLayout(left);
    v->setContentsMargins(0, 0, 6, ui::kPad);
    v->setSpacing(ui::kRowGap + 1);
    v->addWidget(ui::section("Results"));
    auto *g = new QGridLayout;
    g->setHorizontalSpacing(6);
    g->setVerticalSpacing(ui::kRowGap);
    g->setColumnStretch(0, 1);
    for (int r = 0; r < int(m_results.size()); ++r) {
        ResultRow &row = m_results[r];
        row.label = ui::text({}, "field");
        row.value = ui::text({}, "key");
        row.unit  = ui::text({}, "unit");
        row.value->setObjectName(QString("encResult%1").arg(r));
        g->addWidget(row.label, r, 0, Qt::AlignLeft  | Qt::AlignVCenter);
        g->addWidget(row.value, r, 1, Qt::AlignRight | Qt::AlignVCenter);
        g->addWidget(row.unit,  r, 2, Qt::AlignLeft  | Qt::AlignVCenter);
    }
    v->addLayout(g);
    m_paramWarnLbl = ui::text({}, "warn");
    m_paramWarnLbl->setWordWrap(true);
    m_paramWarnLbl->hide();
    v->addSpacing(6);
    v->addWidget(m_paramWarnLbl);
    v->addStretch();

    m_encDiagram = new DiagramView;
    m_encDiagram->setObjectName("encChambersDiagram");
    m_encDiagram->setMinimumSize(240, 190);
    m_encDiagram->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_encDiagram->setToolTip(
        "The box cut open from the side, to scale, front on the left.\n"
        "Its shape is assumed from the volume unless you enter the inside\n"
        "size on the Enclosure tab. Anything that does not fit is in red.");
    auto *scroll = scrollable(left);
    scroll->setFixedWidth(238);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    h->addWidget(scroll);
    h->addWidget(m_encDiagram, 1);
    return w;
}

// ═════════════════════════════════════════════════════════════════
//  Fields ↔ model
// ═════════════════════════════════════════════════════════════════
BoxModel *EnclosureWidget::active()
{
    return m_activeIdx >= 0 && m_activeIdx < m_models.size() ? &m_models[m_activeIdx] : nullptr;
}
const BoxModel *EnclosureWidget::active() const
{
    return const_cast<EnclosureWidget *>(this)->active();
}

// The model fields behind each column of the Port tab.
struct PortFields {
    int    BoxModel::*shape;
    double BoxModel::*width, BoxModel::*height;
    int    BoxModel::*walls, BoxModel::*count, BoxModel::*flare;
    double BoxModel::*wall, BoxModel::*insert, BoxModel::*brace;
};
static const PortFields kPortFields[2] = {
    {&BoxModel::portShape, &BoxModel::portWidth_mm, &BoxModel::portHeight_mm,
     &BoxModel::portWalls, &BoxModel::numPorts, &BoxModel::portFlare,
     &BoxModel::portWallThick_mm, &BoxModel::portInsertDepth_mm, &BoxModel::portExtraSurfArea_cm2},
    {&BoxModel::portFrontShape, &BoxModel::portFrontWidth_mm, &BoxModel::portFrontHeight_mm,
     &BoxModel::portFrontWalls, &BoxModel::numPortsFront, &BoxModel::portFrontFlare,
     &BoxModel::portFrontWallThick_mm, &BoxModel::portFrontInsertDepth_mm,
     &BoxModel::portFrontExtraSurfArea_cm2} };

void EnclosureWidget::onParamChanged()
{
    BoxModel *mp = m_updating ? nullptr : active();
    if (!mp) return;
    BoxModel &m = *mp;

    m.fs     = m_inFs->value();    m.Vas_L = m_inVas->value();
    m.Qts    = m_inQts->value();   m.Qes   = m_inQes->value();
    m.Qms    = m_dpQms->value();   m.Re    = m_dpRe->value();
    m.mms_g  = m_dpMms->value();   m.BL    = m_dpBL->value();
    m.Sd_cm2 = m_dpSd->value();
    m.numDrivers  = m_numDrivers->value();
    m.wiringMode  = static_cast<BoxModel::WiringMode>(m_wiringGroup->checkedId());
    m.mounting    = m_mounting->currentIndex() == 1 ? BoxModel::Mounting::Isobaric
                                                    : BoxModel::Mounting::Normal;
    m.addedMass_g = m_inAddedMass->value();
    m.hpfOrder    = m_hpfOrder->currentIndex() * 2;
    m.hpfFreq     = m_hpfFreq->value();

    m.volumeL = m_volume->value();   m.volumeFront_L = m_volumeFront->value();
    m.fb      = m_inFb->value();     m.fbFront       = m_inFbFront->value();
    m.QL      = m_inQL->value();     m.QLFront       = m_inQLFront->value();
    m.stuffing_kgm3      = m_stuffing->value();
    m.stuffingFront_kgm3 = m_stuffingFront->value();
    m.loudFreq_Hz        = m_loudFreq->value();
    m.loudMaxVolume_L    = m_loudVolume->value();
    m.boxWidth_mm  = m_boxW->value();
    m.boxHeight_mm = m_boxH->value();
    m.boxDepth_mm  = m_boxD->value();

    if (isTL(m)) {
        m.lineLength_cm         = m_lineLength->value() * 100.0;
        m.lineShape             = m_lineShape->currentIndex();
        m.lineDiameter_mm       = m_lineDiameter->value();
        m.lineWidth_mm          = m_lineW->value();
        m.lineHeight_mm         = m_lineH->value();
        m.lineMouthDiameter_mm  = m_lineMouth->value();
        m.lineMouthWidth_mm     = m_lineMouthW->value();
        m.lineMouthHeight_mm    = m_lineMouthH->value();
        m.lineStuffing_kgm3     = m_lineStuffing->value();
        m.lineDriverOffset_pct  = m_lineOffset->value();
        m.lineDriver2Offset_pct = m_lineOffset2->value();
        const int end = m_lineEnd->currentIndex();          // open / closed / both ends
        m.lineDualDriver = end == 2 && mounting::isIsobaric(m) ? 1 : 0;
        m.lineClosedEnd  = end >= 1 ? 1 : 0;
        m.lineDualFlip   = m_lineFlipChk->isChecked() ? 1 : 0;
    }

    // A 4th-order bandpass has one port, in column 0 (see BoxModel).
    for (int i = 0; i < (isBP6(m) ? 2 : 1); ++i) {
        const PortColumn &c = m_port[i];
        const PortFields &f = kPortFields[i];
        m.*f.shape  = c.shape->currentIndex();
        m.*f.width  = m.*f.shape == 0 ? c.diam->value() : c.w->value();
        m.*f.height = c.h->value();
        m.*f.walls  = c.walls->currentIndex();
        m.*f.count  = c.count->value();
        m.*f.flare  = c.flare->currentIndex();
        m.*f.wall   = c.wall->value();
        m.*f.insert = c.insert->value();
        m.*f.brace  = c.brace->value();
    }

    showFieldsFor(m);
    activeModelEdited();
}

void EnclosureWidget::onEncTypeChanged(int index)
{
    BoxModel *m = m_updating ? nullptr : active();
    if (!m || index < 0) return;
    m->encType = kTypes[std::clamp(index, 0, 5)];
    showFieldsFor(*m);
    if (isTL(*m)) put(m_lineEnd, m->lineDualDriver && m_lineEnd->count() > 2 ? 2 : m->lineClosedEnd ? 1 : 0);
    activeModelEdited();
}

// Everything on screen that follows from the active model: its auto name, the
// port length and the drawing, the results, the suggestions, the list row and
// the plots. EVERY path that changes the active model's parameters ends here
// (typed edits, a suggested size, a type switch), so no readout can lag behind
// the model — an alignment that only recalculated and replotted once left the
// drawing, the port length and the name showing the previous box.
void EnclosureWidget::activeModelEdited()
{
    if (!active()) return;
    refreshAutoName(m_activeIdx);
    updatePortReadouts();          // may shorten the part of a port inside the box
    recalculate(m_activeIdx);
    updateResults();
    updateSuggestions();
    updateDriverState();
    updateParamWarnings();
    updateModelList();
    updatePlot();
}

void EnclosureWidget::loadModelIntoFields(int index)
{
    if (index < 0 || index >= m_models.size()) { clearFields(); return; }
    const BoxModel &m = m_models[index];
    lockTsFields();
    const bool wasUpdating = m_updating;
    m_updating = true;

    // Driver
    m_driverRecord.reset();
    if (m.driverId >= 0 && m_db && m_db->isOpen()) {
        const DriverRecord r = m_db->loadDriver(m.driverId);
        if (r.isValid()) m_driverRecord = r;
    }
    put(m_driverCombo, m.driverId >= 0 ? std::max(0, int(m_driverIds.indexOf(m.driverId))) : 0);
    m_driverCombo->setToolTip(m_driverCombo->currentText());
    put(m_inFs,  m.fs);     put(m_inVas, m.Vas_L);
    put(m_inQts, m.Qts);    put(m_inQes, m.Qes);
    put(m_dpQms, m.Qms);    put(m_dpRe,  m.Re);
    put(m_dpMms, m.mms_g);  put(m_dpBL,  m.BL);
    put(m_dpSd,  m.Sd_cm2);
    put(m_numDrivers, std::max(1, m.numDrivers));
    if (auto *b = m_wiringGroup->button(static_cast<int>(m.wiringMode))) b->setChecked(true);
    put(m_mounting, mounting::isIsobaric(m) ? 1 : 0);
    put(m_inAddedMass, m.addedMass_g);
    put(m_hpfOrder, std::clamp(m.hpfOrder / 2, 0, 2));
    put(m_hpfFreq, m.hpfFreq);
    m_vcTypeLbl->setText(!m.isDVC ? "single voice coil"
                         : m.dvcWiring == 0 ? "dual coil, series" : "dual coil, parallel");

    // Enclosure
    put(m_encType, int(std::find(std::begin(kTypes), std::end(kTypes), m.encType) - std::begin(kTypes)));
    put(m_volume, m.volumeL);      put(m_volumeFront, m.volumeFront_L);
    put(m_inFb, m.fb);             put(m_inFbFront, m.fbFront);
    put(m_inQL, m.QL);             put(m_inQLFront, m.QLFront);
    put(m_stuffing, m.stuffing_kgm3);   put(m_stuffingFront, m.stuffingFront_kgm3);
    put(m_loudFreq, m.loudFreq_Hz);     put(m_loudVolume, m.loudMaxVolume_L);
    put(m_boxW, m.boxWidth_mm);    put(m_boxH, m.boxHeight_mm);   put(m_boxD, m.boxDepth_mm);
    put(m_lineLength, m.lineLength_cm / 100.0);
    put(m_lineShape, m.lineShape == 1 ? 1 : 0);
    put(m_lineDiameter, m.lineDiameter_mm);
    put(m_lineW, m.lineWidth_mm);  put(m_lineH, m.lineHeight_mm);
    put(m_lineMouth, m.lineMouthDiameter_mm);
    put(m_lineMouthW, m.lineMouthWidth_mm);
    put(m_lineMouthH, m.lineMouthHeight_mm);
    put(m_lineStuffing, m.lineStuffing_kgm3);
    put(m_lineOffset, m.lineDriverOffset_pct);
    put(m_lineOffset2, m.lineDriver2Offset_pct);
    { const QSignalBlocker quiet(m_lineFlipChk); m_lineFlipChk->setChecked(m.lineDualFlip != 0); }

    // Ports. The width field means a diameter or a slot width depending on the
    // shape; the other of the two goes back to its default rather than keeping
    // whatever the previously selected model had.
    for (int i = 0; i < 2; ++i) {
        PortColumn &c = m_port[i];
        const PortFields &f = kPortFields[i];
        const bool rect = m.*f.shape == 1;
        put(c.shape, rect ? 1 : 0);
        put(c.diam, rect ? 75.0 : m.*f.width);
        put(c.w, rect ? m.*f.width : 100.0);
        put(c.h, m.*f.height);
        put(c.walls, std::clamp(m.*f.walls, 0, 3));
        put(c.count, std::max(1, m.*f.count));
        put(c.flare, std::clamp(m.*f.flare, 0, 2));
        put(c.wall, m.*f.wall);
        { const QSignalBlocker quiet(c.insert); c.insert->setMaximum(10000.0); }
        put(c.insert, m.*f.insert);
        put(c.brace, m.*f.brace);
    }

    showFieldsFor(m);
    put(m_lineEnd, m.lineDualDriver && m_lineEnd->count() > 2 ? 2 : m.lineClosedEnd ? 1 : 0);
    m_updating = wasUpdating;

    updatePortReadouts();
    updateResults();
    updateSuggestions();
    updateDriverState();
    updateParamWarnings();
}

void EnclosureWidget::clearFields()
{
    // Show a blank model: every field at its default, every readout empty.
    const int keep = m_activeIdx;
    m_models.prepend(BoxModel());
    m_activeIdx = -1;
    loadModelIntoFields(0);
    m_models.removeFirst();
    m_activeIdx = keep;
    m_vcTypeLbl->clear();
    m_tsStateLbl->clear();
    m_encDiagram->setDraw(nullptr);
}

// Which fields exist for this enclosure type, and what they are called.
void EnclosureWidget::showFieldsFor(const BoxModel &m)
{
    const bool ib = isIB(m), tl = isTL(m), bp = isBandpass(m), bp6 = isBP6(m);
    const bool box = !ib && !tl, ported = isPorted(m);

    // Driver
    const bool iso = mounting::isIsobaric(m);
    m_numDriversLbl->setText(iso ? "Pairs" : "Quantity");
    m_driverGrid->setFieldVisible(m_isoInfoLbl, iso);
    for (auto *b : m_wiringGroup->buttons()) b->setEnabled(iso || m.numDrivers > 1);
    m_hpfFreq->setEnabled(m.hpfOrder > 0);
    updateAddedMassHint(m);

    // Enclosure. Front on the left, as in the drawing.
    m_boxGrid->setSwapped(bp);
    m_colMain->setText(bp6 ? "Rear (ported)" : "Rear (sealed)");
    m_colFront->setText("Front (ported)");
    m_boxGrid->setFieldsVisible({m_colMain, m_colFront, m_volumeFront, m_inFbFront, m_inQLFront,
                                 m_stuffingFront}, bp);
    m_boxGrid->setFieldsVisible({m_volume, m_stuffing, m_boxDimsRow}, box);
    m_boxGrid->setFieldsVisible({m_inFb, m_inQL}, isVented(m) || bp6);
    m_boxNote->setVisible(ib);
    m_suggestGroup->setVisible(box);
    m_loudRow->setVisible(isSealed(m) || isVented(m));
    m_lineGroup->setVisible(tl);
    refreshLineRows(m);

    // Ports
    m_portGrid->setSwapped(bp6);
    m_portOut->setSwapped(bp6);
    for (int i = 0; i < 2; ++i) {
        const PortColumn &c = m_port[i];
        const bool on = i == 0 || bp6, rect = m.*kPortFields[i].shape == 1;
        for (QLabel *head : {c.head, c.outHead}) head->setText(i == 0 ? "Rear port" : "Front port");
        m_portGrid->setFieldsVisible({c.head}, bp6);
        m_portGrid->setFieldsVisible({c.fb, c.count, c.shape, c.flare, c.brace}, on);
        m_portGrid->setFieldsVisible({c.diam, c.wall, c.insert, c.slider}, on && !rect);
        m_portGrid->setFieldsVisible({c.rect, c.walls}, on && rect);
        m_portOut->setFieldsVisible({c.outHead}, bp6);
        m_portOut->setFieldsVisible({c.outLength, c.outArea, c.outAir, c.outSurface, c.outPipe1, c.outPipe2}, on);
        m_portOut->setFieldsVisible({c.outDispl}, on && !rect);
    }
    m_paramTabs->setTabEnabled(2, ported);
    if (!ported && m_paramTabs->currentIndex() == 2) m_paramTabs->setCurrentIndex(1);
}

void EnclosureWidget::refreshLineRows(const BoxModel &m)
{
    const bool tl = isTL(m), rect = m.lineShape == 1, iso = mounting::isIsobaric(m);
    m_boxGrid->setFieldsVisible({m_lineLength, m_lineShape}, tl);
    m_boxGrid->setFieldsVisible({m_lineDiameter, m_lineMouth}, tl && !rect);
    m_boxGrid->setFieldsVisible({m_lineW, m_lineH, m_lineMouthW, m_lineMouthH}, tl && rect);

    // "Drivers at each end" needs a pair: offered for isobaric mounting only.
    const QSignalBlocker quiet(m_lineEnd);
    if (iso && m_lineEnd->count() == 2) m_lineEnd->addItem("Drivers at each end");
    if (!iso && m_lineEnd->count() == 3) {
        if (m_lineEnd->currentIndex() == 2) m_lineEnd->setCurrentIndex(1);
        m_lineEnd->removeItem(2);
    }
    const bool dual = tl && m.lineDualDriver != 0;
    m_lineGrid->setFieldsVisible({m_lineOffset2, m_lineOffset2Info, m_lineFlipChk}, dual);
    auto place = [&m](double pct) {
        return pct > 0.0 ? QString("%1 m along").arg(m.lineLength_cm / 100.0 * pct / 100.0, 0, 'f', 2)
                         : QString();
    };
    m_lineOffsetInfo->setText(place(m.lineDriverOffset_pct));
    m_lineOffset2Info->setText(place(m.lineDriver2Offset_pct));
}

void EnclosureWidget::updateAddedMassHint(const BoxModel &m)
{
    if (m.addedMass_g <= 0.0 || m.mms_g <= 0.0 || m.fs <= 0.0) { m_addedMassEffLbl->clear(); return; }
    const BoxModel d = effmodel::withEffectiveMass(m);
    m_addedMassEffLbl->setText(QString("%1 now %2 Hz").arg(sym("f", "s")).arg(d.fs, 0, 'f', 1));
}

// ── Port readouts ────────────────────────────────────────────────
void EnclosureWidget::syncPortTuning(const BoxModel &m)
{
    put(m_port[0].fb, isBP4(m) ? m.fbFront : m.fb);
    put(m_port[1].fb, m.fbFront);
}

void EnclosureWidget::updatePortReadouts()
{
    BoxModel *m = active();
    if (m) syncPortTuning(*m);
    for (int i = 0; i < 2; ++i) {
        PortColumn &c = m_port[i];
        const portgeo::PortSpec p = !m ? portgeo::PortSpec{}
                                  : i == 0 ? portgeo::mainPort(*m) : portgeo::frontPort(*m);
        const portgeo::PortLength len = portgeo::portLength(p);
        const double L = std::max(0.0, len.physical_m);
        const bool known = p.valid && len.effective_m > 0.0, fits = L > 0.0;

        // No more of the tube can be inside the box than there is tube.
        if (known) {
            const double mm = std::floor(L * 1000.0);
            { const QSignalBlocker quiet(c.insert); c.insert->setMaximum(mm); }
            m->*kPortFields[i].insert = c.insert->value();
            put(c.slider, mm > 0.0 ? qRound(c.insert->value() / mm * 100.0) : 0);
            c.slider->setToolTip(QString("%1 % of the port is inside the box").arg(c.slider->value()));
        }
        c.insert->setEnabled(fits);
        c.slider->setEnabled(fits);

        const QString none = QStringLiteral("–");
        ui::setRole(c.outLength, known && !fits ? "error" : "key");
        c.outLength->setText(!known ? none : !fits ? QStringLiteral("too small")
                             : QString(p.count > 1 ? "%1 mm each" : "%1 mm").arg(L * 1000.0, 0, 'f', 0));
        c.outLength->setToolTip(!known || fits ? QStringLiteral("Cut the port to this length")
            : QString("A port this narrow cannot tune the box as high as %1 Hz, however\n"
                      "short it is. Make it larger, add ports, or tune lower.").arg(p.fb, 0, 'f', 1));
        const double area  = portgeo::area_m2(p);
        const double rim   = p.shape == 0 ? pp::PI * p.width_m : 2.0 * (p.width_m + p.height_m);
        const double outer = p.width_m / 2.0 + p.wall_m, in = c.insert->value() / 1000.0;
        const double extra = m ? m->*kPortFields[i].brace : 0.0;
        c.outArea   ->setText(!known ? none : QString("%1 cm²").arg(area * 1e4, 0, 'f', 1));
        c.outAir    ->setText(!fits ? none : QString("%1 L").arg(p.count * area * L * 1e3, 0, 'f', 2));
        c.outDispl  ->setText(!fits ? none : QString("%1 L")
                              .arg(p.count * pp::PI * outer * outer * in * 1e3, 0, 'f', 2));
        c.outSurface->setText(!fits ? none : QString("%1 cm²").arg(rim * L * 1e4 + extra, 0, 'f', 0));
        c.outPipe1  ->setText(!known ? none : QString("%1 Hz").arg(portgeo::pipeResonance(len, 1), 0, 'f', 0));
        c.outPipe2  ->setText(!known ? none : QString("%1 Hz").arg(portgeo::pipeResonance(len, 2), 0, 'f', 0));
    }
}

// ── Results ──────────────────────────────────────────────────────
void EnclosureWidget::updateResults()
{
    struct Line { QString label, value, unit, tip; };
    QList<Line> lines;
    const QString none = QStringLiteral("–");
    auto num = [&](double v, int dec) { return v > 0.0 ? QString::number(v, 'f', dec) : none; };

    if (const BoxModel *m = active()) {
        const Line f3   {"Plays down to", num(m->f3, 1), "Hz",
                         "Frequency where the output has fallen 3 dB (f₋₃)"};
        const Line spl  {"Sensitivity", num(m->spl, 1), "dB", "Level at 1 m with 1 W"};
        const Line eta  {QStringLiteral("Efficiency ") + sym("η", "0"), num(m->eta * 100.0, 3), "%",
                         "Acoustic power out for electrical power in"};
        const Line alpha{"Compliance ratio α", num(m->alpha, 2), "",
                         "Vas divided by the box volume: how much the box stiffens the driver"};
        // What the stuffing comes to: the size the box acts like, the wool to buy.
        const QString actsTip = "Stuffing makes the air springier, so the box behaves like one\n"
                                "this size. An estimate: the wool and its packing change it.";
        const QString woolTip = "Polyester wool to spread evenly through the box:\n"
                                "its density times the volume.";
        QList<Line> stuffed;
        if (isBandpass(*m) && (m->stuffing_kgm3 > 0.0 || m->stuffingFront_kgm3 > 0.0)) {
            const double front = stuffing::mass_g(m->volumeFront_L, m->stuffingFront_kgm3);
            const double rear  = stuffing::mass_g(m->volumeL,       m->stuffing_kgm3);
            stuffed = {
                {"Acts like", QString("%1 + %2")
                     .arg(pp::apparentVolume_L(m->volumeFront_L, m->stuffingFront_kgm3), 0, 'f', 1)
                     .arg(pp::apparentVolume_L(m->volumeL,       m->stuffing_kgm3),      0, 'f', 1),
                 "L", actsTip + "\nFront chamber, then rear."},
                {"Stuffing weight", num(front + rear, 0), "g",
                 woolTip + QString("\n%1 g in the front chamber, %2 g in the rear.")
                               .arg(front, 0, 'f', 0).arg(rear, 0, 'f', 0)} };
        } else if (isTL(*m) && m->lineStuffing_kgm3 > 0.0) {
            stuffed = { {"Stuffing weight",
                         num(stuffing::mass_g(lineVolume_m3(*m) * 1e3, m->lineStuffing_kgm3), 0), "g",
                         "Polyester wool to spread evenly along the line:\n"
                         "its density times the air volume of the line."} };
        } else if ((isSealed(*m) || isVented(*m)) && m->stuffing_kgm3 > 0.0) {
            stuffed = {
                {"Acts like", num(pp::apparentVolume_L(m->volumeL, m->stuffing_kgm3), 1), "L", actsTip},
                {"Stuffing weight", num(stuffing::mass_g(m->volumeL, m->stuffing_kgm3), 0), "g", woolTip} };
        }
        if (isBandpass(*m)) {
            const bool ok = m->f3Low > 0.0 && m->f3High > 0.0;
            lines = {
                {"Passband", ok ? QString("%1 – %2").arg(m->f3Low, 0, 'f', 0).arg(m->f3High, 0, 'f', 0) : none,
                 "Hz", "Between the points 3 dB below the peak"},
                {"Ripple", ok ? QString::number(m->passbandRippleDb, 'f', 1) : none,
                 "dB", "How uneven the middle of the passband is; 0 is flat"},
                {"Peak level", num(m->peakSpl, 1), "dB", "Loudest point at 1 m with 1 W"} };
        } else if (isTL(*m)) {
            const bool damped = m->Fc <= 0.0 && lineResonanceDamped(*m);
            lines = { f3,
                damped ? Line{"Quarter-wave f¼", "damped", "",
                              QString("The stuffing absorbs this resonance, so the line has no tuning\n"
                                      "left to show. Without stuffing it would be %1 Hz.")
                                  .arg(lineEmptyQuarterWave(*m), 0, 'f', 1)}
                       : Line{"Quarter-wave f¼", num(m->Fc, 1), "Hz", "Lowest resonance of the line"},
                spl, eta,
                {"Line area", num(lineArea_m2(*m) * 1e4, 1), "cm²", "Cross-section at the driver end"},
                {"Equivalent bore", num(lineThroatDiameter_m(*m) * 1000.0, 0), "mm",
                 "Round bore with the same area"},
                {"Wall surface", num(lineWallArea_m2(*m), 2), "m²", "Inside of the line: lining to cut"} };
        } else if (isVented(*m)) {
            lines = { f3, {QStringLiteral("Tuning ") + sym("f", "b"), num(m->fb, 1), "Hz",
                           "Frequency the port is tuned to"}, spl, eta, alpha };
        } else {
            const QString word = m->Qtc > 1.1 ? "peaky" : m->Qtc > 0.0 && m->Qtc < 0.5 ? "tight" : "";
            lines = { f3,
                {QStringLiteral("Resonance ") + sym("F", "c"), num(m->Fc, 1), "Hz",
                 "Resonance of the driver in the box"},
                {QStringLiteral("System ") + sym("Q", "tc"), num(m->Qtc, 3), word,
                 "0.707 is flattest. Below 0.5 the bass is overdamped (tight, but\n"
                 "falling early); above 1.1 it peaks."},
                spl, eta };
            if (!isIB(*m)) lines.append(alpha);
        }
        lines.append(stuffed);
    }
    for (int r = 0; r < int(m_results.size()); ++r) {
        const ResultRow &row = m_results[r];
        const bool on = r < lines.size();
        for (QLabel *l : {row.label, row.value, row.unit}) l->setVisible(on);
        if (!on) continue;
        row.label->setText(lines[r].label);
        row.value->setText(lines[r].value);
        row.unit ->setText(lines[r].unit);
        for (QLabel *l : {row.label, row.value, row.unit}) l->setToolTip(lines[r].tip);
    }
}

// Driver-parameter sanity warnings for the active model — a placeholder Re or
// a slipped decimal point that the identities in paramcheck.h can detect.
void EnclosureWidget::updateParamWarnings()
{
    QStringList w;
    if (const BoxModel *m = active())
        w = paramcheck::driverParamWarnings(paramcheck::fromModel(*m));
    m_paramWarnLbl->setText(w.join(QStringLiteral("\n\n")));
    m_paramWarnLbl->setVisible(!w.isEmpty());
}

// ── Suggested sizes ──────────────────────────────────────────────
void EnclosureWidget::updateSuggestions()
{
    const BoxModel *m = active();
    // Only the driver side decides a suggestion, and the 6th-order search is
    // too slow to repeat on every keystroke in an unrelated field.
    auto inputs = [](const BoxModel &b) {
        // The port and the limits only matter to the "loudest" search.
        const bool v = isVented(b), loud = v || isSealed(b);
        return std::tuple_cat(std::make_tuple(int(b.encType), b.fs, b.Vas_L, b.Qts, b.Qes, b.Qms, b.Re, b.mms_g,
                               b.BL, b.Sd_cm2, b.addedMass_g, b.numDrivers, int(b.wiringMode),
                               int(b.mounting), b.QL, b.QLFront, b.stuffing_kgm3,
                               b.stuffingFront_kgm3),
                              std::make_tuple(loud ? b.loudFreq_Hz : 0.0, loud ? b.loudMaxVolume_L : 0.0,
                                              loud ? b.xmax_mm : 0.0, loud ? b.pe_W : 0.0,
                                              v ? b.portShape : 0, v ? b.portWidth_mm : 0.0,
                                              v ? b.portHeight_mm : 0.0, v ? b.numPorts : 0,
                                              v ? b.portWalls : 0, v ? b.portFlare : 0,
                                              v ? b.portInsertDepth_mm : 0.0));
    };
    if (!m) { m_suggestions.clear(); m_suggestValid = false; }
    else if (!m_suggestValid || inputs(*m) != inputs(m_suggestFor)) {
        m_suggestions  = alignments::suggest(*m);
        m_suggestFor   = *m;
        m_suggestValid = true;
    }
    for (int i = 0; i < int(m_suggestBtn.size()); ++i) {
        ui::SuggestionButton *b = m_suggestBtn[i];
        const bool on = i < m_suggestions.size();
        b->setVisible(on);
        if (!on) continue;
        const alignments::Suggestion &s = m_suggestions[i];
        QString result, name = s.ok ? s.name : s.why;
        if (s.ok && s.volumeFrontL > 0.0) {
            result = QString("%1 + %2 L").arg(s.volumeFrontL, 0, 'f', 1).arg(s.volumeL, 0, 'f', 1);
            name = s.fb > 0.0
                ? QString("Ports: front %1 Hz, rear %2 Hz").arg(s.fbFront, 0, 'f', 0).arg(s.fb, 0, 'f', 0)
                : QString("Port %1 Hz, equal chambers").arg(s.fbFront, 0, 'f', 0);
        } else if (s.ok) {
            result = QString("%1 L").arg(s.volumeL, 0, 'f', 1);
            if (s.fb > 0.0) name = QString("Butterworth (B4), port %1 Hz").arg(s.fb, 0, 'f', 1);
            if (!s.detail.isEmpty()) name = s.detail;
        }
        const bool loud = s.id == QLatin1String("loudest");
        b->show(loud ? QString("Loudest at %1 Hz").arg(m->loudFreq_Hz) : s.goal, result, name, alignments::matches(s, *m), s.ok);
        b->setProperty("suggestion", s.id);
        b->setToolTip(s.ok ? s.name : s.why);
    }
    QString note = "Sizes the box for this driver. Use one as a starting point and change it from there.";
    if (m && isVented(*m) && m->hpfOrder == 0)
        note += " Playing it loud? Add a subsonic filter (Driver tab): "
                "below its tuning the cone runs free.";
    m_suggestNote->setText(note);
    // Wrapped text deep in nested layouts gets one line too few by itself.
    m_suggestNote->setMinimumHeight(m_suggestNote->heightForWidth(m_suggestNote->maximumWidth()));
}

void EnclosureWidget::applySuggestion(int i)
{
    if (i < 0 || i >= m_suggestions.size() || !active()) return;
    const alignments::Suggestion s = m_suggestions[i];
    if (!s.ok) return;
    // Through the fields, so what is simulated is exactly what they show.
    put(m_volume, s.volumeL);
    if (s.volumeFrontL > 0.0) put(m_volumeFront, s.volumeFrontL);
    if (s.fb > 0.0)           put(m_inFb, s.fb);
    if (s.fbFront > 0.0)      put(m_inFbFront, s.fbFront);
    onParamChanged();
}

// ── Driver values: locked unless asked for ───────────────────────
QList<QDoubleSpinBox *> EnclosureWidget::tsFields() const
{
    return {m_inFs, m_inVas, m_inQts, m_inQes, m_dpQms, m_dpRe, m_dpMms, m_dpBL, m_dpSd};
}

static void setLocked(const QList<QDoubleSpinBox *> &fields, bool locked)
{
    for (auto *s : fields) {
        s->setReadOnly(locked);
        s->setProperty("locked", locked);
        s->style()->unpolish(s);
        s->style()->polish(s);
    }
}

void EnclosureWidget::lockTsFields()
{
    m_tsLocked = true;
    setLocked(tsFields(), true);
    const QSignalBlocker quiet(m_btnEditTs);
    m_btnEditTs->setChecked(false);
    m_btnEditTs->setText("Edit values");
}

void EnclosureWidget::unlockTsFields()
{
    m_tsLocked = false;
    setLocked(tsFields(), false);
    const QSignalBlocker quiet(m_btnEditTs);
    m_btnEditTs->setChecked(true);
    m_btnEditTs->setText("Done");
}

// Does the model still have the values of its database record?
void EnclosureWidget::updateDriverState()
{
    const BoxModel *m = active();
    bool edited = false;
    if (m && m_driverRecord) {
        const DriverRecord &r = *m_driverRecord;
        auto differs = [](const QDoubleSpinBox *field, double stored) {
            return std::abs(field->value() - stored) > 0.51 * std::pow(10.0, -field->decimals());
        };
        edited = differs(m_inFs, r.fs) || differs(m_inVas, r.Vas * 1000.0)
              || differs(m_inQts, r.Qts) || differs(m_inQes, r.Qes) || differs(m_dpQms, r.Qms)
              || differs(m_dpRe, r.Re)   || differs(m_dpMms, r.mms * 1000.0)
              || differs(m_dpBL, r.BL)   || differs(m_dpSd, r.Sd * 10000.0);
    }
    m_btnViewDriver->setEnabled(m && m_driverRecord);
    m_btnResetTs->setEnabled(edited);
    m_tsStateLbl->setText(!m ? QString() : edited ? "Changed for this model"
                          : m_driverRecord ? "As in the database" : "Not from the database");
}

// The selected enclosure, drawn to scale, dimensioned, with its findings.
void EnclosureWidget::updateEnclosureDiagram()
{
    const BoxModel *m = active();
    if (!m) { m_encDiagram->setDraw(nullptr); return; }
    EnclosureDrawOptions o;
    o.accent = m->color;
    const BoxModel diag = *m;                          // copy for the draw callback
    m_encDiagram->setDraw([diag, o](DiagramPainter &d) { drawEnclosure(d, diag, o); });
}

// ── Model list ───────────────────────────────────────────────────
void EnclosureWidget::updateModelList()
{
    const QSignalBlocker quiet(m_modelList);
    m_modelList->clear();
    bool anyPort = false;
    for (int i = 0; i < m_models.size(); ++i) {
        const BoxModel &m = m_models[i];
        anyPort = anyPort || isPorted(m);
        auto hz = [](double v) { return v > 0.0 ? QString("%1 Hz").arg(v, 0, 'f', 1) : QString("–"); };
        QString detail;
        if (isBandpass(m))
            detail = QString("%1 – %2 Hz").arg(m.f3Low, 0, 'f', 0).arg(m.f3High, 0, 'f', 0);
        else if (isVented(m)) detail = QString("down to %1, tuned %2").arg(hz(m.f3), hz(m.fb));
        else if (isTL(m))     detail = QString("down to %1, f¼ %2").arg(hz(m.f3),
                                           m.Fc <= 0.0 && lineResonanceDamped(m) ? QString("damped") : hz(m.Fc));
        else                  detail = QString("down to %1, Qtc %2").arg(hz(m.f3),
                                           m.Qtc > 0 ? QString::number(m.Qtc, 'f', 2) : QString("–"));
        auto *item = new QListWidgetItem(m.name);
        item->setData(Qt::UserRole, i);
        item->setData(RoleDetail, detail);
        item->setData(RoleColor, m.color);
        item->setData(RoleShown, m.visible);
        item->setToolTip(QString("%1\n%2\n\n%3\nRight-click to change its colour, drag to reorder.")
            .arg(m.name, detail, m.visible ? "Click the dot to hide it in the plots."
                                           : "Hidden. Click the ring to show it in the plots."));
        m_modelList->addItem(item);
    }
    if (active()) m_modelList->setCurrentRow(m_activeIdx);

    m_emptyHint->setVisible(m_models.isEmpty());
    // No models: grey the settings out instead of showing numbers that read
    // like real values.
    m_paramTabs->setEnabled(!m_models.isEmpty());
    // The port plot draws every ported model, so it is there when any is.
    m_plotTabs->setTabEnabled(TabPortSpeed, anyPort);
    if (!anyPort && m_plotTabs->currentIndex() == TabPortSpeed) m_plotTabs->setCurrentIndex(TabSpl);
}

void EnclosureWidget::setStatus(const QString &text, const char *role)
{
    ui::setRole(m_statusLbl, role);
    m_statusLbl->setText(text);
    m_statusLbl->setVisible(!text.isEmpty());
}
