#include "diagrams/enclosurediagram.h"
#include "enclosuregeometry.h"
#include "theme.h"
#include <QPainterPath>
#include <QTransform>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using encgeo::Layout;
using encgeo::PortFit;
using encgeo::PortView;
using Align  = DiagramPainter::Align;
using Side   = DiagramPainter::Side;
using Detail = EnclosureDrawOptions::Detail;

constexpr double kT = encgeo::kPanel_m;      // panel thickness, metres

/// Metres -> pixels. The origin is the outer top-left corner of the box
/// (or the closed end of a line, on its axis).
struct View {
    double s = 1.0, ox = 0.0, oy = 0.0;
    double X(double m) const { return ox + m * s; }
    double Y(double m) const { return oy + m * s; }
    QPainterPath rect(double x0, double y0, double x1, double y1) const
    {
        QPainterPath p;
        p.addRect(QRectF(QPointF(X(std::min(x0, x1)), Y(std::min(y0, y1))),
                         QPointF(X(std::max(x0, x1)), Y(std::max(y0, y1)))));
        return p;
    }
};

using Holes = QVector<std::pair<double, double>>;

/// A wall panel running from y0 to y1 (or x0 to x1 when `alongX`), cut through
/// wherever something passes it. Each remaining piece is drawn as cut material.
void wall(DiagramPainter &d, const View &v, double x0, double x1, double y0, double y1,
          Holes holes = {}, bool alongX = false)
{
    std::sort(holes.begin(), holes.end());
    double from = alongX ? x0 : y0;
    const double end = alongX ? x1 : y1;
    auto piece = [&](double a, double b) {
        if (b - a <= 1e-9) return;
        d.solid(alongX ? v.rect(a, y0, b, y1) : v.rect(x0, a, x1, b));
    };
    for (const auto &h : holes) {
        const double lo = std::clamp(h.first, from, end), hi = std::clamp(h.second, from, end);
        piece(from, lo);
        from = std::max(from, hi);
    }
    piece(from, end);
}

struct DriverPx { double frame = 0.0, cone = 0.0, depth = 0.0; };

/// Driver in section, in its own frame: x = 0 is the face it is mounted on and
/// +x points into the enclosure. `wallPx` is the panel it passes through.
void driverSymbol(DiagramPainter &d, const QTransform &place, const DriverPx &g, double wallPx,
                  const QColor &accent)
{
    if (g.frame <= 1.0) return;
    QPainter &p = d.p();
    p.save();
    p.setTransform(place, true);

    const double F = g.frame, C = g.cone, P = g.depth;
    const double flange = std::max(2.0, 0.03 * F);
    const double vc     = 0.22 * F;                 // voice-coil former
    const double mag    = 0.50 * F;
    const double apex   = 0.55 * P;
    const double magX   = 0.62 * P;

    QPainterPath cone;                              // cone body, mouth on the mounting face
    cone.moveTo(0, -C / 2.0);
    cone.lineTo(apex, -vc / 2.0);
    cone.lineTo(apex,  vc / 2.0);
    cone.lineTo(0,  C / 2.0);
    cone.closeSubpath();
    QColor tint = accent.isValid() ? accent : d.muted();
    tint.setAlphaF(accent.isValid() ? 0.45 : 0.18);
    d.fill(cone, tint);
    d.outline(cone, d.ink());

    QPainterPath cap;                               // dust cap, bulging to the front
    cap.moveTo(apex, -vc / 2.0);
    cap.quadTo(apex - vc * 0.9, 0.0, apex, vc / 2.0);
    d.outline(cap, d.ink(), 1.0);

    QPainterPath basket;                            // frame legs, from the panel to the motor
    basket.moveTo(wallPx, -0.44 * F); basket.lineTo(magX, -mag / 2.0);
    basket.moveTo(wallPx,  0.44 * F); basket.lineTo(magX,  mag / 2.0);
    d.outline(basket, d.ink(), 1.0);

    QPainterPath magnet;
    magnet.addRect(QRectF(magX, -mag / 2.0, P - magX, mag));
    QColor steel = d.ink(); steel.setAlphaF(0.28);
    d.fill(magnet, steel);
    d.outline(magnet, d.ink());

    QPainterPath rim;                               // mounting flange on the outer face
    rim.addRect(QRectF(-flange, -F / 2.0, flange, F));
    QColor rimFill = d.ink(); rimFill.setAlphaF(0.55);
    d.fill(rim, rimFill);
    d.outline(rim, d.ink(), 1.0);

    p.restore();
}

QTransform placed(double x, double y, double degrees = 0.0, bool mirror = false)
{
    QTransform t;
    t.translate(x, y);
    t.rotate(degrees);
    if (mirror) t.scale(-1.0, 1.0);
    return t;
}

