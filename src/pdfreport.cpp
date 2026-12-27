#include "pdfreport.h"
#include "enclosurewidget.h"   // BoxModel + the plot classes
#include "driverdb.h"          // for DriverDatabase
#include "diagrams/enclosurediagram.h"
#include "effectivemodel.h"    // the driver the simulations see
#include "enclosuregeometry.h" // sizes and fit findings under each drawing
#include "linephysics.h"       // transmission-line geometry readouts
#include "reportsummary.h"     // per-model figures and findings
#include "theme.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRadioButton>
#include <QTextDocument>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

// ─────────────────────────────────────────────────────────────────
//  PDF report
//
//  Layout is HTML rendered by QTextDocument (tables only — no flexbox
//  or grid), painted page by page so each page gets a footer.
//
//  Sizes are TRUE sizes: the document is laid out against the output
//  device, so 8 pt is 8 pt on paper. (QTextDocument::print() with an
//  explicit page size lays out at 96 dpi and maps one layout unit to
//  one device pixel — at the writer's 150 dpi that shrank every font
//  to 64 %, the reason the old report's tables came out near 5 pt.)
//
//  Plots are the on-screen plot widgets rendered in print mode at
//  their natural size for the text column (so their 8 pt labels are
//  8 pt on paper too) with a pixel multiplier for sharpness, under
//  the theme's paper palette.
// ─────────────────────────────────────────────────────────────────

