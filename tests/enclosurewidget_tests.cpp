// Drives the REAL enclosure widget through its own controls and checks that
// what it shows follows the model. The main rule under test: after any action
// that changes the active model, every readout must equal what re-selecting
// that model would show. An alignment button used to recalculate and replot
// only, leaving the enclosure drawing, the port length and the auto name
// showing the previous box; a port shape switch left the plots behind; and a
// bandpass box showed other results after an edit than after a click on it.
//
// Also covers the plot scales: dragging, locking, storing.
//
// Runs headless via QT_QPA_PLATFORM=offscreen.
#include "enclosurewidget.h"
#include "driverdb.h"
#include "driverrecord.h"
#include "diagrams/diagramview.h"
#include "plots/modelplots.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <cmath>
#include <cstdio>

static int g_failures = 0;
static void check(bool cond, const QString &msg) {
    if (!cond) { std::printf("FAIL: %s\n", qPrintable(msg)); ++g_failures; }
    else       { std::printf("ok:   %s\n", qPrintable(msg)); }
}

template <class T>
static T *need(QWidget &w, const char *objectName)
{
    T *p = w.findChild<T *>(objectName);
    if (!p) { std::printf("FAIL: control '%s' not found\n", objectName); ++g_failures; }
    return p;
}

// The size suggestion with this key, if the enclosure type offers it.
static QPushButton *suggestion(QWidget &w, const QString &id)
{
    for (int i = 0; i < 3; ++i) {
        auto *b = w.findChild<QPushButton *>(QString("encSuggest%1").arg(i));
        if (b && !b->isHidden() && b->property("suggestion").toString() == id) return b;
    }
    return nullptr;
}

static void pump()
{
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
}

