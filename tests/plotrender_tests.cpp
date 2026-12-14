// Renders every plot class offscreen with fixed models and verifies the
// output is non-blank. Run with --hashes to print per-plot image hashes —
// used to prove refactors of the paint code are pixel-identical.
// Run with --dump <dir> to also write the rendered PNGs for visual review.
#include "enclosurewidget.h"
#include "boxmodel.h"
#include "linephysics.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QImage>
#include <QPainter>
#include <cstdio>
#include <cstring>
#include <cmath>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

static BoxModel makeVented()
{
    BoxModel m;
    m.name = "Vented ref";
    m.encType = BoxModel::EncType::Vented;
    m.fs = 30.0; m.Qms = 4.0; m.Qes = 0.4; m.Qts = 0.36;
    m.Re = 6.0;  m.mms_g = 60.0; m.BL = 12.0; m.Sd_cm2 = 220.0;
    m.Vas_L = 80.0;
    m.volumeL = 40.0; m.fb = 32.0; m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 75.0; m.numPorts = 1;
    m.portFlare = 0; m.numDrivers = 1;
    m.xmax_mm = 8.0; m.xlim_mm = 12.0;
    // Precomputed reference levels the plots normalize against.
    m.eta = 0.005; m.spl = 89.0; m.f3 = 28.0;
    m.color = QColor("#d97706");
    return m;
}

static BoxModel makeSealed()
{
    BoxModel m = makeVented();
    m.name = "Sealed ref";
    m.encType = BoxModel::EncType::Sealed;
    m.volumeL = 25.0;
    // Plots read the precomputed sealed results; fill the ones they use.
    const double alpha = m.Vas_L / m.volumeL;
    m.alpha = alpha;
    m.Fc    = m.fs  * std::sqrt(alpha + 1.0);
    m.Qtc   = m.Qts * std::sqrt(alpha + 1.0);
    m.f3    = m.Fc;          // close enough for rendering purposes
    m.color = QColor("#2563eb");
    return m;
}

// Open quarter-wave line: tapered rectangular duct, lightly stuffed, driver
// offset — every line feature the plots have to cope with at once.
static BoxModel makeLine()
{
    BoxModel m = makeVented();
    m.name = "Line ref";
    m.encType = BoxModel::EncType::TransmissionLine;
    m.lineLength_cm = 170.0; m.lineShape = 1;
    m.lineWidth_mm = 200.0;      m.lineHeight_mm = 100.0;
    m.lineMouthWidth_mm = 150.0; m.lineMouthHeight_mm = 100.0;
    m.lineStuffing_kgm3 = 6.0;   m.lineDriverOffset_pct = 20.0;
    m.Fc = pp::lineQuarterWave(m);   // the f-quarter marker reads Fc
    m.f3 = 30.0;
    m.color = QColor("#16a34a");
    return m;
}

// Drivers at each end of a closed line, unequal offsets.
static BoxModel makeLineDual()
{
    BoxModel m = makeLine();
    m.name = "Line dual";
    m.lineDualDriver = 1; m.lineClosedEnd = 1; m.Fc = 0.0;
    m.lineDriverOffset_pct = 0.0; m.lineDriver2Offset_pct = 12.0;
    m.spl += 10.0 * std::log10(2.0);   // pair sensitivity, as recalculate() sets it
    m.color = QColor("#9333ea");
    return m;
}