namespace {

// ── Small helpers ────────────────────────────────────────────────

QString fmt(double v, int decimals = 2) { return QString::number(v, 'f', decimals); }
QString esc(const QString &s)           { return s.toHtmlEscaped(); }
/// "Not applicable" cell — pale, so a sparse table reads as its real values.
QString naCell() { return QStringLiteral("<font color='#B4B4B4'>&ndash;</font>"); }

/// "100", "2.5", "0.25" — a power or count without padding zeros.
QString trim(double v)
{
    QString s = QString::number(v, 'f', v < 10.0 ? 2 : (v < 100.0 ? 1 : 0));
    if (s.contains('.')) { while (s.endsWith('0')) s.chop(1); if (s.endsWith('.')) s.chop(1); }
    return s;
}

QString encTypeLabel(BoxModel::EncType t) {
    switch (t) {
    case BoxModel::EncType::Sealed:    return "Sealed";
    case BoxModel::EncType::Vented:    return "Vented";
    case BoxModel::EncType::IB:        return "Infinite baffle";
    case BoxModel::EncType::Bandpass4: return "Bandpass (4th order)";
    case BoxModel::EncType::Bandpass6: return "Bandpass (6th order)";
    case BoxModel::EncType::TransmissionLine: return "Transmission line";
    }
    return "Unknown";
}
bool hasPort(BoxModel::EncType t) {
    return t == BoxModel::EncType::Vented
        || t == BoxModel::EncType::Bandpass4
        || t == BoxModel::EncType::Bandpass6;
}
bool isBandpass(BoxModel::EncType t) {
    return t == BoxModel::EncType::Bandpass4
        || t == BoxModel::EncType::Bandpass6;
}
bool isLine(BoxModel::EncType t) { return t == BoxModel::EncType::TransmissionLine; }

// "2 × Ø68 mm" / "1 × 150 × 40 mm" for a table cell. The port comes from
// portgeo so the table names the same port the Port tab and the drawing do
// (a 4th-order bandpass keeps its one port in the main port fields).
QString portCell(const portgeo::PortSpec &p)
{
    if (!p.valid) return naCell();
    const double w = std::round(p.width_m  * 1e6) / 1e3;   // m → mm, free of 1e-13 noise
    const double h = std::round(p.height_m * 1e6) / 1e3;
    const QString size = p.shape == 0
        ? QStringLiteral("&Oslash;%1 mm").arg(trim(w))
        : QStringLiteral("%1 &times; %2 mm").arg(trim(w), trim(h));
    return QStringLiteral("%1 &times; %2").arg(p.count).arg(size);
}
QString flareText(int f)
{
    return f == 2 ? "both flared" : f == 1 ? "one flared" : "straight";
}

const char *kRed   = "#B91C1C";
const char *kGreen = "#15803D";
const char *kGrey  = "#555555";
const char *kHead  = "#E9E9E9";   // table header fill
const char *kZebra = "#F6F6F6";   // alternate row fill
const char *kRule  = "#CFCFCF";   // hairlines

// ── Per-model context ────────────────────────────────────────────

struct Entry {
    BoxModel raw;                 ///< as entered — the tables show the record's values
    BoxModel eff;                 ///< as simulated — what the plots draw
    QColor   ink;                 ///< paper-safe curve colour
    QString  tag;                 ///< "M1", "M2", …
    report::ModelSummary sum;
};

QList<Entry> buildEntries(const QList<BoxModel> &models, const PdfReportOptions &o)
{
    Theme::PrintScope paper;      // palette fallback for models without a colour
    QList<Entry> out;
    out.reserve(models.size());
    for (int i = 0; i < models.size(); ++i) {
        Entry e;
        e.raw = models[i];
        e.ink = e.raw.color.isValid() ? Theme::printCurveColor(e.raw.color) : paletteColor(i);
        e.eff = effmodel::simulated(e.raw);
        e.eff.color = e.ink;
        e.tag = QStringLiteral("M%1").arg(i + 1);
        e.sum = report::summarise(e.raw, o.appliedPower, o.perDriverMode);
        out.append(e);
    }
    return out;
}

QString displayName(const Entry &e)
{ return e.raw.name.isEmpty() ? QStringLiteral("(unnamed)") : esc(e.raw.name); }

QString unitWord(const Entry &e, bool plural)
{
    return e.sum.isobaric ? (plural ? QStringLiteral("pairs")   : QStringLiteral("pair"))
                          : (plural ? QStringLiteral("drivers") : QStringLiteral("driver"));
}

QString wiringWord(BoxModel::WiringMode w)
{
    switch (w) {
    case BoxModel::WiringMode::Parallel: return QStringLiteral("parallel");
    case BoxModel::WiringMode::Separate: return QStringLiteral("separate amps");
    default:                             return QStringLiteral("series");
    }
}

/// "2 drivers, parallel" / "1 isobaric pair" / "1 driver".
QString driversText(const Entry &e)
{
    const int n = e.sum.units;
    QString s = e.sum.isobaric
        ? QStringLiteral("%1 isobaric %2").arg(n).arg(unitWord(e, n != 1))
        : QStringLiteral("%1 %2").arg(n).arg(unitWord(e, n != 1));
    if (n > 1) s += QStringLiteral(", ") + wiringWord(e.raw.wiringMode);
    return s;
}

QString filterText(const BoxModel &m)
{
    if (m.hpfOrder < 2) return QString();
    return QStringLiteral("%1 dB/oct high-pass at %2 Hz").arg(m.hpfOrder * 6).arg(trim(m.hpfFreq));
}

QString powerSentence(const PdfReportOptions &o)
{
    return o.perDriverMode
        ? QStringLiteral("%1 W per driver").arg(trim(o.appliedPower))
        : QStringLiteral("%1 W per model").arg(trim(o.appliedPower));
}

// ── Colour key ───────────────────────────────────────────────────

/// Colour chip + M-number + name for every model, in two columns once there
/// are more than three. The chip is a filled table cell: QTextDocument does
/// not render sized inline blocks, which left the old legend without colour.
QString legendTable(const QList<Entry> &es)
{
    const int n    = es.size();
    const int cols = n > 3 ? 2 : 1;
    const int rows = (n + cols - 1) / cols;
    QString h = "<table cellspacing='0' cellpadding='2' width='100%'>";
    for (int r = 0; r < rows; ++r) {
        h += "<tr>";
        for (int c = 0; c < cols; ++c) {
            const int i = c * rows + r;               // column-major: M1..Mk down the left
            if (i < n) {
                h += QStringLiteral(
                    "<td width='16' bgcolor='%1'></td>"
                    "<td width='4'></td>"
                    "<td width='32'><b>%2</b></td>"
                    "<td>%3</td>")
                    .arg(es[i].ink.name(), es[i].tag, displayName(es[i]));
            } else {
                h += "<td></td><td></td><td></td><td></td>";
            }
            if (c + 1 < cols) h += "<td width='14'></td>";
        }
        h += "</tr>";
    }
    h += "</table>";
    return h;
}

// ── First page: what was simulated, and what it means ────────────

QString typeAndTuning(const Entry &e)
{
    const BoxModel &m = e.raw;
    using ET = BoxModel::EncType;
    switch (m.encType) {
    case ET::Sealed:
        return QStringLiteral("Sealed %1 L<br>F<sub>c</sub> %2 Hz, Q<sub>tc</sub> %3")
            .arg(trim(m.volumeL), fmt(m.Fc, 0), fmt(m.Qtc, 2));
    case ET::Vented:
        return QStringLiteral("Vented %1 L<br>tuned to %2 Hz").arg(trim(m.volumeL), fmt(m.fb, 0));
    case ET::IB:
        return QStringLiteral("Infinite baffle<br>Q<sub>ts</sub> %1").arg(fmt(m.Qtc, 2));
    case ET::Bandpass4:
        return QStringLiteral("Bandpass 4th, %1 + %2 L<br>front tuned to %3 Hz")
            .arg(trim(m.volumeL), trim(m.volumeFront_L), fmt(m.fbFront, 0));
    case ET::Bandpass6:
        return QStringLiteral("Bandpass 6th, %1 + %2 L<br>tuned to %3 and %4 Hz")
            .arg(trim(m.volumeL), trim(m.volumeFront_L), fmt(m.fb, 0), fmt(m.fbFront, 0));
    case ET::TransmissionLine: {
        const QString len = fmt(m.lineLength_cm / 100.0, 2);
        if (m.lineDualDriver)
            return QStringLiteral("Line %1 m<br>a driver at each end").arg(len);
        if (m.lineClosedEnd)
            return QStringLiteral("Closed line %1 m").arg(len);
        if (m.Fc > 0)
            return QStringLiteral("Line %1 m<br>quarter-wave %2 Hz").arg(len, fmt(m.Fc, 0));
        return pp::lineResonanceDamped(m)
            ? QStringLiteral("Line %1 m<br>quarter-wave damped").arg(len)
            : QStringLiteral("Line %1 m").arg(len);
    }
    }
    return encTypeLabel(m.encType);
}

QString cutoffText(const Entry &e)
{
    const BoxModel &m = e.raw;
    if (isBandpass(m.encType))
        return (m.f3Low > 0 && m.f3High > 0)
            ? QStringLiteral("%1&ndash;%2").arg(fmt(m.f3Low, 0), fmt(m.f3High, 0)) : naCell();
    return m.f3 > 0 ? fmt(m.f3, 0) : naCell();
}

/// "value / limit" — red when the limit is exceeded. The unit is in the
/// column header, which keeps the cell short enough never to wrap.
QString againstLimit(double value, double limit, bool over, int decimals)
{
    if (!(value > 0.0)) return naCell();
    QString s = limit > 0.0
        ? QStringLiteral("%1&nbsp;/&nbsp;%2").arg(fmt(value, decimals), trim(limit))
        : fmt(value, decimals);
    return over ? QStringLiteral("<font color='%1'><b>%2</b></font>").arg(kRed, s) : s;
}

QString glanceTable(const QList<Entry> &es)
{
    auto th = [](const QString &t, const char *align = "left", const char *width = "") {
        return QStringLiteral("<td bgcolor='%1' align='%2'%3><b>%4</b></td>")
            .arg(kHead, align,
                 *width ? QStringLiteral(" width='%1'").arg(width) : QString(), t);
    };
    QString h = "<table cellspacing='0' cellpadding='4' width='100%'>";
    // Every column gets an explicit share: QTextDocument otherwise squeezes
    // the names, and it breaks over-long cells mid-word, so the figure
    // columns are sized for their widest content ("16.5 / 6.2 mm").
    h += "<tr>" + th("", "left") + th("Model", "left", "26%") + th("Enclosure", "left", "20%")
       + th("&minus;3&nbsp;dB<br>Hz", "right", "8%") + th("Level<br>dB", "right", "7%")
       + th("Cone&nbsp;travel<br>mm&nbsp;/&nbsp;X<sub>max</sub>", "right", "11%")
       + th("Port&nbsp;speed<br>m/s&nbsp;/&nbsp;limit", "right", "11%")
       + th("Load<br>&Omega;", "right", "6%") + th("Limits", "left", "9%") + "</tr>";

    for (int i = 0; i < es.size(); ++i) {
        const Entry &e = es[i];
        const auto  &s = e.sum;
        const QString bg = (i % 2) ? QStringLiteral(" bgcolor='%1'").arg(kZebra) : QString();

        QString model = QStringLiteral("<b>%1</b>&nbsp; %2").arg(e.tag, displayName(e));
        QStringList notes;
        if (s.units > 1 || s.isobaric) notes << driversText(e);
        if (e.raw.addedMass_g > 0)     notes << QStringLiteral("+%1 g added mass").arg(trim(e.raw.addedMass_g));
        const QString hp = filterText(e.raw);
        if (!hp.isEmpty())             notes << hp;
        if (!notes.isEmpty())
            model += QStringLiteral("<br><font color='%1'>%2</font>").arg(kGrey, notes.join(" &middot; "));

        QStringList ports;
        for (const auto &p : s.ports) {
            QString t = againstLimit(p.speed.value, p.limit, !p.over.isEmpty(), 1);
            if (s.ports.size() > 1) t = p.label.section(' ', 0, 0) + ": " + t;
            ports << t;
        }

        QStringList flags;
        if (!s.overXmax.isEmpty()) flags << "X<sub>max</sub>";
        if (s.overPort())          flags << "port";
        if (s.overPower())         flags << "power";
        const QString verdict = flags.isEmpty()
            ? QStringLiteral("<font color='%1'><b>OK</b></font>").arg(kGreen)
            : QStringLiteral("<font color='%1'><b>%2</b></font>").arg(kRed, flags.join(",&nbsp;"));

        h += QStringLiteral("<tr>"
                            "<td width='14' bgcolor='%1'></td>"
                            "<td%2>%3</td><td%2>%4</td>"
                            "<td%2 align='right'>%5</td><td%2 align='right'>%6</td>"
                            "<td%2 align='right'>%7</td><td%2 align='right'>%8</td>"
                            "<td%2 align='right'>%9</td>")
                 .arg(e.ink.name(), bg, model,
                      typeAndTuning(e).replace(QLatin1Char(' '), QStringLiteral("&nbsp;")),
                      cutoffText(e),
                      std::isfinite(s.passbandDb) ? fmt(s.passbandDb, 1) : naCell(),
                      againstLimit(s.travel.value, s.xmax, !s.overXmax.isEmpty(), 1),
                      ports.isEmpty() ? naCell() : ports.join("<br>"),
                      s.zMin.value > 0 ? fmt(s.zMin.value, 1) : naCell());
        h += QStringLiteral("<td%1>%2</td></tr>").arg(bg, verdict);
    }
    h += "</table>";
    return h;
}

QString findingsBlock(const QList<Entry> &es, const PdfReportOptions &o)
{
    QString h = "<h3>Things to check</h3>";
    int flagged = 0;
    for (const Entry &e : es) {
        const QStringList f = report::findings(e.sum);
        if (f.isEmpty()) continue;
        ++flagged;
        h += QStringLiteral("<p><b>%1 &nbsp;%2</b><br>%3</p>")
                 .arg(e.tag, displayName(e), esc(f.join(" ")));
    }
    if (flagged == 0)
        h += QStringLiteral("<p>At %1 every model stays within its cone-travel, port-speed and "
                            "rated-power limits from %2 Hz up.</p>")
                 .arg(powerSentence(o), trim(report::kBandLo));
    else if (flagged < es.size())
        h += QStringLiteral("<p><font color='%1'>Models not listed stay within their limits at "
                            "this power.</font></p>").arg(kGrey);
    return h;
}

QString conditionsBlock(const QList<Entry> &es, const PdfReportOptions &o)
{
    bool multi = false, filtered = false;
    for (const Entry &e : es) {
        if (e.sum.units > 1) multi = true;
        if (e.raw.hpfOrder >= 2) filtered = true;
    }
    QString power = QStringLiteral("<b>%1</b>").arg(powerSentence(o));
    if (o.perDriverMode && multi)
        power += " &mdash; a model with several drivers receives that for each of them";
    else if (!o.perDriverMode && multi)
        power += " &mdash; shared between the drivers of a multi-driver model";

    QString space = o.cabin
        ? QStringLiteral("The SPL plot includes the in-cabin correction <b>%1</b> "
                         "(resonance %2 Hz, Q %3, %4%5 dB); all other figures are free-field.")
              .arg(o.cabinName.isEmpty() ? QStringLiteral("(unnamed)") : esc(o.cabinName),
                   fmt(o.cabin->f0, 0), fmt(o.cabin->Q, 1),
                   o.cabin->gain >= 0 ? "+" : "", fmt(o.cabin->gain, 0))
        : QStringLiteral("Free field at 1 m with the speaker radiating into half space "
                         "&mdash; no room or cabin gain.");

    QString h = "<table cellspacing='0' cellpadding='2'>";
    auto row = [&](const QString &k, const QString &v) {
        h += QStringLiteral("<tr><td width='96'><font color='%1'>%2</font></td><td>%3</td></tr>")
                 .arg(kGrey, k, v);
    };
    row("Applied power", power);
    row("Listening space", space);
    if (filtered)
        row("Filters", "Models with a subsonic (high-pass) filter are simulated with it; "
                       "see the model table.");
    h += "</table>";
    return h;
}

// ── Plots ────────────────────────────────────────────────────────

struct PlotSpec { QString key, title, caption; };

QList<PlotSpec> plotSpecs(const QList<Entry> &es, const PdfReportOptions &o)
{
    bool anyMax = false, anyExc = false, anyPort = false, anyZ = false, anyBp6 = false,
         anySeparate = false;
    for (const Entry &e : es) {
        anyMax  = anyMax  || hasMaxSplData(e.eff);
        anyExc  = anyExc  || hasExcursionData(e.eff);
        anyPort = anyPort || !e.sum.ports.isEmpty();
        anyZ    = anyZ    || hasSystemZData(e.eff);
        anyBp6  = anyBp6  || e.raw.encType == BoxModel::EncType::Bandpass6;
        anySeparate = anySeparate || (e.sum.units > 1
                          && e.raw.wiringMode == BoxModel::WiringMode::Separate);
    }
    const QString pw = powerSentence(o);

    QList<PlotSpec> out;
    {
        QString c = QStringLiteral(
            "Sound level at 1 m with %1. The <b>solid</b> line is the total output. The thin "
            "<b>dashed</b> and <b>dotted</b> lines are the parts it is made of &mdash; dashed: the "
            "cone, dotted: the port or line exit (6th-order bandpass: rear and front port). "
            "Where the parts sit above the total they are partly cancelling each other.").arg(pw);
        if (o.cabin)
            c += QStringLiteral(" Includes the in-cabin correction &ldquo;%1&rdquo;.")
                     .arg(esc(o.cabinName));
        out.append({ "spl", "SPL response", c });
    }
    if (anyMax)
        out.append({ "max", "Maximum SPL", QStringLiteral(
            "The loudest each design can play at each frequency before the cone reaches "
            "X<sub>max</sub> or the port reaches its air-speed limit, whichever comes first "
            "&mdash; independent of the applied power. The <b>dashed</b> line is the level at "
            "the driver's rated continuous power: where the solid line is above it, the "
            "amplifier power runs out before the mechanics do.") });
    if (anyExc)
        out.append({ "exc", "Cone excursion", QStringLiteral(
            "Peak cone travel with %1. The horizontal <b>dashed</b> line is each driver's "
            "X<sub>max</sub> (clean, linear travel) and the <b>dotted</b> line its "
            "X<sub>lim</sub> (risk of damage). The curve should stay under the dashed line "
            "in the range the speaker will be used.").arg(pw) });
    if (anyPort) {
        QString c = QStringLiteral(
            "Peak air speed in the port with %1. Above the red <b>dashed</b> limit &mdash; "
            "17 m/s for a straight port, 22 with one flared end, 28 with both &mdash; the "
            "port starts to make audible noise.").arg(pw);
        if (anyBp6)
            c += " 6th-order bandpass: solid = front port, dashed = rear port.";
        out.append({ "pv", "Port air speed", c });
    }
    if (anyZ) {
        QString c = QStringLiteral(
            "The electrical load the amplifier sees. The peaks are the system's resonances "
            "&mdash; in a vented box the dip between the two peaks marks the tuning frequency "
            "&mdash; and the lowest point is the load the amplifier must be able to drive. The "
            "voltage and current needed for a given power follow from it (see Results).");
        if (anySeparate)
            c += " Models wired to separate amplifiers show one amplifier channel.";
        out.append({ "imp", "Impedance", c });
    }
    out.append({ "gd", "Group delay", QStringLiteral(
        "How long each frequency is delayed on its way through the system. Lower and "
        "smoother means tighter-sounding bass; a peak near the tuning frequency is normal "
        "for vented and bandpass designs.") });
    return out;
}

/// Pixel multiplier for the plot bitmaps: ~290 dpi across the text column.
constexpr double kPlotDpr = 3.0;

/// Plot height / width when no page is being fitted (reportHtml for tests).
constexpr double kPlotAspect = 0.53;

// ── Enclosure drawings ───────────────────────────────────────────

constexpr int    kEncCols   = 3;       ///< drawings per row
constexpr double kEncAspect = 0.60;    ///< height / width of one drawing

/// Size of one drawing in CSS pixels, from the width of the text column.
QSize enclosureCell(int columnCssWidth)
{
    const int w = columnCssWidth / kEncCols - 10;
    return { w, int(std::lround(w * kEncAspect)) };
}

EnclosureDrawOptions enclosureOptions(const Entry &e, double maxScale)
{
    EnclosureDrawOptions o;
    o.accent   = e.ink;
    o.detail   = EnclosureDrawOptions::Detail::Section;
    // Boxes share one scale; a line is metres long and keeps its own.
    o.maxScale = isLine(e.raw.encType) ? 0.0 : maxScale;
    return o;
}

/// The scale at which every box in the report still fits its cell.
double sharedEnclosureScale(const QList<Entry> &es, QSize cell)
{
    Theme::PrintScope paper;
    QImage probe(8, 8, QImage::Format_RGB32);
    QPainter p(&probe);
    DiagramPainter d(p, QRectF(QPointF(0, 0), cell));
    double shared = 0.0;
    for (const Entry &e : es) {
        if (isLine(e.raw.encType)) continue;
        const double s = enclosureScale(d, e.raw, enclosureOptions(e, 0.0));
        if (s > 0.0) shared = shared > 0.0 ? std::min(shared, s) : s;
    }
    return shared;
}

QImage renderEnclosure(const Entry &e, QSize cell, double maxScale)
{
    Theme::PrintScope paper;
    QImage img(cell * kPlotDpr, QImage::Format_RGB32);
    img.setDevicePixelRatio(kPlotDpr);
    img.fill(Qt::white);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        DiagramPainter d(p, QRectF(QPointF(0, 0), cell));
        drawEnclosure(d, e.raw, enclosureOptions(e, maxScale));
    }
    img.setDevicePixelRatio(1.0);   // the HTML gives the display size explicitly
    return img;
}