/// A port tube through a wall. `outerX`/`innerX` are the wall's faces, `inward`
/// is +1 when the chamber lies toward +x, `facingX` the inner face of the wall
/// it points at. With `details`, the air path and the clearance are drawn too.
/// `hidden`: the port is beside the driver, beyond the section plane — drawn
/// as a dashed outline (the drafting convention for a hidden edge), with its
/// air arrow outside the box only and no clearance dimension over the driver.
void portTube(DiagramPainter &d, const View &v, const PortView &pv, double outerX, double innerX,
              int inward, double yc, double facingX, bool details, bool hidden = false,
              bool broken = false)
{
    const double tubeWall = encgeo::portWall_m(pv.spec);
    const bool   onFloor  = encgeo::portOnFloor(pv.spec);     // the floor is its lower wall
    if (!pv.present) return;
    const bool   bad     = pv.fit.status == PortFit::Status::Tight
                        || pv.fit.status == PortFit::Status::TooLong
                        || pv.clash || !(pv.length_m > 0.0);
    const QColor c       = bad ? d.danger() : d.ink();
    const double half    = pv.bore_m / 2.0;
    const double depth   = std::fabs(facingX - innerX);
    // A tube that does not fit is drawn running into the facing wall.
    const double inside  = pv.fit.status == PortFit::Status::TooLong
                         ? depth + kT * 0.7 : pv.inside_m;
    const double xOut    = outerX - inward * pv.outside_m;
    const double xIn     = innerX + inward * inside;

    if (pv.length_m > 0.0) {
        for (int sgn : { -1, 1 }) {                         // the two tube walls
            if (sgn > 0 && onFloor) continue;
            const double y0 = yc + sgn * half, y1 = yc + sgn * (half + tubeWall);
            const QPainterPath strip = v.rect(xOut, y0, xIn, y1);
            if (hidden && !bad) { d.outline(strip, d.muted(), 1.0, Qt::DashLine); continue; }
            if (pv.spec.shape == 1 && !bad) { d.solid(strip); continue; }   // a slot's board is a panel
            QColor body = c; body.setAlphaF(0.30);
            d.fill(strip, body);
            d.outline(strip, c, 1.0);
        }
        // Flared ends: lips curving away from the axis.
        auto lip = [&](double xEnd, int outwardDir) {
            const double r = std::max(pv.bore_m * 0.35, 0.008);
            for (int sgn : { -1, 1 }) {
                if (sgn > 0 && onFloor) continue;
                QPainterPath f;
                const double y = yc + sgn * (half + tubeWall);
                f.moveTo(v.X(xEnd - outwardDir * r), v.Y(y));
                f.quadTo(v.X(xEnd), v.Y(y), v.X(xEnd), v.Y(y + sgn * r));
                d.outline(f, c, 1.1);
            }
        };
        if (portgeo::flaredOuter(pv.spec.flare)) lip(xOut, -inward);
        if (portgeo::flaredInner(pv.spec.flare) && pv.inside_m > 0.0) lip(xIn, inward);
    }

    // Break in a shortened tube: a gap between two slanted cuts, with the true
    // length written over it.
    const double xBreak = (xOut + outerX) / 2.0;
    if (broken) {
        const double bx = v.X(xBreak), gap = 5.0, lean = 4.0;
        const double y0 = v.Y(yc - half - tubeWall) - 3.0, y1 = v.Y(yc + half + tubeWall) + 3.0;
        QPainterPath cut;
        cut.moveTo(bx - gap + lean, y0); cut.lineTo(bx + gap + lean, y0);
        cut.lineTo(bx + gap - lean, y1); cut.lineTo(bx - gap - lean, y1);
        cut.closeSubpath();
        d.fill(cut, Theme::instance().printing() ? QColor(Qt::white) : Theme::instance().sunkenBg());
        for (double dx : { -gap, gap }) {
            QPainterPath edge;
            edge.moveTo(bx + dx + lean, y0); edge.lineTo(bx + dx - lean, y1);
            d.outline(edge, c, 1.0);
        }
        if (details)
            d.text(QPointF(bx, y0 - 4.0), encgeo::mm(pv.length_m) + QStringLiteral(" mm"),
                   Align::Center, bad ? d.danger() : d.muted());
    }

    if (!details) return;
    // Air moves through it, out of the box.
    const double a0 = hidden ? outerX
                    : pv.length_m > 0.0 ? xIn : innerX + inward * 0.02;
    d.airflow(QPointF(broken ? v.X(xBreak) - inward * 9.0 : v.X(a0), v.Y(yc)),
              QPointF(v.X(xOut) - inward * 16.0, v.Y(yc)));
    if (hidden) return;
    // Room left between the tube's inner end and the wall it faces, measured
    // on the port's axis: the one place that is empty by definition.
    const double span = std::fabs(v.X(facingX) - v.X(xIn));
    if (pv.inside_m > 0.0 && pv.fit.status != PortFit::Status::TooLong && span > 14.0) {
        const QColor  dc    = bad ? d.danger() : d.muted();
        const QString label = encgeo::mm(pv.fit.clearance_m) + QStringLiteral(" mm");
        const QSizeF  ts    = d.textSize(label);
        const double  y     = v.Y(yc);
        d.measure(QPointF(v.X(xIn), y), QPointF(v.X(facingX), y), QString(), dc, Side::Above);
        // The label stands over the gap it measures. One wider than the gap is
        // pushed back over the tube's mouth, where the bore has to have room
        // for it; otherwise the note under the drawing carries the figure.
        const double face = v.X(facingX);
        const bool   wide = ts.width() + 6.0 > span;
        if (!wide)
            d.text(QPointF((v.X(xIn) + face) / 2.0, y - 5.0), label, Align::Center, dc);
        else if (half * v.s >= ts.height() + 4.0)
            d.text(QPointF(face - inward * 10.0, y - 5.0), label,
                   inward > 0 ? Align::Right : Align::Left, dc);
    }
}