static void mouse(QWidget *w, QEvent::Type t, QPointF pos)
{
    const bool press = t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick;
    const Qt::MouseButton button = t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent e(t, pos, w->mapToGlobal(pos), button,
                  press || t == QEvent::MouseMove ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(w, &e);
}
static void dragBy(QWidget *w, QPointF from, QPointF to)
{
    mouse(w, QEvent::MouseButtonPress, from);
    for (int i = 1; i <= 4; ++i) mouse(w, QEvent::MouseMove, from + (to - from) * i / 4.0);
    mouse(w, QEvent::MouseButtonRelease, to);
    pump();
}

// Everything on screen that depends on the box itself. The drawing is taken
// at a fixed size, so a layout shift between two readings cannot differ it.
struct Shown {
    QImage  drawing;
    QString length;     ///< Port tab "Length"
    QString name;       ///< model list row
    QString results;    ///< every visible result, in order
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    QTemporaryDir tmp;
    // Scale ranges are stored as they are set: keep that away from the user's.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    app.setOrganizationName("TSBossTest");
    app.setApplicationName("TSBossTest");

    DriverDatabase db(tmp.filePath("drivers.sqlite"));
    check(db.open(), "driver database opens");

    DriverRecord r;
    r.make = "Test";  r.model = "W10";
    r.fs = 32.0;  r.Qms = 4.5;  r.Qes = 0.42;  r.Qts = 0.384;
    r.Re = 3.6;   r.mms = 0.085; r.BL = 11.5;  r.Sd = 0.0330;  r.Vas = 0.045;
    r.Xmax = 9.0; r.Xlim = 13.0; r.Pe = 250.0;
    check(db.saveDriver(r) && r.id >= 0, "driver saved");

    EnclosureWidget w(&db);
    w.resize(1500, 980);
    w.setAttribute(Qt::WA_DontShowOnScreen);
    w.show();
    auto *paramTabs = need<QTabWidget>(w, "encParamTabs");
    if (g_failures) return g_failures;
    check(!paramTabs->isEnabled(), "no model yet: settings greyed out");
    w.refreshDriverList();
    w.addDriverModel(r.id);
    pump();
    check(paramTabs->isEnabled(), "first model: settings available");

    auto *list     = need<QListWidget>   (w, "encModelList");
    auto *type     = need<QComboBox>     (w, "encType");
    auto *vol      = need<QDoubleSpinBox>(w, "encVolume");
    auto *volFront = need<QDoubleSpinBox>(w, "encVolumeFront");
    auto *tuning   = need<QDoubleSpinBox>(w, "encTuning");
    auto *tuningF  = need<QDoubleSpinBox>(w, "encTuningFront");
    auto *portFb   = need<QDoubleSpinBox>(w, "encPortTuning");
    auto *shape    = need<QComboBox>     (w, "encPortShape");
    auto *insert   = need<QDoubleSpinBox>(w, "encPortInsert");
    auto *lenLbl   = need<QLabel>        (w, "encPortLength");
    auto *drawing  = need<DiagramView>   (w, "encChambersDiagram");
    auto *pvPlot   = need<PortVelocityPlot>(w, "encPortSpeedPlot");
    auto *plotTabs = need<QTabBar>       (w, "encPlotTabs");
    auto *power    = need<QDoubleSpinBox>(w, "encPower");
    auto *lockY    = need<QCheckBox>     (w, "encLockLevel");
    auto *lockF    = need<QCheckBox>     (w, "encLockFreq");
    auto *spl      = w.findChild<ResponsePlot *>();
    auto *exc      = w.findChild<ExcursionPlot *>();
    if (g_failures || !spl || !exc) return g_failures + 1;
    check(list->count() == 1, "one model in the list");

    auto shown = [&] {
        pump();
        QStringList res;
        for (int i = 0; i < 9; ++i) {
            auto *l = w.findChild<QLabel *>(QString("encResult%1").arg(i));
            if (l && !l->isHidden()) res << l->text();
        }
        return Shown{ drawing->renderToImage(QSize(520, 360)), lenLbl->text(),
                      list->item(list->currentRow())->text(), res.join(" | ") };
    };
    // What the user gets by clicking a model in the list.
    auto select = [&](int row) {
        list->setCurrentRow(row);
        QMetaObject::invokeMethod(&w, "onModelSelected", Qt::DirectConnection, Q_ARG(int, row));
        pump();
    };
    auto reselect = [&] { select(list->currentRow()); };
    auto tab = [&](const QString &name) {
        for (int i = 0; i < plotTabs->count(); ++i)
            if (plotTabs->tabText(i) == name) { plotTabs->setCurrentIndex(i); pump(); return true; }
        check(false, "no plot tab " + name);
        return false;
    };
    // Every case starts from a box no alignment of this driver lands on.
    constexpr double kStart_L = 60.0;
    auto selectType = [&](const char *contains) {
        const int i = type->findText(contains, Qt::MatchContains);
        check(i >= 0, QString("enclosure type '%1' exists").arg(contains));
        if (i >= 0) type->setCurrentIndex(i);
        vol->setValue(kStart_L);
        volFront->setValue(kStart_L);
        tuning->setValue(45.0);
        tuningF->setValue(45.0);
        pump();
    };

    // ── Suggested sizes ──────────────────────────────────────────────
    struct Case { const char *id; const char *type; bool ported; const char *staleName; };
    const Case cases[] = {
        { "bessel",      "Sealed", false, "/ 60 L /"    },
        { "butterworth", "Sealed", false, "/ 60 L /"    },
        { "loudest",     "Sealed", false, "/ 60 L /"    },
        { "b4",          "Vented", true,  "/ 60 L /"    },
        { "loudest",     "Vented", true,  "/ 60 L /"    },
        { "bp4",         "4th",    true,  "/ 60+60 L /" },
        { "bp6",         "6th",    true,  "/ 60+60 L /" },
    };
    for (const Case &c : cases) {
        const QString tag = QString("%1: ").arg(c.id);
        selectType(c.type);
        QPushButton *btn = suggestion(w, c.id);
        check(btn && btn->isEnabled(), tag + "offered for this enclosure type");
        if (!btn) continue;

        const Shown before = shown();
        check(before.name.contains(c.staleName), tag + "starts from the 60 L box");
        check(!btn->property("applied").toBool(), tag + "not marked as in use yet");
        btn->click();
        const Shown after = shown();
        const double v = vol->value();
        check(std::abs(v - kStart_L) > 0.5,
              tag + QString("changed the volume (%1 L)").arg(v, 0, 'f', 2));
        check(btn->property("applied").toBool(), tag + "marked as in use");
        check(after.drawing != before.drawing, tag + "drawing redrawn");
        check(!after.name.contains(c.staleName), tag + QString("list name follows (%1)").arg(after.name));
        if (c.ported)
            check(after.length != before.length,
                  tag + QString("port length follows (%1 -> %2)").arg(before.length, after.length));

        reselect();
        const Shown fresh = shown();
        check(after.drawing == fresh.drawing, tag + "drawing equals a reload");
        check(after.length  == fresh.length,  tag + QString("port length equals a reload (%1)").arg(fresh.length));
        check(after.results == fresh.results, tag + QString("results equal a reload (%1)").arg(fresh.results));
    }

    // ── What the "loudest" one is asked for ──────────────────────────
    {
        auto *freq = need<QDoubleSpinBox>(w, "encLoudFreq");
        auto *room = need<QDoubleSpinBox>(w, "encLoudVolume");
        if (!freq || !room) return g_failures;
        selectType("Vented");
        freq->setValue(45.0); room->setValue(35.0); pump();
        QPushButton *btn = suggestion(w, "loudest");
        check(btn && vol->value() == kStart_L, "loudest: asking for another target leaves the box alone");
        if (btn) btn->click();
        check(vol->value() <= 35.0, QString("loudest: within the volume allowed (%1 L)").arg(vol->value()));
        reselect();
        check(freq->value() == 45.0 && room->value() == 35.0, "loudest: the target stays with the model");
        paramTabs->setCurrentIndex(1); pump();
        if (qEnvironmentVariableIsSet("TSBOSS_SHOT")) w.grab().save(qEnvironmentVariable("TSBOSS_SHOT"));
        selectType("4th");
        check(freq->parentWidget()->isHidden(), "loudest: not asked for with a bandpass box");
    }

    // ── The tuning is one value, shown on two tabs ───────────────────
    selectType("Vented");
    tuning->setValue(33.0);   check(portFb->value() == 33.0, "vented: Port tab shows the new tuning");
    portFb->setValue(41.0);   check(tuning->value() == 41.0, "vented: Enclosure tab follows the Port tab");
    selectType("4th");
    tuningF->setValue(66.0);  check(portFb->value() == 66.0, "4th order: Port tab shows the front tuning");
    portFb->setValue(71.0);   check(tuningF->value() == 71.0 && tuning->value() == 45.0,
                                    "4th order: Port tab sets the front tuning only");

    // ── Port shape ───────────────────────────────────────────────────
    // Round and rectangular ports of the same nominal size differ in area, so
    // the port air-speed plot must follow the switch, not just the length.
    {
        selectType("Vented");
        tab("PORT SPEED");
        shape->setCurrentIndex(0);
        pump();
        const QImage plotBefore = pvPlot->grab().toImage();
        const Shown  before     = shown();

        shape->setCurrentIndex(1);
        pump();
        const QImage plotAfter = pvPlot->grab().toImage();
        const Shown  after     = shown();
        check(plotAfter != plotBefore,          "port shape: air-speed plot redrawn");
        check(after.drawing != before.drawing,  "port shape: drawing redrawn");

        reselect();
        check(plotAfter == pvPlot->grab().toImage(), "port shape: air-speed plot equals a reload");
        const Shown fresh = shown();
        check(after.drawing == fresh.drawing,   "port shape: drawing equals a reload");
        check(after.length  == fresh.length,    "port shape: port length equals a reload");
        shape->setCurrentIndex(0);
    }

    // ── A port too small for its tuning says so, and recovers ─────────
    {
        tuning->setValue(38.0);
        insert->setValue(50.0);
        check(insert->value() == 50.0, "part of the port goes inside the box");
        tuning->setValue(400.0);
        check(lenLbl->text() == "too small", "port too small for the tuning: said in words");
        check(!insert->isEnabled(), "port too small: nothing to put inside the box");
        tuning->setValue(38.0);
        check(lenLbl->text().endsWith("mm") && insert->isEnabled(), "port length back at a sane tuning");
    }

    // ── Operating conditions and tabs ────────────────────────────────
    {
        QStringList names;
        for (int i = 0; i < plotTabs->count(); ++i) names << plotTabs->tabText(i);
        check(names == QStringList{"SPL", "EXCURSION", "PORT SPEED", "AMP LOAD", "GROUP DELAY", "MAX SPL"},
              "plot tabs: the four that use the power first");
        for (const QString &n : names) {
            tab(n);
            const bool uses = n != "GROUP DELAY" && n != "MAX SPL";
            check(power->isVisibleTo(&w) == uses,
                  n + (uses ? ": applied power offered" : ": no applied power to set"));
        }
        // One sealed model selected among ported ones must not close the plot.
        QMetaObject::invokeMethod(&w, "onAddModel", Qt::DirectConnection);
        pump();
        tab("PORT SPEED");
        check(plotTabs->tabText(plotTabs->currentIndex()) == "PORT SPEED",
              "port speed stays open with a sealed model selected");
        select(0);
        tab("SPL");
    }

    // ── Scales ───────────────────────────────────────────────────────
    auto rangeText = [](const std::optional<axisscale::Range> &r) {
        return r ? QString("%1..%2").arg(r->lo).arg(r->hi) : QString("auto");
    };
    {
        check(!lockY->isChecked() && !lockF->isChecked(), "scales start automatic");
        spl->grab();
        lockY->click();
        const auto frozen = spl->axisRange(AxisId::Y);
        check(frozen.has_value(), "lock: keeps the scale on show (" + rangeText(frozen) + " dB)");
        power->setValue(2000.0);
        spl->grab();
        check(rangeText(spl->axisRange(AxisId::Y)) == rangeText(frozen), "lock: 13 dB more power does not move it");
        lockY->click();
        check(!spl->axisRange(AxisId::Y), "unlock: follows the curves again");
        power->setValue(100.0);
        spl->grab();

        // Drag the top of the dB scale down: the value held stays under the
        // pointer, so the top rises.
        const double x = 25.0, top = 16.0, bottom = spl->height() - 42.0, h = bottom - top;
        lockY->click();
        const axisscale::Range r0 = *spl->axisRange(AxisId::Y);
        lockY->click();
        spl->grab();
        const QPointF from(x, top + 0.10 * h), to(x, top + 0.30 * h);
        dragBy(spl, from, to);
        const auto r1 = spl->axisRange(AxisId::Y);
        check(r1 && lockY->isChecked(), "drag: sets the range and ticks the lock (" + rangeText(r1) + ")");
        const double held = r0.lo + 0.90 * r0.span();
        check(r1 && std::abs((r1->lo + 0.70 * r1->span()) - held) < 1.5 && r1->lo == r0.lo,
              QString("drag: %1 dB stayed under the pointer, the floor stayed put").arg(held, 0, 'f', 1));
        check(!exc->axisRange(AxisId::Y), "drag: other plots keep their own scale");
        mouse(spl, QEvent::MouseButtonPress, from);
        mouse(spl, QEvent::MouseButtonRelease, from);
        check(rangeText(spl->axisRange(AxisId::Y)) == rangeText(r1), "a plain click changes nothing");
        mouse(spl, QEvent::MouseButtonDblClick, from);
        mouse(spl, QEvent::MouseButtonRelease, from);
        check(!spl->axisRange(AxisId::Y) && !lockY->isChecked(), "double-click: automatic again, lock cleared");

        // A scale that starts at zero keeps its zero.
        tab("EXCURSION");
        check(lockY->text() == "mm", "lock names the unit of the plot on show");
        exc->grab();
        dragBy(exc, {x, 16.0 + 0.5 * (exc->height() - 58.0)}, {x, 16.0 + 0.75 * (exc->height() - 58.0)});
        const auto e1 = exc->axisRange(AxisId::Y);
        check(e1 && e1->lo == 0.0 && lockY->isChecked(), "excursion: dragged, zero stays (" + rangeText(e1) + ")");

        // Frequency: shared by every plot.
        const double fy = exc->height() - 20.0, left = 58.0, wArea = exc->width() - 58.0 - 16.0;
        dragBy(exc, {left + 0.95 * wArea, fy}, {left + 0.60 * wArea, fy});
        const auto f1 = exc->axisRange(AxisId::Freq);
        check(f1 && f1->hi > 1000.0 && lockF->isChecked(), "frequency: dragged (" + rangeText(f1) + " Hz)");
        check(rangeText(spl->axisRange(AxisId::Freq)) == rangeText(f1)
              && rangeText(pvPlot->axisRange(AxisId::Freq)) == rangeText(f1), "frequency: same on every plot");

        // Kept for the next start, and released in one click each.
        PlotRangeSettings stored = PlotRangeSettings::load();
        check(stored.excMax && *stored.excMax == e1->hi && stored.freqMax && *stored.freqMax == f1->hi,
              "locked scales are stored");
        lockY->click();
        lockF->click();
        stored = PlotRangeSettings::load();
        check(!exc->axisRange(AxisId::Y) && !spl->axisRange(AxisId::Freq)
              && !stored.excMax && !stored.freqMax, "unlocked scales are automatic and no longer stored");

        // The range on show must not move a bandpass curve.
        tab("SPL");
        selectType("6th");
        spl->grab();
        lockY->click();
        const QImage wide = spl->grab().toImage();
        spl->setAxisRange(AxisId::Freq, axisscale::Range{10.0, 30.0});
        spl->grab();
        spl->setAxisRange(AxisId::Freq, std::nullopt);
        check(wide == spl->grab().toImage(), "bandpass: same picture after zooming in and out");
        lockY->click();
    }

    // ── A stuffed line has no tuning figure left to show ──────────────
    {
        selectType("Transmission");
        auto *stuffing = need<QDoubleSpinBox>(w, "encLineStuffing");
        stuffing->setValue(0.0);
        const Shown empty = shown();
        check(!empty.results.contains("damped"), "empty line: the quarter-wave is a number");
        stuffing->setValue(20.0);
        const Shown full = shown();
        check(full.results.contains("damped"), "heavily stuffed line: the quarter-wave reads 'damped'");
        check(!full.results.contains("10.0 "), "heavily stuffed line: not the edge of the search");
        stuffing->setValue(0.0);
        check(shown().results == empty.results, "taking the stuffing out brings the figure back");
    }

    // ── Stuffing in a box ─────────────────────────────────────────────
    {
        auto *stuff  = need<QDoubleSpinBox>(w, "encStuffing");
        auto *stuffF = need<QDoubleSpinBox>(w, "encStuffingFront");
        auto *lineSt = need<QDoubleSpinBox>(w, "encLineStuffing");
        if (!stuff || !stuffF || !lineSt) return g_failures;
        select(0);

        // Which types have the field.
        selectType("Sealed");
        check(!stuff->isHidden() && stuffF->isHidden(), "sealed: one stuffing field");
        selectType("Vented");
        check(!stuff->isHidden() && stuffF->isHidden(), "vented: one stuffing field");
        selectType("4th");
        check(!stuff->isHidden() && !stuffF->isHidden(), "4th order: one per chamber");
        selectType("6th");
        check(!stuff->isHidden() && !stuffF->isHidden(), "6th order: one per chamber");
        selectType("Infinite");
        check(stuff->isHidden() && stuffF->isHidden(), "infinite baffle: no box to stuff");
        selectType("Transmission");
        check(stuff->isHidden() && stuffF->isHidden() && !lineSt->isHidden(),
              "transmission line: the box fields are gone, it has its own");

        // Sealed: every readout follows, and equals a reload.
        selectType("Sealed");
        const Shown empty = shown();
        stuff->setValue(16.0);
        const Shown full = shown();
        check(full.results != empty.results && full.drawing != empty.drawing,
              "sealed: results and drawing follow the stuffing");
        check(full.results.contains("960") && full.results.contains(" | 72.5"),
              QString("sealed: 60 L at 16 kg/m³ is 960 g and acts like 72.5 L (%1)").arg(full.results));
        reselect();
        const Shown fresh = shown();
        check(full.results == fresh.results && full.drawing == fresh.drawing,
              "sealed: stuffed box equals a reload");

        // A suggested size is for the stuffed box: smaller than for the empty one.
        QPushButton *bw = suggestion(w, "butterworth");
        check(bw != nullptr, "sealed: Butterworth offered");
        if (bw) {
            bw->click();
            const double stuffedL = vol->value();
            const QString qtc = shown().results;
            stuff->setValue(0.0);
            check(!bw->property("applied").toBool(), "taking the wool out: the suggestion no longer fits");
            bw->click();
            const double emptyL = vol->value();
            check(stuffedL < emptyL - 0.5,
                  QString("suggestion for a stuffed box is smaller (%1 L against %2 L)")
                      .arg(stuffedL, 0, 'f', 2).arg(emptyL, 0, 'f', 2));
            check(qtc.contains("0.707") && shown().results.contains("0.707"),
                  QString("both land on Qtc 0.707 (%1)").arg(qtc));
        }

        // Vented: the port gets shorter, and the plots follow.
        selectType("Vented");
        tab("SPL");
        stuff->setValue(0.0);
        const Shown ventedEmpty = shown();
        const QImage splEmpty = spl->grab().toImage();
        stuff->setValue(16.0);
        const Shown ventedFull = shown();
        check(ventedFull.length != ventedEmpty.length,
              QString("vented: port length follows the stuffing (%1 -> %2)")
                  .arg(ventedEmpty.length, ventedFull.length));
        check(spl->grab().toImage() != splEmpty, "vented: the response is redrawn");
        reselect();
        check(shown().length == ventedFull.length && shown().results == ventedFull.results,
              "vented: stuffed box equals a reload");

        // Bandpass: front chamber first, as in the drawing.
        selectType("4th");
        stuff->setValue(0.0);
        stuffF->setValue(10.0);
        const Shown bp = shown();
        check(bp.results.contains("600") && bp.results.contains(" + 60.0"),
              QString("4th order: front stuffed only, 600 g, rear acts as built (%1)").arg(bp.results));
        stuffF->setValue(0.0);
        check(!shown().results.contains("600"), "4th order: no stuffing lines without stuffing");

        // Not shared with another model.
        selectType("Sealed");
        stuff->setValue(12.0);
        select(1);
        check(stuff->value() == 0.0, "second model starts without stuffing");
        select(0);
        check(stuff->value() == 12.0, "first model keeps its stuffing");
        stuff->setValue(0.0);
        check(shown().results == empty.results, "taking the wool out brings the empty box back");
    }

    // ── Fields do not leak from one model to the next ─────────────────
    {
        select(0);
        selectType("Vented");
        shape->setCurrentIndex(1);
        auto *diam = need<QDoubleSpinBox>(w, "encPortDiameter");
        shape->setCurrentIndex(0);
        diam->setValue(140.0);
        select(1);
        selectType("Vented");
        check(diam->value() == 75.0, "second model starts with its own port diameter");
        select(0);
        check(diam->value() == 140.0, "first model keeps its port diameter");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll enclosurewidget tests passed.\n");
    return g_failures;
}