/// What stands under a drawing: its size, its ports, and anything that does
/// not fit (in red).
QString enclosureCaption(const Entry &e)
{
    using ET = BoxModel::EncType;
    const encgeo::Layout l = encgeo::layoutFor(e.raw);
    QStringList lines;
    if (e.raw.encType == ET::TransmissionLine) {
        if (l.valid)
            lines << QStringLiteral("Line %1 m, unfolded &middot; own scale").arg(fmt(l.lineLength_m, 2));
    } else if (e.raw.encType == ET::IB) {
        lines << QStringLiteral("Infinite baffle: no box");
    } else if (l.valid) {
        // Entered dimensions are stated as such; derived ones keep their "≈".
        QString size = QStringLiteral("%1 &times; %2 &times; %3 mm inside")
                           .arg(encgeo::mm(l.box.w), encgeo::mm(l.box.h), encgeo::mm(l.box.d));
        if (l.box.given() == 3) {
            size += QStringLiteral(", as entered");
        } else {
            size.prepend(QStringLiteral("&asymp; "));
            QStringList own;
            if (l.box.wGiven) own << QStringLiteral("width");
            if (l.box.hGiven) own << QStringLiteral("height");
            if (l.box.dGiven) own << QStringLiteral("depth");
            if (!own.isEmpty())
                size += QStringLiteral(" (%1 entered)").arg(own.join(QStringLiteral(" and ")));
        }
        lines << size;
        for (const encgeo::PortView *pv : { &l.frontPort, &l.port })
            if (pv->present) lines << esc(QStringLiteral("%1 %2").arg(pv->name, pv->sizeText()));
        for (const QString &f : l.facts) lines << esc(f);
    }
    for (const QString &w : l.warnings)
        lines << QStringLiteral("<font color='%1'>%2</font>").arg(kRed, esc(w));
    return QStringLiteral("<font color='%1'><b>%2</b></font> %3<br>%4")
        .arg(e.ink.name(), e.tag, displayName(e), lines.join("<br>"));
}

