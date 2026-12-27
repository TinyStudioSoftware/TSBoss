#pragma once
#include "alignments.h"
#include "boxmodel.h"
#include "driverrecord.h"
#include "driverdb.h"
#include "driverdetailwidget.h"
#include "diagrams/diagramview.h"
#include "plots/modelplots.h"
#include <QWidget>
#include <QList>
#include <QColor>
#include <array>
#include <optional>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QPushButton;
class QRadioButton;
class QSlider;
class QSpinBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QStackedWidget;
class QTabBar;
class QTabWidget;
class QTimer;

namespace ui { class FormGrid; class SuggestionButton; }

// ─────────────────────────────────────────────────────────────────
//  EnclosureWidget – design and compare enclosures.
//
//  Left:   the models and the files they live in.
//  Top:    the plots, under one bar with the operating conditions
//          (applied power, cabin) and the scale locks.
//  Bottom: Driver | Enclosure | Port settings, and beside them, always in
//          view whichever tab is open, the results and the drawing.
//
//  enclosurewidget_ui.cpp builds the page and moves values between the
//  fields and the model; enclosurewidget.cpp holds the calculations, the
//  model list and the files.
// ─────────────────────────────────────────────────────────────────
class EnclosureWidget : public QWidget
{
    Q_OBJECT
public:
    explicit EnclosureWidget(DriverDatabase *db, QWidget *parent = nullptr);

    void refreshDriverList();
    void addDriverModel(int driverId);
    void setSpeedOfSound(double c);
    void setPlotRanges(const PlotRangeSettings &r);
    PlotRangeSettings plotRanges() const { return m_plotRanges; }

signals:
    void editDriverRequested(int id);

private slots:
    void onModelSelected(int row);
    void onAddModel();
    void onDuplicateModel();
    void onRemoveModel();
    void onRenameModel();
    void onDriverChanged(int index);
    void onResetToDriver();
    void onParamChanged();
    void onEncTypeChanged(int index);
    void onViewDriverParams();

    void onSaveModel();
    void onLoadModel();
    void onSaveProject();
    void onLoadProject();
    void onExportPdf();

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    // ── Building the page (enclosurewidget_ui.cpp) ───────────────
    void     buildUi();
    QWidget *buildModelPanel();
    QWidget *buildPlotPanel();
    QWidget *buildDriverTab();
    QWidget *buildEnclosureTab();
    QWidget *buildPortTab();
    QWidget *buildResultsPanel();
    void     buildPortColumn(int i);

    // ── Fields ↔ model ───────────────────────────────────────────
    BoxModel       *active();
    const BoxModel *active() const;
    void    loadModelIntoFields(int index);
    void    clearFields();
    void    showFieldsFor(const BoxModel &m);  ///< which fields this enclosure type has
    void    refreshLineRows(const BoxModel &m);
    void    syncPortTuning(const BoxModel &m);
    void    activeModelEdited();   ///< refresh everything shown after ANY change to the active model
    void    updatePortReadouts();
    void    updateResults();
    void    updateSuggestions();
    void    applySuggestion(int i);
    void    updateDriverState();
    void    updateAddedMassHint(const BoxModel &m);
    void    updateEnclosureDiagram();
    void    lockTsFields();
    void    unlockTsFields();
    QList<QDoubleSpinBox *> tsFields() const;

    // ── Plots ────────────────────────────────────────────────────
    enum PlotTab { TabSpl, TabExcursion, TabPortSpeed, TabAmpLoad, TabGroupDelay, TabMaxSpl };
    PlotBase *plot(int tab) const;
    void    applyPower(double watts);
    void    applyPerDriverMode(bool on);
    void    onPlotTabChanged(int tab);
    void    onScaleEdited(PlotBase *source, bool done);
    void    updateScaleLocks();
    void    updatePlot();
    void    rebuildCabinCombo();          ///< refill + apply the cabin-env selection
    void    onCabinComboChanged(int index);
    void    showCabinManager();

    // ── Models ───────────────────────────────────────────────────
    void    refreshAutoName(int index);
    void    recalculate(int index);
    void    recalculateAll();
    void    updateParamWarnings();
    void    updateModelList();
    void    setStatus(const QString &text, const char *role = "ok");
    QColor  nextColor() const;
    /// Build a default filename stem from the loaded models:
    /// "Nx_Brand1-Brand2" with hyphens in brand names escaped to underscores.
    /// Brands are deduplicated case-insensitively and sorted; driver IDs are
    /// deduplicated so the same driver isn't queried twice. Falls back to
    /// "enclosure" when no brands resolve.
    static QString deriveProjectFileBaseName(const QList<BoxModel> &models,
                                             DriverDatabase *db);