/// Findings (red), what the ports are, and the assumption note, word-wrapped
/// under the drawing. With `paint` false it only measures.
double notes(DiagramPainter &d, const QRectF &box, const QStringList &warnings,
             const QStringList &facts, const QString &assumption, bool paint)
{
    double y = box.top();
    auto para = [&](const QString &t, const QColor &c) {
        if (t.isEmpty()) return;
        const double h = paint ? d.paragraph(QRectF(box.left(), y, box.width(), 400.0), t, c)
                               : d.paragraphHeight(box.width(), t);
        y += h + 2.0;
    };
    for (const QString &w : warnings) para(w, d.danger());
    for (const QString &f : facts)    para(f, d.ink());
    para(assumption, d.muted());
    return y - box.top();
}

/// The scale that fills the area, held to the caller's ceiling when one is set.
double fitScale(double fill, const EnclosureDrawOptions &opt)
{
    return opt.maxScale > 0.0 ? std::min(fill, opt.maxScale) : fill;
}

/// Where a port's length is, for the line under the drawing.
QString portFact(const PortView &pv)
{
    QString t = QStringLiteral("%1: %2").arg(pv.name, pv.sizeText());
    if (!(pv.length_m > 0.0)) return t;
    if (pv.inside_m <= 0.0005)       t += QStringLiteral(", all outside the box");
    else if (pv.outside_m <= 0.0005) t += QStringLiteral(", inside the box");
    else                             t += QStringLiteral(", %1 mm of it inside").arg(encgeo::mm(pv.inside_m));
    return t;
}

void placeholder(DiagramPainter &d, const QString &text)
{
    d.text(d.area().center(), text, Align::Center, d.muted());
}

// ── Sealed, vented and bandpass boxes ────────────────────────────