/// Every enclosure in section, three to a row.
QString enclosuresBlock(const QList<Entry> &es, QSize cell)
{
    bool anyLine = false, anyBox = false;
    for (const Entry &e : es) (isLine(e.raw.encType) ? anyLine : anyBox) = true;
    QString h = QStringLiteral("<h3>Enclosures, to scale</h3><p class='note'>Side sections, front "
        "on the left. A box is drawn with the inside dimensions entered for it; where none were "
        "entered, its shape is assumed from the volume (sized to take the driver and port). "
        "Drivers, ports and chamber splits are drawn at true size; a very long port is "
        "shortened with a break and its length written on it.");
    if (anyBox && es.size() > 1)
        h += QStringLiteral(" The boxes share one scale, so their sizes compare.");
    if (anyLine)
        h += QStringLiteral(" A transmission line is drawn unfolded, at its own scale.");
    h += QStringLiteral(" Red marks a port or driver that does not fit the box as drawn.</p>");

    h += "<table cellspacing='0' cellpadding='4' width='100%'>";
    for (int i = 0; i < es.size(); i += kEncCols) {
        h += "<tr>";
        for (int c = 0; c < kEncCols; ++c) {
            const int k = i + c;
            h += QStringLiteral("<td width='%1%' valign='top'>").arg(100 / kEncCols);
            if (k < es.size())
                h += QStringLiteral("<img src='enc://m%1' width='%2' height='%3'><br>%4")
                         .arg(k).arg(cell.width()).arg(cell.height()).arg(enclosureCaption(es[k]));
            h += "</td>";
        }
        h += "</tr>";
    }
    h += "</table>";
    return h;
}

template <typename Plot>
QImage renderPlot(const QList<BoxModel> &models, const PdfReportOptions &o, QSize logical,
                  const std::function<void(Plot &)> &setup = {})
{
    Theme::PrintScope paper;
    Plot p;
    p.setAttribute(Qt::WA_DontShowOnScreen);
    p.setPrintMode(true);
    p.setPower(o.appliedPower);
    p.setPerDriverMode(o.perDriverMode);
    p.setAxisRange(AxisId::Freq, PlotRangeSettings::pair(o.ranges.freqMin, o.ranges.freqMax));
    if (setup) setup(p);
    p.resize(logical);
    p.setModels(models, -1);
    p.ensurePolished();
    QImage img(logical * kPlotDpr, QImage::Format_RGB32);
    img.setDevicePixelRatio(kPlotDpr);
    img.fill(Qt::white);
    p.render(&img);
    img.setDevicePixelRatio(1.0);   // the HTML gives the display size explicitly
    return img;
}

QImage renderByKey(const QString &key, const QList<BoxModel> &models,
                   const PdfReportOptions &o, QSize sz)
{
    const PlotRangeSettings &r = o.ranges;
    if (key == "spl")
        return renderPlot<ResponsePlot>(models, o, sz, [&](ResponsePlot &p) {
            p.setCabinEnv(o.cabin);
            if (r.splMin && r.splMax) p.setYRange(*r.splMin, *r.splMax);
        });
    if (key == "gd")
        return renderPlot<GroupDelayPlot>(models, o, sz, [&](GroupDelayPlot &p) {
            if (r.gdMin && r.gdMax) p.setYRange(*r.gdMin, *r.gdMax);
        });
    if (key == "imp")
        return renderPlot<VoltagePlot>(models, o, sz, [&](VoltagePlot &p) {
            p.setTraces(VoltagePlot::Traces::Impedance);
            p.setAxisRange(AxisId::Y3, PlotRangeSettings::pair(r.ohmMin, r.ohmMax));
        });
    if (key == "exc")
        return renderPlot<ExcursionPlot>(models, o, sz, [&](ExcursionPlot &p) {
            if (r.excMin && r.excMax) p.setYRange(*r.excMin, *r.excMax);
        });
    if (key == "pv")
        return renderPlot<PortVelocityPlot>(models, o, sz, [&](PortVelocityPlot &p) {
            p.setAxisRange(AxisId::Y, PlotRangeSettings::pair(r.pvMin, r.pvMax));
        });
    return renderPlot<MaxSplPlot>(models, o, sz, [&](MaxSplPlot &p) {
        p.setAxisRange(AxisId::Y, PlotRangeSettings::pair(r.maxMin, r.maxMax));
    });
}

// ── Parameter tables ─────────────────────────────────────────────

/// One table row: label, optional plain-language meaning, per-model value.
struct Row {
    QString label;
    QString meaning;
    std::function<QString(const Entry &)> value;
};

/// Models as columns under colour-filled M-number headers. Rows that are
/// "–" for every model are dropped. When every column would read the same
/// (`mergeIdentical`) they collapse into one "All models" column, and when
/// few columns remain the plain-language meaning gets a column of its own.
QString paramTable(const QString &heading, const QList<Row> &rows,
                   const QList<Entry> &es, bool mergeIdentical = false)
{
    bool identical = mergeIdentical && es.size() > 1;
    if (identical)
        for (const Row &r : rows) {
            const QString first = r.value(es.first());
            for (const Entry &e : es)
                if (r.value(e) != first) { identical = false; break; }
            if (!identical) break;
        }
    const int  valueCols   = identical ? 1 : es.size();
    const bool showMeaning = valueCols <= 4;

    QString h = QStringLiteral("<h3>%1</h3>").arg(heading);
    h += "<table cellspacing='0' cellpadding='3' width='100%'>";
    h += QStringLiteral("<tr><td bgcolor='%1'%2><b>Parameter</b></td>")
             .arg(kHead, showMeaning ? " width='24%'" : " width='21%'");
    if (identical) {
        h += QStringLiteral("<td bgcolor='%1' align='right' width='14%'><b>All models</b></td>").arg(kHead);
    } else {
        for (const Entry &e : es)
            h += QStringLiteral("<td bgcolor='%1' align='right'>"
                                "<font color='#FFFFFF'><b>%2</b></font></td>")
                     .arg(e.ink.name(), e.tag);
    }
    if (showMeaning)
        h += QStringLiteral("<td bgcolor='%1' width='%2'><b>&nbsp;&nbsp;What it is</b></td>")
                 .arg(kHead, identical ? "62%" : "40%");
    h += "</tr>";

    int shown = 0;
    for (const Row &r : rows) {
        QStringList cells;
        bool anyReal = false;
        for (int i = 0; i < (identical ? 1 : es.size()); ++i) {
            const QString v = r.value(es[i]);
            if (v != naCell()) anyReal = true;
            cells << v;
        }
        if (!anyReal) continue;
        const QString bg = (shown++ % 2) ? QStringLiteral(" bgcolor='%1'").arg(kZebra) : QString();
        h += QStringLiteral("<tr><td%1>%2</td>").arg(bg, r.label);
        for (const QString &c : cells)
            h += QStringLiteral("<td%1 align='right'>%2</td>").arg(bg, c);
        if (showMeaning)
            h += QStringLiteral("<td%1><font color='%2'>&nbsp;&nbsp;%3</font></td>").arg(bg, kGrey, r.meaning);
        h += "</tr>";
    }
    h += "</table>";
    return h;
}

/// Height of an HTML fragment laid out at the page width, in device pixels.
/// Null when no output device is involved (reportHtml for tests).
using Measure = std::function<double(const QString &)>;

