// Tests for the PDF report: its content (as the HTML QTextDocument renders),
// the print rendering of the plots, pagination, and the file it writes.
#include "pdfreport.h"
#include "enclosurewidget.h"
#include "theme.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>
#include <cstdio>
#include <cmath>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

// Driver + results the way recalculate() leaves them on a model.
static BoxModel base(const char *name, const QColor &color)
{
    BoxModel m;
    m.name = name; m.color = color;
    m.fs = 41.6; m.Qms = 5.46; m.Qes = 0.37; m.Qts = 0.35;
    m.Re = 3.6;  m.mms_g = 56.2; m.BL = 11.96; m.Sd_cm2 = 208.7; m.Vas_L = 15.9;
    m.xmax_mm = 6.2; m.xlim_mm = 9.0; m.pe_W = 200.0; m.numDrivers = 1;
    m.eta = 0.00302; m.spl = 86.8;
    return m;
}
static BoxModel makeSealed()
{
    BoxModel m = base("Sealed 12 L", QColor("#F59E0B"));      // dark-palette amber
    m.encType = BoxModel::EncType::Sealed; m.volumeL = 12.0;
    m.alpha = m.Vas_L / m.volumeL;
    m.Fc  = m.fs  * std::sqrt(m.alpha + 1.0);
    m.Qtc = m.Qts * std::sqrt(m.alpha + 1.0);
    m.f3  = 89.9;
    return m;
}
static BoxModel makeVented()
{
    BoxModel m = base("Vented 50 L <2 drivers>", QColor("#5EEAD4"));   // dark-palette cyan
    m.encType = BoxModel::EncType::Vented;
    m.numDrivers = 2; m.wiringMode = BoxModel::WiringMode::Parallel;
    m.volumeL = 50.0; m.fb = 38.0; m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 68.0; m.numPorts = 2;
    m.f3 = 36.0; m.spl = 89.8; m.eta = 0.00604;
    return m;
}
static BoxModel makeLine()
{
    BoxModel m = base("Line 1.6 m", QColor("#9333ea"));
    m.encType = BoxModel::EncType::TransmissionLine;
    m.lineLength_cm = 160.0; m.lineShape = 1;
    m.lineWidth_mm = 180.0; m.lineHeight_mm = 100.0; m.lineStuffing_kgm3 = 6.0;
    m.Fc = 47.0; m.f3 = 55.0;
    return m;
}