void drawBox(DiagramPainter &d, const Layout &L, const EnclosureDrawOptions &opt, double *scaleOut)
{
    using ET = BoxModel::EncType;
    const QRectF a = d.area();
    const bool bandpass = L.type == ET::Bandpass4 || L.type == ET::Bandpass6;
    const double H = L.box.h;

    // Depth axis: front baffle | front chamber | (divider | rear chamber) | back.
    const double xDiv0  = kT + L.frontDepth_m;               // bandpass only
    const double xDiv1  = xDiv0 + kT;
    const double xBack0 = bandpass ? xDiv1 + L.rearDepth_m : kT + L.box.d;
    const double outerW = xBack0 + kT;
    const double outerH = H + 2.0 * kT;

    const PortView *frontPort = !bandpass ? &L.port
                              : (L.type == ET::Bandpass4 ? &L.port : &L.frontPort);
    const PortView *rearPort  = L.type == ET::Bandpass6 ? &L.port : nullptr;
    if (frontPort && !frontPort->present) frontPort = nullptr;
    if (rearPort  && !rearPort->present)  rearPort  = nullptr;

    // A port can be many times longer than the box. Drawn in full it would
    // shrink the box to a stamp, so the part outside is cut short, with a
    // break in the tube. Everything else stays to scale.
    const double maxOut = std::max(outerW, 0.6 * outerH);
    PortView cutFront, cutRear;
    bool brokenF = false, brokenR = false;
    auto shorten = [&](const PortView *&pv, PortView &copy, bool &broken) {
        if (!pv || pv->outside_m <= 1.25 * maxOut) return;
        copy = *pv;
        copy.outside_m = maxOut;
        pv = &copy;
        broken = true;
    };
    QStringList portFacts;                              // before shortening: true figures
    if (frontPort) portFacts << portFact(*frontPort);
    if (rearPort)  portFacts << portFact(*rearPort);
    shorten(frontPort, cutFront, brokenF);
    shorten(rearPort,  cutRear,  brokenR);

    // What stands outside the box, so the scale leaves room for it.
    double leftExt = 0.012, rightExt = 0.006;
    if (frontPort) leftExt = std::max(leftExt, frontPort->outside_m + 0.012);
    if (rearPort)  rightExt = std::max(rightExt, rearPort->outside_m + 0.012);
    if (L.isobaric && !bandpass) leftExt = std::max(leftExt, L.driver.depth_m + 0.02);

    // Text under the drawing.
    QStringList facts = portFacts;
    facts << L.facts;                                   // remarks about an entered size
    // Stuffing: how much wool that is, and the size the chamber then acts like.
    // Kept short: one line under the drawing.
    auto stuffingFact = [](const QString &where, double litres, double density) {
        return QStringLiteral("%1 at %2 kg/m³: %3 g of wool, acts like %4 L.")
            .arg(where, QString::number(density, 'g', 3))
            .arg(stuffing::mass_g(litres, density), 0, 'f', 0)
            .arg(pp::apparentVolume_L(litres, density), 0, 'f', 1);
    };
    if (bandpass && L.frontStuffing_kgm3 > 0.0)
        facts << stuffingFact(QStringLiteral("Front stuffed"), L.frontVolume_L, L.frontStuffing_kgm3);
    if (L.stuffing_kgm3 > 0.0)
        facts << stuffingFact(bandpass ? QStringLiteral("Rear stuffed") : QStringLiteral("Stuffed"),
                              L.volume_L, L.stuffing_kgm3);
    const bool full    = opt.detail == Detail::Full;
    const bool details = opt.detail != Detail::Thumbnail;
    const double notesW = a.width();
    const double notesH = !full ? 0.0
        : notes(d, QRectF(a.left(), 0, notesW, 0), L.warnings, facts, L.sizeNote() + QStringLiteral("  88.8 L"), false);

    const double padL = !details ? 2.0 : (frontPort ? 22.0 : 6.0);   // air arrow overshoot
    const double padR = !details ? 2.0 : (rearPort ? 22.0 : (full ? 58.0 : 6.0));   // rear air arrow / height dimension
    const double padB = full ? 34.0 + notesH : 2.0;                  // depth dimension + notes
    const QRectF avail(a.left() + padL, a.top() + 4.0,
                       a.width() - padL - padR, a.height() - 4.0 - padB);
    if (avail.width() < 20.0 || avail.height() < 20.0) return;

    View v;
    v.s  = fitScale(std::min(avail.width() / (leftExt + outerW + rightExt), avail.height() / outerH), opt);
    if (scaleOut) { *scaleOut = v.s; return; }
    v.ox = avail.left() + (avail.width() - (leftExt + outerW + rightExt) * v.s) / 2.0 + leftExt * v.s;
    v.oy = avail.top()  + (avail.height() - outerH * v.s) / 2.0;

    // Heights on the walls: ports along the floor, the driver above them. An
    // assumed box was sized to take both (enclosuregeometry); an entered one
    // is drawn as it is, so parts that do not fit overlap — which is the point.
    // Nothing is ever scaled to make it fit.
    struct Slot { double axis = 0.0, top = 0.0, bottom = 0.0; };      // where a port passes its wall
    auto slotFor = [&](const PortView *pv) {
        Slot sl;
        if (!pv) return sl;
        const double tw = encgeo::portWall_m(pv->spec);
        const bool floor = encgeo::portOnFloor(pv->spec);
        sl.bottom = kT + H - (floor ? 0.0 : encgeo::kMargin_m);
        sl.axis   = sl.bottom - (floor ? 0.0 : tw) - pv->bore_m / 2.0;
        sl.top    = sl.axis - pv->bore_m / 2.0 - tw;
        return sl;
    };
    const Slot slF = slotFor(frontPort), slR = slotFor(rearPort);

    // The driver is centred in what is left above the ports; on a bandpass
    // divider that is only kept when it fits there, since no port passes it.
    const bool   hasDriver = L.driver.frame_m > 0.0;
    double floorTop = kT + H;
    if (frontPort) floorTop = std::min(floorTop, slF.top);
    if (rearPort)  floorTop = std::min(floorTop, slR.top);
    if (bandpass && floorTop - kT < L.driver.frame_m + 2.0 * encgeo::kMargin_m) floorTop = kT + H;
    if (L.portBeside) floorTop = kT + H;        // entered box: the port is beside the driver, not under it
    // Entered box too low for both: the port is drawn through the driver (in
    // red), but the driver itself stays inside the box.
    double yDrv = (kT + floorTop) / 2.0;
    if (hasDriver && floorTop - kT < L.driver.frame_m)
        yDrv = H >= L.driver.frame_m ? kT + L.driver.frame_m / 2.0 : kT + H / 2.0;
    const DriverPx drv { L.driver.frame_m * v.s, L.driver.cone_m * v.s, L.driver.depth_m * v.s };
    const double cut    = 0.44 * L.driver.frame_m;             // half the baffle cut-out
    const double planeX = bandpass ? xDiv0 : 0.0;              // face the driver is mounted on

    // Walls: cut material, opened where the driver and the ports pass.
    wall(d, v, 0.0, outerW, 0.0, kT, {}, true);                 // top
    wall(d, v, 0.0, outerW, kT + H, outerH, {}, true);          // bottom
    Holes front, back;
    if (!bandpass && hasDriver) front.push_back({ yDrv - cut, yDrv + cut });
    if (frontPort && !L.portBeside) front.push_back({ slF.top, slF.bottom });   // beside: not in this section
    if (rearPort)  back.push_back({ slR.top, slR.bottom });
    wall(d, v, 0.0, kT, kT, kT + H, front);
    wall(d, v, xBack0, outerW, kT, kT + H, back);
    if (bandpass)
        wall(d, v, xDiv0, xDiv1, kT, kT + H,
             hasDriver ? Holes{ { yDrv - cut, yDrv + cut } } : Holes{});

    // Stuffing: dots through the air of the chamber, but not in a port's bore.
    auto stuffedAir = [&](double x0, double x1) {
        QPainterPath air = v.rect(x0, kT, x1, kT + H);
        auto clear = [&](const PortView *pv, const Slot &sl, double wallX, int inward) {
            if (!pv || L.portBeside || pv->inside_m <= 0.0) return;
            const double xEnd = wallX + inward * pv->inside_m;
            if (std::min(wallX, xEnd) >= x1 || std::max(wallX, xEnd) <= x0) return;
            air = air.subtracted(v.rect(std::min(wallX, xEnd), sl.top, std::max(wallX, xEnd), sl.bottom));
        };
        clear(frontPort, slF, kT, +1);
        clear(rearPort,  slR, xBack0, -1);
        d.dots(air);
    };
    if (bandpass) {
        if (L.frontStuffing_kgm3 > 0.0) stuffedAir(kT, xDiv0);
        if (L.stuffing_kgm3 > 0.0)      stuffedAir(xDiv1, xBack0);
    } else if (L.stuffing_kgm3 > 0.0) {
        stuffedAir(kT, xBack0);
    }

    // Ports, then the driver on top.
    if (frontPort)
        portTube(d, v, *frontPort, 0.0, kT, +1, slF.axis, bandpass ? xDiv0 : xBack0, details,
                 L.portBeside, brokenF);
    if (rearPort)
        portTube(d, v, *rearPort, outerW, xBack0, -1, slR.axis, xDiv1, details, false, brokenR);
    if (hasDriver) {
        driverSymbol(d, placed(v.X(planeX), v.Y(yDrv)), drv, kT * v.s, opt.accent);
        if (L.isobaric)                                  // partner, face to face
            driverSymbol(d, placed(v.X(planeX) - std::max(2.0, 0.03 * drv.frame), v.Y(yDrv), 0.0, true),
                         drv, 0.0, opt.accent);
    }

    // Labels.
    const double pt = details ? 9.0 : 7.0;
    // What a label must stay clear of: the driver's real outline (its basket
    // tapers, so there is room above and below the magnet) and the ports.
    QPainterPath taken;
    if (hasDriver) {
        const double x0 = v.X(planeX), y0 = v.Y(yDrv), w0 = kT * v.s;
        const double magX = 0.62 * drv.depth, mag = 0.25 * drv.frame;
        QPolygonF body;
        body << QPointF(x0, y0 - 0.5 * drv.frame) << QPointF(x0 + w0, y0 - 0.5 * drv.frame)
             << QPointF(x0 + magX, y0 - mag) << QPointF(x0 + drv.depth, y0 - mag)
             << QPointF(x0 + drv.depth, y0 + mag) << QPointF(x0 + magX, y0 + mag)
             << QPointF(x0 + w0, y0 + 0.5 * drv.frame) << QPointF(x0, y0 + 0.5 * drv.frame);
        taken.addPolygon(body);
        taken.closeSubpath();
    }
    auto tubeArea = [&](const PortView *pv, const Slot &sl, double wallX, int inward) {
        if (pv && !L.portBeside && pv->inside_m > 0.0)
            taken.addRect(QRectF(QPointF(std::min(v.X(wallX), v.X(wallX + inward * pv->inside_m)), v.Y(sl.top)),
                                 QSizeF(pv->inside_m * v.s, (sl.bottom - sl.top) * v.s)));
    };
    tubeArea(frontPort, slF, kT, +1);
    tubeArea(rearPort,  slR, xBack0, -1);
    QStringList unplaced;                       // volumes with no room in the drawing
    auto volume = [&](double x0, double x1, double litres, const QString &sub, bool stuffed) {
        const bool whole = std::fabs(litres - std::round(litres)) < 0.05;      // 12.5 L is not "13 L"
        const QString t = QStringLiteral("%1 L").arg(litres, 0, 'f', whole && litres >= 10.0 ? 0 : 1);
        const QSizeF ts = d.textSize(t, true, pt);
        const QSizeF ss = details && !sub.isEmpty() ? d.textSize(sub) : QSizeF();
        auto tryAt = [&](double fx, bool top, bool withSub) {
            const double w = std::max(ts.width(), withSub ? ss.width() : 0.0) + 4.0;
            const double h = ts.height() + (withSub ? ss.height() : 0.0);
            const double left = v.X(x0) + 3.0, right = v.X(x1) - 3.0;
            if (w > right - left) return false;
            const double cx = left + w / 2.0 + fx * (right - left - w);
            const double y0 = top ? v.Y(kT) + 3.0 : v.Y(kT + H) - h - 4.0;
            if (taken.intersects(QRectF(cx - w / 2.0, y0, w, h))) return false;
            if (stuffed) {                      // keep the figure readable among the dots
                QPainterPath plate;
                plate.addRect(QRectF(cx - w / 2.0, y0, w, h));
                d.fill(plate, Theme::instance().printing() ? QColor(Qt::white)
                                                           : Theme::instance().sunkenBg());
            }
            d.text(QPointF(cx, y0 + ts.height() - 2.0), t, Align::Center, d.ink(), true, pt);
            if (withSub)
                d.text(QPointF(cx, y0 + h - 2.0), sub, Align::Center, d.muted());
            return true;
        };
        const bool hasSub = ss.width() > 0.0;
        for (bool withSub : { hasSub, false }) {
            for (bool top : { true, false })
                for (double fx : { bandpass ? 0.5 : 0.74, 0.88, 1.0 })
                    if (tryAt(fx, top, withSub)) return;
            if (!hasSub) break;
        }
        unplaced << (sub.isEmpty() ? t : QStringLiteral("%1 %2").arg(t, sub));
    };
    if (bandpass) {
        volume(kT, xDiv0, L.frontVolume_L, QStringLiteral("front"), L.frontStuffing_kgm3 > 0.0);
        volume(xDiv1, xBack0, L.volume_L,
               L.type == ET::Bandpass4 ? QStringLiteral("rear, sealed") : QStringLiteral("rear"),
               L.stuffing_kgm3 > 0.0);
    } else {
        volume(kT, xBack0, L.volume_L, QString(), L.stuffing_kgm3 > 0.0);   // toward the back, clear of the driver
    }
    if (L.drivers > 1 || L.isobaric) {
        QString t = L.drivers > 1 ? QStringLiteral("× %1").arg(L.drivers) : QString();
        if (L.isobaric && details)
            t += (t.isEmpty() ? QString() : QStringLiteral(" ")) + (L.drivers > 1 ? "pairs" : "isobaric pair");
        const double x = v.X(planeX) + drv.depth + 5.0;
        if (x + d.textSize(t, true, 8.0).width() < v.X(xBack0) - 2.0)
            d.text(QPointF(x, v.Y(yDrv) + 4.0), t, Align::Left, d.ink(), true, 8.0);
    }

    if (!full) return;

    // Dimensions: depth below (per chamber for a bandpass), height on the right.
    const double yDim = v.Y(outerH) + 9.0;
    auto depth = [&](double x0, double x1, double metres) {
        d.measure(QPointF(v.X(x0), yDim), QPointF(v.X(x1), yDim),
                  encgeo::mm(metres) + QStringLiteral(" mm"), d.muted(), Side::Below);
    };
    if (bandpass) { depth(kT, xDiv0, L.frontDepth_m); depth(xDiv1, xBack0, L.rearDepth_m); }
    else          depth(kT, xBack0, L.box.d);
    if (!rearPort) {                 // a rear port leaves through that side; the note has the size
        const double xDim = v.X(outerW + rightExt) + 8.0;
        d.measure(QPointF(xDim, v.Y(kT)), QPointF(xDim, v.Y(kT + H)),
                  encgeo::mm(H) + QStringLiteral(" mm"), d.muted(), Side::Right);
    }

    // A volume that found no room in the drawing is written with the size.
    const QString sizeLine = unplaced.isEmpty() ? L.sizeNote()
        : unplaced.join(QStringLiteral(", ")) + QStringLiteral("; ") + L.sizeNote();
    notes(d, QRectF(a.left(), a.bottom() - notesH, notesW, notesH),
          L.warnings, facts, sizeLine, true);
}