QString glossaryBlock()
{
    static const char *terms[][2] = {
        {"&minus;3 dB point", "The frequency where the output has fallen 3 dB below the passband "
                              "&mdash; a practical measure of how low the system plays."},
        {"Tuning (f<sub>b</sub>)", "The frequency at which a port and the air in the box resonate. "
                                   "Around it the port does most of the work and the cone barely moves."},
        {"Q<sub>tc</sub>", "Damping of a sealed system. About 0.7 is flat; higher values give a bass "
                           "hump and looser bass, lower values an earlier, gentler roll-off."},
        {"X<sub>max</sub> / X<sub>lim</sub>", "X<sub>max</sub> is the travel the driver handles cleanly; "
                           "beyond it distortion rises quickly. X<sub>lim</sub> is where parts may collide."},
        {"Port air speed", "Fast air in a port turns turbulent and becomes audible as chuffing. Larger "
                           "or flared ports keep the speed down."},
        {"Sensitivity", "Sound level at 1 m for 1 W of input in the passband. Every doubling of power "
                        "adds 3 dB."},
        {"Group delay", "The time a frequency spends in the system. Large, peaky values in the bass "
                        "are heard as slow or boomy notes."},
    };
    QString h = "<h3>Terms used</h3><table cellspacing='0' cellpadding='3' width='100%'>";
    for (const auto &t : terms)
        h += QStringLiteral("<tr><td width='120'><b>%1</b></td><td>%2</td></tr>").arg(t[0], t[1]);
    h += "</table>";
    return h;
}