template <typename Plot>
static QImage renderPlot(const char *name, const QList<BoxModel> &models)
{
    Plot p;
    p.setModels(models, 0);
    p.resize(640, 320);
    QImage img(p.size(), QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    p.render(&img);

    char buf[80];
    std::snprintf(buf, sizeof(buf), "%s renders non-blank", name);
    // Non-blank: at least 200 distinct-ish pixels differ from the first pixel.
    const QRgb base = img.pixel(0, 0);
    int diff = 0;
    for (int y = 0; y < img.height() && diff < 200; y += 3)
        for (int x = 0; x < img.width() && diff < 200; x += 3)
            if (img.pixel(x, y) != base) ++diff;
    check(diff >= 200, buf);
    return img;
}

static void printHash(const char *name, const QImage &img)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    h.addData(QByteArrayView(reinterpret_cast<const char*>(img.constBits()),
                             img.sizeInBytes()));
    std::printf("hash %-18s %s\n", name, h.result().toHex().constData());
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    const bool wantHashes = argc > 1 && std::strcmp(argv[1], "--hashes") == 0;
    const QString dumpDir = (argc > 2 && std::strcmp(argv[1], "--dump") == 0)
                            ? QString::fromLocal8Bit(argv[2]) : QString();

    const QList<BoxModel> models = { makeVented(), makeSealed() };

    const QImage spl = renderPlot<ResponsePlot>    ("ResponsePlot",     models);
    const QImage gd  = renderPlot<GroupDelayPlot>  ("GroupDelayPlot",   models);
    const QImage vp  = renderPlot<VoltagePlot>     ("VoltagePlot",      models);
    const QImage exc = renderPlot<ExcursionPlot>   ("ExcursionPlot",    models);
    const QImage pv  = renderPlot<PortVelocityPlot>("PortVelocityPlot", models);
    const QImage mx  = renderPlot<MaxSplPlot>      ("MaxSplPlot",       models);

    // Same models with a 24 dB/oct subsonic filter at 25 Hz engaged —
    // SPL/GD/excursion must still render (and differ from the unfiltered set).
    QList<BoxModel> filtered = models;
    for (auto &m : filtered) { m.hpfOrder = 4; m.hpfFreq = 25.0; }
    const QImage fspl = renderPlot<ResponsePlot> ("ResponsePlot+HPF",  filtered);
    const QImage fgd  = renderPlot<GroupDelayPlot>("GroupDelayPlot+HPF", filtered);
    const QImage fexc = renderPlot<ExcursionPlot>("ExcursionPlot+HPF", filtered);
    check(fspl != spl, "HPF visibly changes the SPL plot");
    check(fexc != exc, "HPF visibly changes the excursion plot");

    // Transmission lines (single and dual-driver) next to a vented box: every
    // plot must render them, and the line curves must actually be drawn.
    const QList<BoxModel> lines = { makeLine(), makeLineDual(), makeVented() };
    const QImage lspl = renderPlot<ResponsePlot>    ("ResponsePlot+TL",     lines);
    const QImage lgd  = renderPlot<GroupDelayPlot>  ("GroupDelayPlot+TL",   lines);
    const QImage lvp  = renderPlot<VoltagePlot>     ("VoltagePlot+TL",      lines);
    const QImage lexc = renderPlot<ExcursionPlot>   ("ExcursionPlot+TL",    lines);
    const QImage lpv  = renderPlot<PortVelocityPlot>("PortVelocityPlot+TL", lines);
    const QImage lmx  = renderPlot<MaxSplPlot>      ("MaxSplPlot+TL",       lines);
    {
        // Same list with the lines' data knocked out: the plots must differ,
        // i.e. the two line models contribute visible curves.
        QList<BoxModel> gutted = lines;
        gutted[0].lineLength_cm = 0.0; gutted[1].lineLength_cm = 0.0;
        check(renderPlot<ResponsePlot>  ("ResponsePlot-TL",   gutted) != lspl,
              "line models draw SPL curves");
        check(renderPlot<GroupDelayPlot>("GroupDelayPlot-TL", gutted) != lgd,
              "line models draw group-delay curves");
        check(renderPlot<VoltagePlot>   ("VoltagePlot-TL",    gutted) != lvp,
              "line models draw impedance/voltage curves");
        check(renderPlot<ExcursionPlot> ("ExcursionPlot-TL",  gutted) != lexc,
              "line models draw excursion curves");
        check(renderPlot<MaxSplPlot>    ("MaxSplPlot-TL",     gutted) != lmx,
              "line models draw max-SPL curves");
    }

    if (wantHashes) {
        printHash("ResponsePlot",     spl);
        printHash("GroupDelayPlot",   gd);
        printHash("VoltagePlot",      vp);
        printHash("ExcursionPlot",    exc);
        printHash("PortVelocityPlot", pv);
        printHash("MaxSplPlot",       mx);
    }
    if (!dumpDir.isEmpty()) {
        spl.save(dumpDir + "/ResponsePlot.png");
        gd .save(dumpDir + "/GroupDelayPlot.png");
        vp .save(dumpDir + "/VoltagePlot.png");
        exc.save(dumpDir + "/ExcursionPlot.png");
        pv .save(dumpDir + "/PortVelocityPlot.png");
        mx .save(dumpDir + "/MaxSplPlot.png");
        fspl.save(dumpDir + "/ResponsePlot_HPF.png");
        fgd .save(dumpDir + "/GroupDelayPlot_HPF.png");
        fexc.save(dumpDir + "/ExcursionPlot_HPF.png");
        lspl.save(dumpDir + "/ResponsePlot_TL.png");
        lgd .save(dumpDir + "/GroupDelayPlot_TL.png");
        lvp .save(dumpDir + "/VoltagePlot_TL.png");
        lexc.save(dumpDir + "/ExcursionPlot_TL.png");
        lpv .save(dumpDir + "/PortVelocityPlot_TL.png");
        lmx .save(dumpDir + "/MaxSplPlot_TL.png");
        std::printf("PNGs written to %s\n", qPrintable(dumpDir));
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll plotrender tests passed.\n");
    return g_failures;
}