    DriverDatabase    *m_db;
    QList<BoxModel>    m_models;
    int                m_activeIdx = -1;
    bool               m_updating  = false;
    bool               m_tsLocked  = true;

    // Model panel
    QListWidget       *m_modelList    = nullptr;
    QLabel            *m_emptyHint    = nullptr;
    QLabel            *m_statusLbl    = nullptr;
    QPushButton       *m_btnExportPdf = nullptr;

    // Driver tab
    ui::FormGrid      *m_driverGrid      = nullptr;
    QComboBox         *m_driverCombo     = nullptr;
    QPushButton       *m_btnViewDriver   = nullptr;
    QSpinBox          *m_numDrivers      = nullptr;
    QLabel            *m_numDriversLbl   = nullptr;  ///< "Quantity" / "Pairs"
    QLabel            *m_vcTypeLbl       = nullptr;  ///< single / dual voice coil
    QButtonGroup      *m_wiringGroup     = nullptr;  ///< ids = BoxModel::WiringMode
    QComboBox         *m_mounting        = nullptr;  ///< Normal / Isobaric mounting
    QLabel            *m_isoInfoLbl      = nullptr;  ///< what isobaric mounting does
    QDoubleSpinBox    *m_inAddedMass     = nullptr;
    QLabel            *m_addedMassEffLbl = nullptr;
    QComboBox         *m_hpfOrder        = nullptr;  ///< subsonic filter: Off / 12 / 24 dB/oct
    QDoubleSpinBox    *m_hpfFreq         = nullptr;  ///< subsonic corner frequency [Hz]
    QPushButton       *m_btnEditTs       = nullptr;  ///< checked while the T/S values are editable
    QPushButton       *m_btnResetTs      = nullptr;
    QLabel            *m_tsStateLbl      = nullptr;
    std::optional<DriverRecord> m_driverRecord;      ///< database record of the active model's driver
    // Thiele/Small values (read-only until unlocked)
    QDoubleSpinBox *m_inFs  = nullptr, *m_inVas = nullptr, *m_inQts = nullptr, *m_inQes = nullptr;
    QDoubleSpinBox *m_dpQms = nullptr, *m_dpRe  = nullptr, *m_dpBL  = nullptr;
    QDoubleSpinBox *m_dpMms = nullptr, *m_dpSd  = nullptr;

    // Enclosure tab. "Main" is the box, or the rear chamber of a bandpass;
    // "Front" is a bandpass front chamber. A bandpass shows them in the same
    // order as the drawing: front on the left.
    QTabWidget        *m_paramTabs    = nullptr;
    ui::FormGrid      *m_boxGrid      = nullptr;
    QComboBox         *m_encType      = nullptr;
    QLabel            *m_colMain      = nullptr, *m_colFront    = nullptr;  ///< column heads
    QDoubleSpinBox    *m_volume       = nullptr, *m_volumeFront = nullptr;
    QDoubleSpinBox    *m_inFb         = nullptr, *m_inFbFront   = nullptr;
    QDoubleSpinBox    *m_inQL         = nullptr, *m_inQLFront   = nullptr;
    QDoubleSpinBox    *m_stuffing     = nullptr, *m_stuffingFront = nullptr;   ///< box chambers
    // Optional inside dimensions of the box (0 = "auto": worked out from the
    // volume). Drawing and fit checks only; sealed, vented and bandpass.
    QWidget           *m_boxDimsRow   = nullptr;
    QDoubleSpinBox    *m_boxW = nullptr, *m_boxH = nullptr, *m_boxD = nullptr;
    QLabel            *m_boxNote      = nullptr;   ///< infinite baffle: nothing to size
    // Sizing suggestions (alignments.h)
    QWidget           *m_suggestGroup = nullptr;
    std::array<ui::SuggestionButton *, 3> m_suggestBtn{};
    QWidget           *m_loudRow      = nullptr;   ///< what the "loudest" one is asked for
    QDoubleSpinBox    *m_loudFreq     = nullptr, *m_loudVolume = nullptr;
    QLabel            *m_suggestNote  = nullptr;
    QList<alignments::Suggestion> m_suggestions;
    BoxModel           m_suggestFor;               ///< inputs the suggestions were computed for
    bool               m_suggestValid = false;
    // Transmission line
    QComboBox         *m_lineShape    = nullptr;
    QDoubleSpinBox    *m_lineLength   = nullptr;
    QDoubleSpinBox    *m_lineDiameter = nullptr, *m_lineW = nullptr, *m_lineH = nullptr;
    QDoubleSpinBox    *m_lineMouth    = nullptr, *m_lineMouthW = nullptr, *m_lineMouthH = nullptr;
    QWidget           *m_lineGroup    = nullptr;   ///< second column: fill, driver, far end
    ui::FormGrid      *m_lineGrid     = nullptr;
    QDoubleSpinBox    *m_lineStuffing = nullptr;
    QDoubleSpinBox    *m_lineOffset   = nullptr, *m_lineOffset2 = nullptr;
    QLabel            *m_lineOffsetInfo = nullptr, *m_lineOffset2Info = nullptr;
    QComboBox         *m_lineEnd      = nullptr;   ///< open / closed / drivers at each end
    QCheckBox         *m_lineFlipChk  = nullptr;   ///< reverse driver 2 polarity (dual)