QString tablesSection(const QList<Entry> &es, const PdfReportOptions &o, QSize enclosureCellSize,
                      const Measure &measure, double pageHeight)
{
    auto raw = [](std::function<QString(const BoxModel &)> f) {
        return [f](const Entry &e) { return f(e.raw); };
    };
    auto opt = [](double v, int d) { return v > 0 ? fmt(v, d) : naCell(); };

    const QString intro = "<h2>Model data</h2>" + legendTable(es)
                        + enclosuresBlock(es, enclosureCellSize);
    QString h = "<div class='pagebreak'></div>" + intro;

    // QTextDocument cannot keep a table together, so do it by hand: measure
    // each table and start a new page before one that would not fit. A table
    // taller than a page still flows across pages.
    double used = measure ? std::fmod(measure(intro), pageHeight) : 0.0;
    auto place = [&](const QString &table) {
        if (measure) {
            const double ht = measure(table);
            if (used > 0.0 && used + ht > pageHeight && ht <= pageHeight) {
                h += "<div class='pagebreak'></div>";
                used = 0.0;
            }
            used = std::fmod(used + ht, pageHeight);
        }
        h += table;
    };

    // ── Driver, as entered ───────────────────────────────────────
    const QList<Row> driver = {
        {"f<sub>s</sub> (Hz)",  "Free-air resonance of the driver",
            raw([](const BoxModel &m){ return fmt(m.fs, 1); })},
        {"Q<sub>ts</sub>",      "Total damping at resonance (lower = more damped)",
            raw([](const BoxModel &m){ return fmt(m.Qts, 3); })},
        {"Q<sub>es</sub>",      "Electrical part of the damping (motor and coil)",
            raw([](const BoxModel &m){ return fmt(m.Qes, 3); })},
        {"Q<sub>ms</sub>",      "Mechanical part of the damping (suspension)",
            raw([](const BoxModel &m){ return fmt(m.Qms, 3); })},
        {"V<sub>as</sub> (L)",  "Air volume as stiff as the driver's suspension",
            raw([](const BoxModel &m){ return fmt(m.Vas_L, 2); })},
        {"R<sub>e</sub> (&Omega;)", "Voice-coil DC resistance",
            raw([](const BoxModel &m){ return fmt(m.Re, 2); })},
        {"BL (T&middot;m)",     "Motor strength",
            raw([](const BoxModel &m){ return fmt(m.BL, 2); })},
        {"M<sub>ms</sub> (g)",  "Moving mass of cone, coil and air load",
            raw([](const BoxModel &m){ return fmt(m.mms_g, 2); })},
        {"S<sub>d</sub> (cm&sup2;)", "Effective cone area",
            raw([](const BoxModel &m){ return fmt(m.Sd_cm2, 1); })},
        {"X<sub>max</sub> (mm)", "Clean, linear one-way cone travel",
            raw([opt](const BoxModel &m){ return opt(m.xmax_mm, 2); })},
        {"X<sub>lim</sub> (mm)", "Travel at which damage becomes likely",
            raw([opt](const BoxModel &m){ return opt(m.xlim_mm, 2); })},
        {"P<sub>e</sub> (W)",   "Rated continuous power per driver",
            raw([opt](const BoxModel &m){ return opt(m.pe_W, 0); })},
    };
    place(paramTable("Driver (per driver, as entered)", driver, es, /*mergeIdentical=*/true));

    // ── How the driver is used ───────────────────────────────────
    bool anySetup = false;
    for (const Entry &e : es)
        anySetup = anySetup || e.sum.units > 1 || e.sum.isobaric
                || e.raw.addedMass_g > 0 || e.raw.hpfOrder >= 2;
    if (anySetup) {
        const QList<Row> setup = {
            {"Drivers", "How many, and how they are wired or mounted",
                [](const Entry &e){ return driversText(e); }},
            {"Added cone mass (g)", "Extra mass fixed to the cone; lowers the resonance",
                [](const Entry &e){ return e.raw.addedMass_g > 0 ? trim(e.raw.addedMass_g) : naCell(); }},
            {"Subsonic filter", "High-pass filter ahead of the amplifier",
                [](const Entry &e){ const QString t = filterText(e.raw);
                                    return t.isEmpty() ? naCell() : t; }},
        };
        place(paramTable("Set-up", setup, es));
    }

    // ── Enclosure ────────────────────────────────────────────────
    const QList<Row> enclosure = {
        {"Type", "", raw([](const BoxModel &m) -> QString {
            switch (m.encType) {               // short: ten columns leave ~8 % each
            case BoxModel::EncType::Bandpass4:        return "Bandpass 4th";
            case BoxModel::EncType::Bandpass6:        return "Bandpass 6th";
            case BoxModel::EncType::TransmissionLine: return "Line";
            default:                                  return encTypeLabel(m.encType);
            }
        })},
        // A transmission line has no box volume — its geometry rows are below.
        {"Box volume (L)", "Net internal volume (bandpass: rear chamber)",
            raw([](const BoxModel &m){ return (isLine(m.encType) || m.encType == BoxModel::EncType::IB)
                                               ? naCell() : fmt(m.volumeL, 1); })},
        {"Tuning f<sub>b</sub> (Hz)", "Resonance of the port and box air (bandpass: rear chamber)",
            raw([](const BoxModel &m){ return (m.encType == BoxModel::EncType::Vented
                                            || m.encType == BoxModel::EncType::Bandpass6)
                                               ? fmt(m.fb, 1) : naCell(); })},
        {"Q<sub>L</sub>", "Box leakage losses (7 is a typical, well-sealed box)",
            raw([](const BoxModel &m){ return (m.encType == BoxModel::EncType::Vented
                                            || m.encType == BoxModel::EncType::Bandpass6)
                                               ? fmt(m.QL, 1) : naCell(); })},
        {"Front volume (L)", "Bandpass: chamber in front of the cone",
            raw([](const BoxModel &m){ return isBandpass(m.encType) ? fmt(m.volumeFront_L, 1) : naCell(); })},
        {"Front tuning (Hz)", "Bandpass: resonance of the front chamber and its port",
            raw([](const BoxModel &m){ return isBandpass(m.encType) ? fmt(m.fbFront, 1) : naCell(); })},
        // Only what was typed in; the row vanishes when no model has any.
        {"Inside size (mm)", "Width &times; height &times; depth as entered (auto: worked out from the volume)",
            raw([](const BoxModel &m) -> QString {
                const bool box = !isLine(m.encType) && m.encType != BoxModel::EncType::IB;
                if (!box || !(m.boxWidth_mm > 0 || m.boxHeight_mm > 0 || m.boxDepth_mm > 0)) return naCell();
                auto dim = [](double v) { return v > 0 ? trim(v) : QStringLiteral("auto"); };
                return QStringLiteral("%1 &times; %2 &times; %3")
                    .arg(dim(m.boxWidth_mm), dim(m.boxHeight_mm), dim(m.boxDepth_mm));
            })},
        {"&alpha; (V<sub>as</sub> / V<sub>b</sub>)", "Sealed: how stiff the box air is next to the suspension",
            raw([](const BoxModel &m){ return m.encType == BoxModel::EncType::Sealed ? fmt(m.alpha, 2) : naCell(); })},
        {"F<sub>c</sub> (Hz)", "Sealed: resonance of the driver in the box",
            raw([](const BoxModel &m){ return m.encType == BoxModel::EncType::Sealed ? fmt(m.Fc, 1) : naCell(); })},
        {"Q<sub>tc</sub>", "Sealed: damping in the box (0.71 is maximally flat)",
            raw([](const BoxModel &m){ return m.encType == BoxModel::EncType::Sealed ? fmt(m.Qtc, 2) : naCell(); })},
        {"Port", "Number, shape and inside size (bandpass 6th: rear port)",
            raw([](const BoxModel &m) -> QString {
                if (!(m.encType == BoxModel::EncType::Vented
                   || m.encType == BoxModel::EncType::Bandpass6)) return naCell();
                return portCell(portgeo::mainPort(m));
            })},
        {"Front port", "Bandpass: number, shape and inside size",
            raw([](const BoxModel &m) -> QString {
                if (!isBandpass(m.encType)) return naCell();
                // A 4th-order box has one port, on the front chamber; the Port
                // tab keeps it in the main port fields (portgeo::mainPort).
                return portCell(m.encType == BoxModel::EncType::Bandpass4
                                    ? portgeo::mainPort(m) : portgeo::frontPort(m));
            })},
        {"Port ends", "Flared ends tolerate a higher air speed",
            raw([](const BoxModel &m) -> QString {
                if (!hasPort(m.encType)) return naCell();
                if (m.encType == BoxModel::EncType::Bandpass6 && m.portFrontFlare != m.portFlare)
                    return QStringLiteral("rear %1, front %2")
                        .arg(flareText(m.portFlare), flareText(m.portFrontFlare));
                return flareText(m.portFlare);      // vented, BP4 and BP6 rear: the main port
            })},
        {"Port 1st resonance (Hz)", "The port rings like an organ pipe from here up; keep it above the passband",
            raw([](const BoxModel &m){ return (hasPort(m.encType) && m.portF1H > 0) ? fmt(m.portF1H, 0) : naCell(); })},
        {"Port 2nd resonance (Hz)", "Second pipe resonance of the port, at twice the first",
            raw([](const BoxModel &m){ return (hasPort(m.encType) && m.portF2H > 0) ? fmt(m.portF2H, 0) : naCell(); })},
        // ── Transmission line (rows vanish unless a line model is included) ──
        {"Line length (m)", "Length of the duct behind the driver",
            raw([](const BoxModel &m){ return isLine(m.encType) ? fmt(m.lineLength_cm / 100.0, 2) : naCell(); })},
        {"Line bore", "Inside cross-section at the driver end",
            raw([](const BoxModel &m) -> QString {
                if (!isLine(m.encType)) return naCell();
                return m.lineShape == 0
                    ? QStringLiteral("&Oslash;%1 mm").arg(trim(m.lineDiameter_mm))
                    : QStringLiteral("%1 &times; %2 mm").arg(trim(m.lineWidth_mm), trim(m.lineHeight_mm));
            })},
        {"Line mouth", "Cross-section at the far end (a taper retunes the line)",
            raw([](const BoxModel &m) -> QString {
                if (!isLine(m.encType)) return naCell();
                // Same "unset = straight duct" rule the simulation uses.
                if (m.lineShape == 0 && m.lineMouthDiameter_mm > 0)
                    return QStringLiteral("&Oslash;%1 mm").arg(trim(m.lineMouthDiameter_mm));
                if (m.lineShape != 0 && m.lineMouthWidth_mm > 0 && m.lineMouthHeight_mm > 0)
                    return QStringLiteral("%1 &times; %2 mm").arg(trim(m.lineMouthWidth_mm), trim(m.lineMouthHeight_mm));
                return QStringLiteral("same as bore");
            })},
        {"Bore area (cm&sup2;)", "Cross-section area of the line",
            raw([](const BoxModel &m){ return isLine(m.encType) ? fmt(pp::lineArea_m2(m) * 1e4, 0) : naCell(); })},
        {"Wall area (m&sup2;)", "Inside surface of the duct (lining to cut)",
            raw([](const BoxModel &m){ return isLine(m.encType) ? fmt(pp::lineWallArea_m2(m), 2) : naCell(); })},
        // ── Stuffing, every type (a box shows it only when it has some) ──
        {"Stuffing (kg/m&sup3;)", "Damping wool: makes a box act larger and damps it; smooths a line's ripples",
            raw([](const BoxModel &m) -> QString {
                auto amount = [](double d) { return d > 0 ? trim(d) : QStringLiteral("none"); };
                if (isLine(m.encType)) return amount(m.lineStuffing_kgm3);
                if (isBandpass(m.encType) && (m.stuffing_kgm3 > 0 || m.stuffingFront_kgm3 > 0))
                    return QStringLiteral("rear %1, front %2")
                        .arg(amount(m.stuffing_kgm3), amount(m.stuffingFront_kgm3));
                const bool box = m.encType == BoxModel::EncType::Sealed
                              || m.encType == BoxModel::EncType::Vented;
                return box && m.stuffing_kgm3 > 0 ? trim(m.stuffing_kgm3) : naCell();
            })},
        {"Stuffing weight (g)", "Wool to buy: its density times the air volume it fills",
            raw([](const BoxModel &m) -> QString {
                double g = 0.0;
                if (isLine(m.encType))
                    g = stuffing::mass_g(pp::lineVolume_m3(m) * 1e3, m.lineStuffing_kgm3);
                else if (m.encType != BoxModel::EncType::IB)
                    g = stuffing::mass_g(m.volumeL, m.stuffing_kgm3)
                      + (isBandpass(m.encType)
                             ? stuffing::mass_g(m.volumeFront_L, m.stuffingFront_kgm3) : 0.0);
                return g > 0 ? fmt(g, 0) : naCell();
            })},
        {"Acts like (L)", "Size a stuffed box behaves like (estimate)",
            raw([](const BoxModel &m) -> QString {
                if (isBandpass(m.encType) && (m.stuffing_kgm3 > 0 || m.stuffingFront_kgm3 > 0))
                    return QStringLiteral("rear %1, front %2")
                        .arg(fmt(pp::apparentVolume_L(m.volumeL, m.stuffing_kgm3), 1),
                             fmt(pp::apparentVolume_L(m.volumeFront_L, m.stuffingFront_kgm3), 1));
                const bool box = m.encType == BoxModel::EncType::Sealed
                              || m.encType == BoxModel::EncType::Vented;
                return box && m.stuffing_kgm3 > 0
                    ? fmt(pp::apparentVolume_L(m.volumeL, m.stuffing_kgm3), 1) : naCell();
            })},
        {"Far end", "Open, closed, or closed by a second driver",
            raw([](const BoxModel &m) -> QString {
                if (!isLine(m.encType)) return naCell();
                if (m.lineDualDriver)
                    return m.lineDualFlip ? QStringLiteral("driver 2 (reversed)") : QStringLiteral("driver 2");
                return m.lineClosedEnd ? QStringLiteral("closed") : QStringLiteral("open");
            })},
        {"Driver position (%)", "Distance of the driver from the closed end, % of length",
            raw([](const BoxModel &m) -> QString {
                if (!isLine(m.encType)) return naCell();
                return m.lineDriverOffset_pct > 0 ? trim(m.lineDriverOffset_pct) : QStringLiteral("at the end");
            })},
        {"Driver 2 position (%)", "Second driver, from its own end, % of length",
            raw([](const BoxModel &m) -> QString {
                if (!isLine(m.encType) || !m.lineDualDriver) return naCell();
                return m.lineDriver2Offset_pct > 0 ? trim(m.lineDriver2Offset_pct) : QStringLiteral("at the end");
            })},
        {"Quarter-wave (Hz)", "First resonance of the open line &mdash; its tuning. "
                              "Damped: absorbed by the stuffing",
            raw([](const BoxModel &m) -> QString {
                if (!isLine(m.encType)) return naCell();
                if (m.Fc > 0) return fmt(m.Fc, 1);
                return pp::lineResonanceDamped(m)
                    ? QStringLiteral("damped<br>(%1 empty)").arg(fmt(pp::lineEmptyQuarterWave(m), 1)) : naCell();
            })},
    };
    place(paramTable("Enclosure", enclosure, es));

    // ── Results ──────────────────────────────────────────────────
    const QString pw = powerSentence(o);
    const QList<Row> results = {
        {"&minus;3 dB point (Hz)", "Where the bass has dropped 3 dB (bandpass: both edges)",
            [](const Entry &e) -> QString {
                const BoxModel &m = e.raw;
                if (isBandpass(m.encType))
                    return (m.f3Low > 0 && m.f3High > 0)
                        ? QStringLiteral("%1&ndash;%2").arg(fmt(m.f3Low, 1), fmt(m.f3High, 1)) : naCell();
                return m.f3 > 0 ? fmt(m.f3, 1) : naCell();
            }},
        {"Efficiency &eta;<sub>0</sub> (%)", "Share of the electrical power that becomes sound",
            [](const Entry &e){ return e.raw.eta > 0 ? fmt(e.raw.eta * 100.0, 2) : naCell(); }},
        {"Sensitivity (dB, 1 W / 1 m)", "Passband level for one watt (bandpass: at the peak)",
            [](const Entry &e) -> QString {
                const double db = isBandpass(e.raw.encType) ? e.raw.peakSpl : e.raw.spl;
                return db > 0 ? fmt(db, 1) : naCell();
            }},
        {"Power in the model (W)", QStringLiteral("Total for all drivers, with %1").arg(pw),
            [](const Entry &e){ return trim(e.sum.totalPowerW); }},
        {"Passband level (dB)", "Sensitivity raised to that power",
            [](const Entry &e){ return std::isfinite(e.sum.passbandDb) ? fmt(e.sum.passbandDb, 1) : naCell(); }},
        {"Peak cone travel (mm)", QStringLiteral("Largest travel from %1 Hz up, and where").arg(trim(report::kBandLo)),
            [](const Entry &e){ return e.sum.travel.value > 0
                    ? QStringLiteral("%1 @ %2 Hz").arg(fmt(e.sum.travel.value, 1), fmt(e.sum.travel.freq, 0))
                    : naCell(); }},
        {"Peak port air speed (m/s)", "Highest speed in the port, and where",
            [](const Entry &e) -> QString {
                QStringList parts;
                for (const auto &p : e.sum.ports) {
                    QString t = QStringLiteral("%1 @ %2 Hz").arg(fmt(p.speed.value, 1), fmt(p.speed.freq, 0));
                    if (e.sum.ports.size() > 1) t = p.label.section(' ', 0, 0).toLower() + " " + t;
                    parts << t;
                }
                return parts.isEmpty() ? naCell() : parts.join("<br>");
            }},
        {"Minimum impedance (&Omega;)", "Lowest load one amplifier sees (about the coil resistance as wired)",
            [](const Entry &e){ return e.sum.zMin.value > 0 ? fmt(e.sum.zMin.value, 1) : naCell(); }},
        {"Amplifier voltage (V RMS)", "Needed to put the applied power into that load",
            [](const Entry &e){ return e.sum.ampVolts() > 0 ? fmt(e.sum.ampVolts(), 1) : naCell(); }},
        {"Amplifier current (A RMS)", "Drawn at that load",
            [](const Entry &e){ return e.sum.ampAmps() > 0 ? fmt(e.sum.ampAmps(), 1) : naCell(); }},
        {"Rated power, all drivers (W)", "Continuous power the voice coils are rated for",
            [](const Entry &e){ return e.sum.ratedPowerW > 0 ? trim(e.sum.ratedPowerW) : naCell(); }},
    };
    place(paramTable("Results", results, es));
    place(glossaryBlock());          // kept whole too: no page with its last two lines
    return h;
}