// ── Infinite baffle ──────────────────────────────────────────────

void drawBaffle(DiagramPainter &d, const Layout &L, const EnclosureDrawOptions &opt, double *scaleOut)
{
    const QRectF a = d.area();
    const bool full    = opt.detail == Detail::Full;
    const bool details = opt.detail != Detail::Thumbnail;
    const double noteH = full ? d.textSize(QStringLiteral("x")).height() * 2.0 + 6.0 : 0.0;
    const QRectF avail(a.left() + 4.0, a.top() + 4.0, a.width() - 8.0, a.height() - 8.0 - noteH);
    if (avail.width() < 20.0 || avail.height() < 20.0) return;

    // The driver takes about half the height; the wall runs the full height.
    View v;
    v.s  = fitScale(std::min(avail.height() * 0.55 / L.driver.frame_m,
                             avail.width() * 0.35 / L.driver.depth_m), opt);
    if (scaleOut) { *scaleOut = v.s; return; }
    const double wallH = avail.height() / v.s;
    v.ox = avail.left() + avail.width() * 0.38;
    v.oy = avail.top();
    const double yc  = wallH / 2.0;
    const double cut = 0.44 * L.driver.frame_m;
    wall(d, v, 0.0, kT, 0.0, wallH, { { yc - cut, yc + cut } });
    const DriverPx drv { L.driver.frame_m * v.s, L.driver.cone_m * v.s, L.driver.depth_m * v.s };
    driverSymbol(d, placed(v.X(0.0), v.Y(yc)), drv, kT * v.s, opt.accent);
    if (L.isobaric)
        driverSymbol(d, placed(v.X(0.0) - std::max(2.0, 0.03 * drv.frame), v.Y(yc), 0.0, true),
                     drv, 0.0, opt.accent);
    if (!details) return;

    d.text(QPointF(v.X(kT) + drv.depth + 14.0, v.Y(yc) - 4.0),
           QStringLiteral("open space"), Align::Left, d.muted());
    d.text(QPointF(v.X(kT) + drv.depth + 14.0, v.Y(yc) + 9.0),
           QStringLiteral("behind the driver"), Align::Left, d.muted());
    if (!full) return;
    QString t = QStringLiteral("Infinite baffle: the driver works in a wall, with no box behind it.");
    if (L.drivers > 1) t += QStringLiteral(" %1 drivers.").arg(L.drivers);
    d.paragraph(QRectF(a.left(), a.bottom() - noteH, a.width(), noteH), t, d.muted());
}