    // Port tab: one column per port. [0] is the port* fields of the model
    // (vented box, the one port of a 4th-order bandpass, the REAR port of a
    // 6th-order one), [1] the portFront* fields (6th-order front port).
    struct PortColumn {
        QLabel         *head   = nullptr;
        QDoubleSpinBox *fb     = nullptr;   ///< mirrors the Enclosure tab
        QSpinBox       *count  = nullptr;
        QComboBox      *shape  = nullptr, *flare = nullptr, *walls = nullptr;
        QDoubleSpinBox *diam   = nullptr;                    ///< round
        QWidget        *rect   = nullptr;                    ///< rectangular: w and h
        QDoubleSpinBox *w      = nullptr, *h = nullptr;
        QDoubleSpinBox *wall   = nullptr;                    ///< round: tube wall
        QDoubleSpinBox *insert = nullptr;                    ///< round: depth into the box
        QSlider        *slider = nullptr;                    ///< same, 0–100 % of the length
        QDoubleSpinBox *brace  = nullptr;                    ///< extra surface [cm²]
        // readouts
        QLabel *outHead = nullptr, *outLength = nullptr, *outArea = nullptr;
        QLabel *outAir  = nullptr, *outDispl  = nullptr, *outSurface = nullptr;
        QLabel *outPipe1 = nullptr, *outPipe2 = nullptr;   ///< first and second pipe resonance
    };
    std::array<PortColumn, 2> m_port;
    ui::FormGrid      *m_portGrid = nullptr;
    ui::FormGrid      *m_portOut  = nullptr;

    // Results and drawing
    struct ResultRow { QLabel *label = nullptr, *value = nullptr, *unit = nullptr; };
    std::array<ResultRow, 9> m_results;
    QLabel            *m_paramWarnLbl = nullptr;   ///< driver-parameter sanity warnings
    DiagramView       *m_encDiagram   = nullptr;

    // Plots
    QTabBar           *m_plotTabs  = nullptr;      ///< PlotTab order
    QStackedWidget    *m_plotStack = nullptr;
    ResponsePlot      *m_splPlot   = nullptr;
    GroupDelayPlot    *m_gdPlot    = nullptr;
    VoltagePlot       *m_vpPlot    = nullptr;
    ExcursionPlot     *m_excPlot   = nullptr;
    PortVelocityPlot  *m_pvPlot    = nullptr;
    MaxSplPlot        *m_maxPlot   = nullptr;
    QWidget           *m_powerBox  = nullptr;      ///< applied power, per driver / total
    QLabel            *m_powerNote = nullptr;      ///< shown instead where power plays no part
    QDoubleSpinBox    *m_power     = nullptr;
    QRadioButton      *m_perDriver = nullptr;
    QWidget           *m_cabinBox  = nullptr;      ///< SPL only
    QComboBox         *m_cabinCombo = nullptr;     ///< Off / env… / Manage
    QCheckBox         *m_lockLevel = nullptr, *m_lockFreq = nullptr;

    QList<int>         m_driverIds;
    PlotRangeSettings  m_plotRanges;
};