// ── The whole document ───────────────────────────────────────────

QString htmlHead()
{
    return QStringLiteral(
        "<html><head><style>"
        "body { font-family: 'Segoe UI', 'Helvetica Neue', Arial, sans-serif;"
        "       font-size: 9pt; color: #111111; }"
        "h1 { font-size: 20pt; margin-top: 0; margin-bottom: 2pt; }"
        "h2 { font-size: 13pt; margin-top: 10pt; margin-bottom: 2pt; }"
        "h3 { font-size: 10.5pt; margin-top: 11pt; margin-bottom: 4pt; }"
        "p  { margin-top: 2pt; margin-bottom: 5pt; }"
        "td { font-size: 8pt; }"
        ".meta { color: #555555; margin-bottom: 8pt; }"
        ".cap  { font-size: 8.5pt; color: #333333; margin-bottom: 4pt; }"
        ".note { font-size: 8pt; color: #555555; }"
        ".pagebreak { page-break-before: always; }"
        "</style></head><body>");
}

QString plotHeading(const PlotSpec &ps)
{ return QStringLiteral("<h2>%1</h2><p class='cap'>%2</p>").arg(ps.title, ps.caption); }

QString buildHtml(const QList<Entry> &es, const PdfReportOptions &opts,
                  int plotCssWidth, int plotCssHeight,
                  const Measure &measure = {}, double pageHeight = 0.0)
{
    const QString today = QDateTime::currentDateTime().toString("yyyy-MM-dd");
    const QString title = opts.projectName.isEmpty()
                          ? QStringLiteral("TSBoss Report") : opts.projectName;

    QString html = htmlHead();

    // ── Page 1: what was compared and what it means ──────────────
    html += QStringLiteral("<h1>%1</h1>").arg(esc(title));
    html += QStringLiteral("<p class='meta'>Loudspeaker enclosure comparison &middot; %1 model%2 "
                           "&middot; exported %3 by TSBoss</p>")
                .arg(es.size()).arg(es.size() == 1 ? "" : "s").arg(today);
    html += conditionsBlock(es, opts);

    html += "<h3>At a glance</h3>";
    html += glanceTable(es);
    html += QStringLiteral(
        "<p class='note'>Each model keeps its colour and number (M1, M2, &hellip;) in every plot "
        "and table. <b>&minus;3&nbsp;dB</b>: how low it plays. <b>Level</b>: passband level at "
        "1 m with the applied power. <b>Cone travel</b> and <b>port speed</b>: the highest "
        "value from %1 Hz up, then its limit. <b>Load</b>: the lowest impedance one amplifier "
        "sees. <b>Limits</b>: OK, or what is exceeded at this power (in red).</p>")
            .arg(trim(report::kBandLo));
    html += findingsBlock(es, opts);
    html += QStringLiteral(
        "<p class='note'>All figures are simulations from the driver parameters listed under "
        "&ldquo;Model data&rdquo;. A real room or vehicle adds gain at low frequencies, and a "
        "real driver departs from the model as it approaches its limits.</p>");

    // ── Plots: two per page, colour key on every page ────────────
    const QList<PlotSpec> plots = plotSpecs(es, opts);
    for (int i = 0; i < plots.size(); ++i) {
        if (i % 2 == 0) {
            html += "<div class='pagebreak'></div>";
            html += legendTable(es);
        }
        html += plotHeading(plots[i]);
        html += QStringLiteral("<img src='plot://%1' width='%2' height='%3'>")
                    .arg(plots[i].key).arg(plotCssWidth).arg(plotCssHeight);
    }

    // ── Numbers and glossary ─────────────────────────────────────
    html += tablesSection(es, opts, enclosureCell(plotCssWidth), measure, pageHeight);

    html += QStringLiteral("</body></html>");
    return html;
}

/// Build a filtered model list containing only the chosen indices.
QList<BoxModel> filterModels(const QList<BoxModel>& models,
                             const QList<int>& chosen)
{
    QList<BoxModel> out;
    out.reserve(chosen.size());
    for (int idx : chosen)
        if (idx >= 0 && idx < models.size())
            out.append(models[idx]);
    return out;
}