// ── Transmission line, unfolded ──────────────────────────────────

void drawLine(DiagramPainter &d, const Layout &L, const EnclosureDrawOptions &opt, double *scaleOut)
{
    const QRectF a = d.area();
    const double len  = L.lineLength_m;
    const double h0   = L.lineThroat_m, h1 = L.lineMouth_m > 0.0 ? L.lineMouth_m : L.lineThroat_m;
    const double hMax = std::max(h0, h1);
    auto halfAt = [&](double x) { return (h0 + (h1 - h0) * std::clamp(x / len, 0.0, 1.0)) / 2.0; };

    // Where each driver sits: on the end cap when it is at the end and the
    // duct is tall enough to carry it, otherwise through the top wall.
    struct Mount { bool onCap; double x; };
    auto mountFor = [&](double pos, double capHeight) {
        const bool atEnd = pos < L.driver.frame_m * 0.5;
        if (atEnd && L.driver.frame_m <= capHeight + 2.0 * kT) return Mount{ true, 0.0 };
        return Mount{ false, std::max(pos, L.driver.frame_m * 0.5 + kT) };
    };
    const Mount m1 = mountFor(L.driverPos_m, h0);
    const Mount m2 = L.lineDual ? mountFor(L.driver2Pos_m, h1) : Mount{ false, 0.0 };

    QStringList facts;
    facts << QStringLiteral("Unfolded, to scale. Section heights are the equal-area diameters: "
                            "%1 mm at the driver end, %2 mm at the far end.")
                 .arg(encgeo::mm(h0), encgeo::mm(h1));
    QString extra;
    if (L.stuffing_kgm3 > 0.0)
        extra += QStringLiteral("Stuffed at %1 kg/m³. ").arg(L.stuffing_kgm3, 0, 'f', L.stuffing_kgm3 < 10 ? 1 : 0);
    if (L.lineDual)
        extra += L.lineFlip ? QStringLiteral("Second driver at the far end, wired in reverse.")
                            : QStringLiteral("Second driver at the far end.");
    else if (L.lineClosed)
        extra += QStringLiteral("Far end closed.");
    if (L.isobaric) extra += QStringLiteral(" Isobaric pair: one driver shown.");
    const bool full    = opt.detail == Detail::Full;
    const bool details = opt.detail != Detail::Thumbnail;
    const double notesH = !full ? 0.0
        : notes(d, QRectF(a.left(), 0, a.width(), 0), {}, facts, extra.trimmed(), false);

    const bool   topDrv   = !m1.onCap || (L.lineDual && !m2.onCap);
    const double above    = hMax / 2.0 + kT + (topDrv ? 0.012 : 0.0);
    const double below    = std::max({ hMax / 2.0 + kT,
                                       m1.onCap || (L.lineDual && m2.onCap) ? L.driver.frame_m / 2.0 : 0.0,
                                       topDrv ? L.driver.depth_m - hMax / 2.0 - kT + 0.004 : 0.0 });
    const double leftExt  = kT + (m1.onCap ? 0.014 : 0.004);
    const double rightExt = kT + (L.lineDual && m2.onCap ? 0.014 : 0.004);

    const double padR = !details ? 2.0 : ((L.lineClosed || L.lineDual) ? 6.0 : 26.0);  // air arrow
    const double padB = full ? 44.0 + notesH : 2.0;                                    // two dimension rows + notes
    const QRectF avail(a.left() + 4.0, a.top() + 4.0, a.width() - 4.0 - padR, a.height() - 4.0 - padB);
    if (avail.width() < 30.0 || avail.height() < 16.0) return;

    View v;
    v.s  = fitScale(std::min(avail.width() / (leftExt + len + rightExt), avail.height() / (above + below)), opt);
    if (scaleOut) { *scaleOut = v.s; return; }
    v.ox = avail.left() + (avail.width() - (leftExt + len + rightExt) * v.s) / 2.0 + leftExt * v.s;
    v.oy = avail.top()  + (avail.height() - (above + below) * v.s) / 2.0 + above * v.s;

    const DriverPx drv { L.driver.frame_m * v.s, L.driver.cone_m * v.s, L.driver.depth_m * v.s };
    const double cut = 0.44 * L.driver.frame_m;

    // Air space, with stuffing where there is any.
    QPainterPath air;
    air.moveTo(v.X(0.0), v.Y(-halfAt(0.0)));
    air.lineTo(v.X(len), v.Y(-halfAt(len)));
    air.lineTo(v.X(len), v.Y( halfAt(len)));
    air.lineTo(v.X(0.0), v.Y( halfAt(0.0)));
    air.closeSubpath();
    if (L.stuffing_kgm3 > 0.0) d.dots(air);

    // Long walls follow the taper; each is a slanted board, cut where a
    // driver passes through it.
    auto board = [&](int sgn, double x0, double x1) {
        if (x1 - x0 <= 1e-9) return;
        QPainterPath b;
        b.moveTo(v.X(x0), v.Y(sgn * halfAt(x0)));
        b.lineTo(v.X(x1), v.Y(sgn * halfAt(x1)));
        b.lineTo(v.X(x1), v.Y(sgn * (halfAt(x1) + kT)));
        b.lineTo(v.X(x0), v.Y(sgn * (halfAt(x0) + kT)));
        b.closeSubpath();
        d.solid(b);
    };
    Holes top;
    if (!m1.onCap) top.push_back({ m1.x - cut, m1.x + cut });
    if (L.lineDual && !m2.onCap) top.push_back({ len - m2.x - cut, len - m2.x + cut });
    std::sort(top.begin(), top.end());
    double from = -kT;
    const double to = len + ((L.lineClosed || L.lineDual) ? kT : 0.0);
    for (const auto &h : top) { board(-1, from, std::max(from, h.first)); from = std::max(from, h.second); }
    board(-1, from, to);
    board(+1, -kT, to);

    // End caps.
    auto cap = [&](double x0, double x1, double half, bool holed) {
        wall(d, v, x0, x1, -half, half, holed ? Holes{ { -cut, cut } } : Holes{});
    };
    cap(-kT, 0.0, halfAt(0.0), m1.onCap);
    if (L.lineClosed || L.lineDual) cap(len, len + kT, halfAt(len), L.lineDual && m2.onCap);

    // Drivers.
    auto place = [&](const Mount &m, bool farEnd) {
        if (m.onCap) {
            const double x = farEnd ? len + kT : -kT;
            driverSymbol(d, placed(v.X(x), v.Y(0.0), 0.0, farEnd), drv, kT * v.s, opt.accent);
        } else {
            const double x = farEnd ? len - m.x : m.x;
            driverSymbol(d, placed(v.X(x), v.Y(-halfAt(x) - kT), 90.0), drv, kT * v.s, opt.accent);
        }
    };
    place(m1, false);
    if (L.lineDual) place(m2, true);

    if (!details) return;

    if (!L.lineClosed && !L.lineDual)                 // the rear wave leaves at the mouth
        d.airflow(QPointF(v.X(len) - 26.0, v.Y(0.0)), QPointF(v.X(len) + 20.0, v.Y(0.0)));
    if (!full) return;

    // Dimensions: driver position (when it is not at the end), then the length.
    double yDim = v.Y(below) + 9.0;
    if (!m1.onCap && L.driverPos_m > 0.0) {
        d.measure(QPointF(v.X(0.0), yDim), QPointF(v.X(m1.x), yDim),
                  QStringLiteral("%1 m").arg(L.driverPos_m, 0, 'f', 2), d.muted(), Side::Below);
        yDim += 20.0;
    }
    d.measure(QPointF(v.X(0.0), yDim), QPointF(v.X(len), yDim),
              QStringLiteral("%1 m").arg(len, 0, 'f', 2), d.muted(), Side::Below);

    notes(d, QRectF(a.left(), a.bottom() - notesH, a.width(), notesH), {}, facts, extra.trimmed(), true);
}

} // namespace