static QImage renderPrint(bool printMode)
{
    ResponsePlot p;
    p.setAttribute(Qt::WA_DontShowOnScreen);
    p.setPrintMode(printMode);
    p.resize(640, 340);
    p.setModels({ makeVented(), makeSealed() }, -1);
    QImage img(p.size(), QImage::Format_RGB32);
    img.fill(Qt::magenta);
    p.render(&img);
    return img;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    const QList<BoxModel> models = { makeSealed(), makeVented(), makeLine() };
    PdfReportOptions opts;
    opts.projectName = "Test <project>";
    opts.appliedPower = 100.0;
    opts.perDriverMode = true;

    // ── Print palette ─────────────────────────────────────────────
    {
        const QColor darkBg = Theme::instance().plotBg();
        {
            Theme::PrintScope outer;
            check(Theme::instance().printing(), "print scope: active while alive");
            check(Theme::instance().plotBg() == QColor("#FFFFFF")
                  && Theme::instance().pageBg() == QColor("#FFFFFF"), "print scope: white surfaces");
            { Theme::PrintScope inner; }
            check(Theme::instance().printing(), "print scope: nests");
        }
        check(!Theme::instance().printing() && Theme::instance().plotBg() == darkBg,
              "print scope: UI palette restored afterwards");

        check(Theme::printCurveColor(QColor("#5EEAD4")) == QColor("#0F766E"),
              "curve colour: dark-palette cyan maps to its paper sibling");
        check(Theme::printCurveColor(QColor("#0369A1")) == QColor("#0369A1"),
              "curve colour: an already dark colour is kept");
        const QColor pale = Theme::printCurveColor(QColor("#FFF3B0"));
        check(pale.lightnessF() < 0.45f && pale != QColor("#FFF3B0"),
              "curve colour: a pale hand-picked colour is darkened");
    }

    // ── Plot print mode ───────────────────────────────────────────
    {
        const QImage screen = renderPrint(false);
        QImage paper;
        { Theme::PrintScope scope; paper = renderPrint(true); }
        check(QColor(paper.pixel(2, 2)) == QColor("#FFFFFF"), "print plot: white background in dark mode");
        check(QColor(screen.pixel(2, 2)) != QColor("#FFFFFF"), "screen plot: keeps the UI background");
        check(paper != screen, "print plot differs from the screen rendering");

        auto impedance = [](VoltagePlot::Traces t) {
            Theme::PrintScope scope;
            VoltagePlot p;
            p.setAttribute(Qt::WA_DontShowOnScreen);
            p.setPrintMode(true); p.setTraces(t); p.setPower(100.0);
            p.resize(640, 340);
            p.setModels({ makeVented(), makeSealed() }, -1);
            QImage img(p.size(), QImage::Format_RGB32);
            img.fill(Qt::white);
            p.render(&img);
            return img;
        };
        check(impedance(VoltagePlot::Traces::Impedance) != impedance(VoltagePlot::Traces::All),
              "impedance-only rendering differs from the three-quantity plot");
    }

    // ── Report content ────────────────────────────────────────────
    const QString html = PdfReport::reportHtml(models, opts);
    {
        check(html.contains("At a glance") && html.contains("Things to check")
              && html.contains("Model data") && html.contains("Terms used"),
              "content: summary, findings, data and glossary sections");
        check(html.contains("Test &lt;project&gt;") && !html.contains("Test <project>"),
              "content: project name is escaped");
        check(html.contains("Vented 50 L &lt;2 drivers&gt;"), "content: model names are escaped");
        check(html.contains("100 W per driver"), "content: states the applied power and its basis");

        // η₀ is stored as a fraction; the report must print percent.
        check(html.contains("Efficiency") && html.contains(">0.30<") && html.contains(">0.60<"),
              "content: efficiency printed in percent");
        check(!html.contains(">0.003<") && !html.contains(">0.006<") && !html.contains("eta0"),
              "content: efficiency not printed as a bare fraction");

        // Two drivers at 100 W each: 200 W in the model, +23 dB over 1 W.
        check(html.contains(">200<"), "content: total power of a two-driver model");
        check(html.contains(QString::number(89.8 + 10.0 * std::log10(200.0), 'f', 1)),
              "content: passband level uses the model's total power");

        check(html.contains("plot://spl") && html.contains("plot://imp")
              && html.contains("plot://gd") && html.contains("plot://exc")
              && html.contains("plot://max") && html.contains("plot://pv"),
              "content: every applicable plot is referenced");
        check(!html.contains("plot://volt"), "content: no combined voltage/current/impedance plot");
        check(html.contains("Line length (m)") && html.contains("Quarter-wave (Hz)"),
              "content: transmission-line rows present for a line model");
        {
            BoxModel stuffed = makeLine();
            stuffed.lineStuffing_kgm3 = 20.0;
            stuffed.Fc = 0.0;                      // what the page stores for it
            const QString h = PdfReport::reportHtml({ stuffed }, opts);
            check(h.contains("quarter-wave&nbsp;damped") && h.contains(" empty)"),
                  "content: a heavily stuffed line is reported as damped, with the empty figure");
            check(!html.contains("quarter-wave&nbsp;damped"), "content: other lines keep their figure");
        }
        {
            // Stuffing: the line always says what it has; a box only when it has some.
            check(html.contains("Stuffing (kg/m&sup3;)") && html.contains("Stuffing weight (g)"),
                  "content: the line's stuffing and its weight");
            check(!html.contains("Acts like (L)"), "content: no apparent size without a stuffed box");
            BoxModel stuffed = makeSealed();
            stuffed.stuffing_kgm3 = 16.0;
            const QString h = PdfReport::reportHtml({ stuffed }, opts);
            check(h.contains("Stuffing (kg/m&sup3;)") && h.contains("Acts like (L)")
                  && h.contains(">192<") && h.contains(">14.5<"),
                  "content: a stuffed 12 L box: 16 kg/m3, 192 g, acts like 14.5 L");
            const QString none = PdfReport::reportHtml({ makeSealed(), makeVented() }, opts);
            check(!none.contains("Stuffing"), "content: no stuffing rows when nothing is stuffed");
            BoxModel bp = makeVented();
            bp.encType = BoxModel::EncType::Bandpass4;
            bp.volumeFront_L = 20.0; bp.fbFront = 60.0; bp.stuffing_kgm3 = 10.0;
            check(PdfReport::reportHtml({ bp }, opts).contains("rear 10, front none"),
                  "content: a bandpass box says which chamber is stuffed");
        }
        check(html.contains("2 drivers, parallel"), "content: driver count and wiring shown");

        // Colour key is real colour: filled cells in the paper-safe hue.
        check(html.contains("bgcolor='#0f766e'") && !html.contains("#5eead4", Qt::CaseInsensitive),
              "content: colour chips use the paper-safe colour");
        check(html.contains("<b>M1</b>") && html.contains("<b>M3</b>"), "content: models are numbered");

        // Enclosure drawings: one per model, with its size underneath.
        check(html.contains("Enclosures, to scale") && html.contains("enc://m0")
              && html.contains("enc://m2") && !html.contains("enc://m3"),
              "enclosures: one drawing per model");
        check(html.contains("mm inside") && html.contains("Port 2 &times; &Oslash; 68") == false
              && html.contains(QString::fromUtf8("Port 2 × Ø 68 × ")),
              "enclosures: box size and port size under the drawing");
        check(html.contains("Line 1.60 m, unfolded") && html.contains("own scale"),
              "enclosures: a line is unfolded, at its own scale");
        check(html.contains("The boxes share one scale"), "enclosures: says the boxes share a scale");
        // A port that cannot fit the assumed box is said under its drawing, in red.
        BoxModel longPort = makeVented();
        longPort.portShape = 1; longPort.portWidth_mm = 150.0; longPort.portHeight_mm = 40.0;
        const QString hp = PdfReport::reportHtml({ longPort }, opts);
        check(hp.contains("it needs a bend or a deeper box") && hp.contains("<font color='#B91C1C'>Port reaches"),
              "enclosures: a port that does not fit is flagged in red");
        check(!hp.contains("The boxes share one scale"), "enclosures: one model, nothing to compare");
    }
    {
        // Entered inside dimensions: stated under the drawing and in the table.
        check(!html.contains("Inside size (mm)") && !html.contains("mm inside, as entered"),
              "dimensions: nothing entered, no row and no claim");
        BoxModel built = makeVented(); built.numDrivers = 1;
        built.boxWidth_mm = 300.0; built.boxHeight_mm = 450.0; built.boxDepth_mm = 420.0;   // 56.7 L for 50 L
        const QString hd = PdfReport::reportHtml({ built, makeSealed() }, opts);
        check(hd.contains("300 &times; 450 &times; 420 mm inside, as entered")
              && !hd.contains("&asymp; 300 &times; 450"), "dimensions: entered size under the drawing, without the approx sign");
        check(hd.contains("Inside size (mm)") && hd.contains(">300 &times; 450 &times; 420<"),
              "dimensions: entered size in the enclosure table");
        check(hd.contains("These dimensions enclose 56.7 L"), "dimensions: gross volume is noted");
        BoxModel partial = makeVented(); partial.boxDepth_mm = 300.0;
        const QString hp2 = PdfReport::reportHtml({ partial }, opts);
        check(hp2.contains("(depth entered)") && hp2.contains(">auto &times; auto &times; 300<"),
              "dimensions: a single entered dimension is named, the rest shown as auto");
        BoxModel tooSmall = built; tooSmall.boxDepth_mm = 200.0;                            // 27 L for 50 L
        check(PdfReport::reportHtml({ tooSmall }, opts)
                  .contains("<font color='#B91C1C'>These dimensions enclose 27.0 L, less than"),
              "dimensions: a box too small for the volume is flagged in red");
    }
    {
        // 4th-order bandpass: its one port is the Port tab's main port. The data
        // table must print that port (size, count, ends), not the 6th-order
        // front-port fields a BP4 cannot edit.
        BoxModel bp4 = base("Bandpass 4th", QColor("#22C55E"));
        bp4.encType = BoxModel::EncType::Bandpass4;
        bp4.volumeL = 10.0; bp4.volumeFront_L = 12.0; bp4.fbFront = 65.0; bp4.QLFront = 7.0;
        bp4.portShape = 0; bp4.portWidth_mm = 63.0; bp4.numPorts = 2; bp4.portFlare = 2;
        bp4.portFrontShape = 0; bp4.portFrontWidth_mm = 91.0; bp4.numPortsFront = 3;
        bp4.portFrontFlare = 0;
        const QString hb = PdfReport::reportHtml({ bp4 }, opts);
        check(hb.contains("2 &times; &Oslash;63 mm"), "BP4: the table shows the Port tab's port");
        check(!hb.contains("&Oslash;91") && !hb.contains("3 &times;"),
              "BP4: the unused 6th-order front-port fields are not printed");
        check(hb.contains("both flared") && !hb.contains(">straight<"),
              "BP4: port ends follow the Port tab's flare");

        // 6th order keeps two ports: rear from the main fields, front from its own.
        BoxModel bp6 = bp4; bp6.encType = BoxModel::EncType::Bandpass6; bp6.fb = 40.0; bp6.QL = 7.0;
        const QString h6 = PdfReport::reportHtml({ bp6 }, opts);
        check(h6.contains("2 &times; &Oslash;63 mm") && h6.contains("3 &times; &Oslash;91 mm"),
              "BP6: the table shows the rear and the front port");
        check(h6.contains("rear both flared, front straight"),
              "BP6: port ends named per port when they differ");
    }
    {
        // A sealed-only report: no port plot, no line rows, no set-up table.
        const QString h = PdfReport::reportHtml({ makeSealed() }, opts);
        check(!h.contains("plot://pv"), "sealed only: no port air-speed plot");
        check(!h.contains("Line length") && !h.contains("Front volume"),
              "sealed only: rows of other enclosure types are dropped");
        check(h.contains("1 model ") || h.contains("1 model&"), "sealed only: singular model count");

        PdfReportOptions total = opts; total.perDriverMode = false;
        check(PdfReport::reportHtml(models, total).contains("100 W per model"),
              "total-power mode is stated as such");

        PdfReportOptions cabin = opts;
        cabin.cabin = cabingain::CabinEnv{ 23.2, 4.6, 11.5 };
        cabin.cabinName = "Polo closed";
        const QString hc = PdfReport::reportHtml(models, cabin);
        check(hc.contains("in-cabin correction") && hc.contains("Polo closed"),
              "in-cabin correction is named in the report");

        PdfReportOptions low = opts; low.appliedPower = 1.0;
        const QString hl = PdfReport::reportHtml({ makeSealed() }, low);
        check(hl.contains("every model stays within"), "nothing exceeded: says so plainly");
        check(html.contains("Cone travel exceeds Xmax"), "limits exceeded: finding is listed");
    }

    // ── Pagination onto an image (the same code path as the PDF) ───
    {
        const int dpi = 150;
        QImage img(QSize(1028, 1589), QImage::Format_RGB32);     // A4 text area at 150 dpi
        img.setDotsPerMeterX(qRound(dpi / 0.0254));
        img.setDotsPerMeterY(qRound(dpi / 0.0254));
        img.fill(Qt::white);
        int breaks = 0, inkedPages = 0;
        auto inked = [&] {
            int n = 0;
            for (int y = 0; y < img.height() - 60; y += 7)
                for (int x = 0; x < img.width(); x += 7)
                    if (img.pixel(x, y) != QColor(Qt::white).rgb()) ++n;
            return n > 20;          // one line of text is enough; blank paper has none
        };
        const int pages = PdfReport::paintReport(&img, [&] {
            if (inked()) ++inkedPages;
            ++breaks; img.fill(Qt::white);
        }, models, opts);
        if (inked()) ++inkedPages;
        std::printf("      report for %d models: %d pages\n", int(models.size()), pages);
        check(pages >= 4 && pages <= 8, "pagination: summary, plot pages and data pages");
        check(breaks == pages - 1, "pagination: one page break between consecutive pages");
        check(inkedPages == pages, "pagination: no empty pages");
        check(!Theme::instance().printing(), "print scope is released after painting");
        check(PdfReport::paintReport(&img, {}, {}, opts) == 0, "no models: nothing is painted");
    }

    // ── The file ──────────────────────────────────────────────────
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("report.pdf");
        check(PdfReport::writeReport(path, models, opts), "writeReport: succeeds");
        QFile f(path);
        check(f.open(QIODevice::ReadOnly) && f.read(5) == "%PDF-", "writeReport: output is a PDF");
        check(QFileInfo(path).size() > 50 * 1024, "writeReport: file has real content");
        f.close();
        check(!PdfReport::writeReport(dir.filePath("no/such/folder/report.pdf"), models, opts),
              "writeReport: reports failure when the file cannot be created");
        check(!PdfReport::writeReport(dir.filePath("empty.pdf"), {}, opts),
              "writeReport: refuses an empty model list");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll pdfreport tests passed.\n");
    return g_failures;
}