/// Show a modal dialog that lets the user pick which models to include.
/// `defaultIndices` pre-selects rows when "Selected models" is chosen.
/// Returns the chosen indices on accept, or an empty list on cancel
/// (or on accept with zero rows checked under "Selected models").
QList<int> runScopeDialog(QWidget* parent,
                          const QList<BoxModel>& models,
                          const QList<int>& defaultIndices)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Export PDF Report");

    auto* root = new QVBoxLayout(&dlg);
    root->addWidget(new QLabel("Which models should be included in the report?"));

    auto* rbAll = new QRadioButton("All models");
    auto* rbSel = new QRadioButton("Selected models");
    rbAll->setChecked(true);
    root->addWidget(rbAll);
    root->addWidget(rbSel);

    auto* list = new QListWidget;
    list->setSelectionMode(QAbstractItemView::NoSelection);
    for (int i = 0; i < models.size(); ++i) {
        auto* it = new QListWidgetItem(models[i].name.isEmpty()
                                       ? QString("Model %1").arg(i + 1)
                                       : models[i].name);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(defaultIndices.contains(i)
                          ? Qt::Checked : Qt::Unchecked);
        list->addItem(it);
    }
    list->setEnabled(false);
    root->addWidget(list);

    QObject::connect(rbSel, &QRadioButton::toggled,
                     list,  &QListWidget::setEnabled);

    auto* btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    root->addWidget(btns);

    if (dlg.exec() != QDialog::Accepted)
        return {};

    QList<int> out;
    if (rbAll->isChecked()) {
        for (int i = 0; i < models.size(); ++i) out.append(i);
    } else {
        for (int i = 0; i < models.size(); ++i)
            if (list->item(i)->checkState() == Qt::Checked) out.append(i);
    }
    return out;
}

} // namespace

QString PdfReport::reportHtml(const QList<BoxModel>& models,
                              const PdfReportOptions& opts,
                              int plotCssWidth)
{
    return buildHtml(buildEntries(models, opts), opts, plotCssWidth,
                     int(std::lround(plotCssWidth * kPlotAspect)));
}

int PdfReport::paintReport(QPaintDevice* device,
                           const std::function<void()>& newPage,
                           const QList<BoxModel>& models,
                           const PdfReportOptions& opts)
{
    if (!device || models.isEmpty()) return 0;
    QPainter p(device);
    if (!p.isActive()) return 0;      // e.g. the PDF file could not be opened

    const double dpiX = device->logicalDpiX();
    const double dpiY = device->logicalDpiY();
    auto mm = [dpiY](double v) { return v * dpiY / 25.4; };

    // Whole device pixels: with a fractional page height the first row of the
    // next page straddles the boundary and leaves marks above the footer.
    const double footerH = std::ceil(mm(7.0));
    const QSizeF page(device->width(), std::floor(device->height() - footerH));

    const QList<Entry> es = buildEntries(models, opts);
    QList<BoxModel> plotModels;
    plotModels.reserve(es.size());
    for (const Entry &e : es) plotModels.append(e.eff);
    const QList<PlotSpec> plots = plotSpecs(es, opts);

    // Fragments are measured with the same engine, width and device as the
    // real document, so tables and plots can be fitted to pages exactly.
    const Measure measure = [&](const QString &fragment) {
        QTextDocument t;
        t.setDocumentMargin(0);
        t.documentLayout()->setPaintDevice(device);
        t.setHtml(htmlHead() + fragment + "</body></html>");
        t.setTextWidth(page.width());
        return t.size().height();
    };

    // QTextDocument sizes images in CSS pixels (1/96 inch) scaled to the
    // device, so a plot rendered this many logical pixels wide fills the text
    // column at natural size. The height is whatever a page leaves once the
    // colour key and two headings with captions are placed — the key grows
    // with the model count and the captions vary, so the plots give way.
    const double cssPerDev = 96.0 / dpiX;
    const int    cssW      = int(std::floor(page.width() * cssPerDev));
    double availDev = page.height();
    const double keyH = measure(legendTable(es));
    for (int i = 0; i < plots.size(); i += 2) {
        double text = keyH + measure(plotHeading(plots[i]));
        if (i + 1 < plots.size()) text += measure(plotHeading(plots[i + 1]));
        availDev = std::min(availDev, (page.height() - text - mm(6.0)) / 2.0);
    }
    const int cssH = int(std::clamp(availDev * cssPerDev, cssW * 0.40, cssW * 0.60));
    const QSize plotSize(cssW, cssH);

    QTextDocument doc;
    doc.setDocumentMargin(0);
    for (const PlotSpec &ps : plots)
        doc.addResource(QTextDocument::ImageResource, QUrl("plot://" + ps.key),
                        renderByKey(ps.key, plotModels, opts, plotSize));
    const QSize  encCell  = enclosureCell(plotSize.width());
    const double encScale = sharedEnclosureScale(es, encCell);
    for (int i = 0; i < es.size(); ++i)
        doc.addResource(QTextDocument::ImageResource, QUrl(QStringLiteral("enc://m%1").arg(i)),
                        renderEnclosure(es[i], encCell, encScale));
    doc.documentLayout()->setPaintDevice(device);     // true point sizes
    doc.setHtml(buildHtml(es, opts, plotSize.width(), plotSize.height(),
                          measure, page.height()));
    doc.setPageSize(page);
    const int pages = doc.pageCount();

    const QString left = QStringLiteral("%1  ·  TSBoss enclosure report  ·  %2")
        .arg(opts.projectName.isEmpty() ? QStringLiteral("TSBoss Report") : opts.projectName,
             QDateTime::currentDateTime().toString("yyyy-MM-dd"));
    QFont footFont = doc.defaultFont();
    footFont.setFamilies({ "Segoe UI", "Helvetica Neue", "Arial" });
    footFont.setPointSizeF(7.5);

    for (int i = 0; i < pages; ++i) {
        if (i > 0 && newPage) newPage();
        p.save();
        // Hard clip one pixel short of the boundary: anti-aliased edges of the
        // next page's first row would otherwise leave marks above the footer.
        p.setClipRect(QRectF(0, 0, page.width(), page.height() - 1.0));
        p.translate(0, -i * page.height());
        doc.drawContents(&p, QRectF(0, i * page.height(), page.width(), page.height()));
        p.restore();

        const double ruleY = page.height() + mm(2.2);
        p.setPen(QPen(QColor(kRule), std::max(1.0, mm(0.15))));
        p.drawLine(QPointF(0, ruleY), QPointF(page.width(), ruleY));
        p.setFont(footFont);
        p.setPen(QColor(kGrey));
        const QRectF fr(0, ruleY + mm(0.8), page.width(), footerH - mm(3.0));
        p.drawText(fr, Qt::AlignLeft  | Qt::AlignVCenter, left);
        p.drawText(fr, Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("Page %1 of %2").arg(i + 1).arg(pages));
    }
    return pages;
}

bool PdfReport::writeReport(const QString& path,
                            const QList<BoxModel>& models,
                            const PdfReportOptions& opts)
{
    if (models.isEmpty()) return false;
    QPdfWriter writer(path);
    writer.setPageSize(QPageSize(QPageSize::A4));
    writer.setPageMargins(QMarginsF(18, 16, 18, 12), QPageLayout::Millimeter);
    writer.setResolution(300);
    writer.setCreator("TSBoss");
    writer.setTitle(opts.projectName.isEmpty() ? QStringLiteral("TSBoss Report")
                                               : opts.projectName);
    return paintReport(&writer, [&writer] { writer.newPage(); }, models, opts) > 0;
}

bool PdfReport::exportToFile(QWidget* parent,
                             const QList<BoxModel>& models,
                             const PdfReportOptions& opts,
                             DriverDatabase* db)
{
    Q_UNUSED(db);
    if (models.isEmpty()) {
        QMessageBox::information(parent, "PDF Export",
            "Add at least one model before exporting.");
        return false;
    }

    const QList<int> chosen = runScopeDialog(parent, models, opts.selectedIndices);
    if (chosen.isEmpty()) return false;  // cancel OR zero checked

    const auto filtered = filterModels(models, chosen);

    if (filtered.size() > 10) {
        QMessageBox::information(parent, "PDF Export",
            QStringLiteral("This report compares up to 10 models. "
                           "You selected %1 — please choose 10 or fewer.")
                .arg(filtered.size()));
        return false;
    }

    const QString defaultName = (opts.projectName.isEmpty()
                                 ? QStringLiteral("enclosure")
                                 : opts.projectName) + ".pdf";
    const QString path = QFileDialog::getSaveFileName(
        parent, "Export PDF", QDir::homePath() + "/" + defaultName,
        "PDF Document (*.pdf)");
    if (path.isEmpty()) return false;

    if (!writeReport(path, filtered, opts)) {
        QMessageBox::warning(parent, "PDF Export",
            "Could not write " + QFileInfo(path).fileName()
            + ".\nIs the file open in another program?");
        return false;
    }

    QMessageBox::information(parent, "PDF Export",
        "Report exported to " + QFileInfo(path).fileName());
    return true;
}