void drawEnclosure(DiagramPainter &d, const BoxModel &m, const EnclosureDrawOptions &opt)
{
    using ET = BoxModel::EncType;
    const Layout L = encgeo::layoutFor(m);
    if (!L.valid) {
        if (opt.detail != Detail::Thumbnail)
            placeholder(d, m.encType == ET::TransmissionLine
                               ? QStringLiteral("Set the line's length and bore to see it drawn.")
                               : m.encType == ET::IB
                                     ? QStringLiteral("Set the driver's Sd to see it drawn.")
                                     : QStringLiteral("Set the volume to see the enclosure drawn."));
        return;
    }
    switch (m.encType) {
    case ET::IB:               drawBaffle(d, L, opt, nullptr); break;
    case ET::TransmissionLine: drawLine(d, L, opt, nullptr);   break;
    default:                   drawBox(d, L, opt, nullptr);    break;
    }
}

double enclosureScale(DiagramPainter &d, const BoxModel &m, const EnclosureDrawOptions &opt)
{
    using ET = BoxModel::EncType;
    const Layout L = encgeo::layoutFor(m);
    double s = 0.0;
    if (!L.valid) return s;
    switch (m.encType) {
    case ET::IB:               drawBaffle(d, L, opt, &s); break;
    case ET::TransmissionLine: drawLine(d, L, opt, &s);   break;
    default:                   drawBox(d, L, opt, &s);    break;
    }
    return s;
}
