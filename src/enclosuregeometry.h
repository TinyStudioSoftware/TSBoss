#pragma once
#include "boxmodel.h"
#include "linephysics.h"
#include "portgeometry.h"
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <limits>

// ─────────────────────────────────────────────────────────────────
//  enclosuregeometry – what the enclosure diagram draws, in metres.
//
//  The acoustics only need an enclosure's VOLUME, so its shape is
//  optional. Whatever of the inside width / height / depth the user
//  entered (BoxModel::box*_mm) is used as it is; what was left out is
//  worked out from the volume, and with nothing entered the box gets
//  assumed proportions (kPropW : kPropH : kPropD) — widened and
//  heightened where its baffle would otherwise be too small for the
//  driver and the port, the way a builder would. An entered dimension
//  is never altered: where it leaves too little room, the layout says
//  so instead.
//
//  Everything else is to scale against that box: the driver (from Sd),
//  the port (bore and computed length), the chamber split of a
//  bandpass, a transmission line's length, taper and driver position.
//  The fit findings hold for the box as drawn — indicative while its
//  shape is assumed, definite for the dimensions that were entered.
//  (The driver's frame and depth are always estimates from Sd.)
//
//  Pure and UI-free; the painter (diagrams/enclosurediagram) only
//  renders a Layout. Covered by tests/enclosuregeometry_tests.cpp.
// ─────────────────────────────────────────────────────────────────

namespace encgeo {

/// Assumed internal proportions, width : height : depth.
inline constexpr double kPropW = 1.0, kPropH = 1.6, kPropD = 1.3;
/// Assumed panel thickness — drawing only, not part of any calculation.
inline constexpr double kPanel_m = 0.018;
/// Space kept around a driver frame and between parts on a baffle.
inline constexpr double kMargin_m = 0.020;

/// Inside dimensions the user entered [m]; 0 = left to TSBoss.
struct BoxGiven { double w = 0.0, h = 0.0, d = 0.0; };

inline BoxGiven boxGiven(const BoxModel &m)
{
    return { std::max(0.0, m.boxWidth_mm)  / 1000.0,
             std::max(0.0, m.boxHeight_mm) / 1000.0,
             std::max(0.0, m.boxDepth_mm)  / 1000.0 };
}

/// Internal size [m]. `fitted`: the usual proportions were too small for
/// what the baffle carries, so the free dimensions were reshaped to take it.
/// `*Given`: that dimension is the user's own and was used unchanged.
struct BoxDims {
    double w = 0.0, h = 0.0, d = 0.0;
    bool   fitted = false;
    bool   wGiven = false, hGiven = false, dGiven = false;
    int    given() const { return int(wGiven) + int(hGiven) + int(dGiven); }
};

inline BoxDims boxFromVolume(double volume_m3)
{
    if (!(volume_m3 > 0.0)) return {};
    const double u = std::cbrt(volume_m3 / (kPropW * kPropH * kPropD));
    return { kPropW * u, kPropH * u, kPropD * u };
}

/// The box to draw for this volume, with a baffle of at least minW × minH
/// inside where that is still open.
///
/// Nothing entered: the assumed proportions stand where the baffle is big
/// enough; otherwise the width is raised to minW, height and depth share the
/// rest in their usual ratio, and the height is raised to minH if it still
/// falls short. Depth is what is left.
///
/// Dimensions entered (`given`, 0 = not entered) are used unchanged:
///   all three – the box exactly as entered, whatever volume that encloses;
///   two       – the third is what the volume leaves;
///   one       – the other two share the rest in their usual ratio, reshaped
///               toward minW × minH as far as the volume allows.
inline BoxDims boxFor(double volume_m3, double minW_m, double minH_m, const BoxGiven &given = {})
{
    const bool gw = given.w > 0.0, gh = given.h > 0.0, gd = given.d > 0.0;
    if (!gw && !gh && !gd) {
        BoxDims b = boxFromVolume(volume_m3);
        if (!(b.w > 0.0) || (b.w >= minW_m && b.h >= minH_m)) return b;
        b.fitted = true;
        b.w = std::max(b.w, minW_m);
        b.h = std::max(std::sqrt(kPropH / kPropD * volume_m3 / b.w), minH_m);
        b.d = volume_m3 / (b.w * b.h);
        return b;
    }

    BoxDims b;
    b.wGiven = gw; b.hGiven = gh; b.dGiven = gd;
    if (gw && gh && gd) { b.w = given.w; b.h = given.h; b.d = given.d; return b; }
    const double V = volume_m3;
    if (!(V > 0.0)) return {};

    if (gw && gh)      { b.w = given.w; b.h = given.h; b.d = V / (b.w * b.h); }
    else if (gw && gd) { b.w = given.w; b.d = given.d; b.h = V / (b.w * b.d); }
    else if (gh && gd) { b.h = given.h; b.d = given.d; b.w = V / (b.h * b.d); }
    else if (gw) {
        b.w = given.w;
        const double h0 = std::sqrt(kPropH / kPropD * V / b.w);
        b.h = std::max(h0, minH_m);
        b.d = V / (b.w * b.h);
        b.fitted = b.h > h0;
    } else if (gh) {
        b.h = given.h;
        const double w0 = std::sqrt(kPropW / kPropD * V / b.h);
        b.w = std::max(w0, minW_m);
        b.d = V / (b.w * b.h);
        b.fitted = b.w > w0;
    } else {
        // Depth only: the baffle's area is fixed. Width and height share it in
        // their usual ratio, traded against each other when both needs can be
        // met; when they cannot, the ratio stands and the layout reports it.
        b.d = given.d;
        const double A  = V / b.d;
        const double w0 = std::sqrt(A * kPropW / kPropH);
        const double widest = minH_m > 0.0 ? A / minH_m : std::numeric_limits<double>::infinity();
        b.w = minW_m <= widest ? std::clamp(w0, minW_m, widest) : w0;
        b.h = A / b.w;
        b.fitted = b.w != w0;
    }
    return b;
}

/// Driver outline from its cone area: effective piston diameter, the frame
/// that carries it (surround and flange add ~22 %) and a typical mounting
/// depth. Sd is the only size the record carries.
struct DriverDims { double cone_m = 0.0, frame_m = 0.0, depth_m = 0.0; };

inline DriverDims driverFromSd(double Sd_cm2)
{
    if (!(Sd_cm2 > 0.0)) return {};
    DriverDims d;
    d.cone_m  = 2.0 * std::sqrt(Sd_cm2 * 1e-4 / pp::PI);
    d.frame_m = d.cone_m * 1.22;
    d.depth_m = d.frame_m * 0.45;
    return d;
}

/// Does the part of a port that is inside a chamber fit its depth?
struct PortFit {
    enum class Status { None, Ok, Tight, TooLong };
    Status status         = Status::None;
    double clearance_m    = 0.0;    ///< inner end to the facing wall (negative: does not fit)
    double minClearance_m = 0.0;    ///< rule of thumb: one (equivalent) port diameter
};

inline PortFit portFit(double inside_m, double equivDiameter_m, double chamberDepth_m)
{
    PortFit f;
    if (!(chamberDepth_m > 0.0)) return f;
    f.minClearance_m = equivDiameter_m;
    f.clearance_m    = chamberDepth_m - std::max(inside_m, 0.0);
    if (inside_m <= 0.0)                       f.status = PortFit::Status::Ok;      // nothing inside
    else if (f.clearance_m <= 0.0)             f.status = PortFit::Status::TooLong;
    else if (f.clearance_m < f.minClearance_m) f.status = PortFit::Status::Tight;
    else                                       f.status = PortFit::Status::Ok;
    return f;
}

inline QString mm(double metres) { return QString::number(metres * 1000.0, 'f', 0); }

// How a port sits on a wall, in the side section.
/// Height it shows: a round tube's bore, a slot's height.
inline double portBore_m(const portgeo::PortSpec &s) { return s.shape == 0 ? s.width_m : s.height_m; }
/// Its own wall: the tube's, or the board a slot is built from.
inline double portWall_m(const portgeo::PortSpec &s)
{
    return s.shape == 0 ? std::max(s.wall_m, 0.002) : kPanel_m;
}
/// A slot port that shares enclosure walls uses the floor as one of them.
inline bool portOnFloor(const portgeo::PortSpec &s) { return s.shape == 1 && s.walls >= 1; }
/// Height of wall it takes up, from the floor to the top of its upper wall.
inline double portBand_m(const portgeo::PortSpec &s)
{
    if (!s.valid) return 0.0;
    return portBore_m(s) + portWall_m(s) + (portOnFloor(s) ? 0.0 : portWall_m(s) + kMargin_m);
}
/// Width of wall its openings take up, side by side.
inline double portRow_m(const portgeo::PortSpec &s)
{
    if (!s.valid) return 0.0;
    const int n = std::max(1, s.count);
    return n * s.width_m + (n + 1) * kMargin_m;
}
/// The least a wall must offer a port, with no room to spare: its bore and
/// own walls in height, its openings edge to edge in width. An entered box is
/// only said not to fit below these.
inline double portBandMin_m(const portgeo::PortSpec &s)
{
    if (!s.valid) return 0.0;
    return portBore_m(s) + portWall_m(s) + (portOnFloor(s) ? 0.0 : portWall_m(s));
}
inline double portRowMin_m(const portgeo::PortSpec &s)
{
    return s.valid ? std::max(1, s.count) * s.width_m : 0.0;
}

/// One port as drawn in the side section.
struct PortView {
    bool              present = false;
    QString           name;             ///< "Port", "Front port", "Rear port"
    portgeo::PortSpec spec;
    double            length_m  = 0.0;  ///< physical length; 0 when it cannot be built
    double            inside_m  = 0.0;  ///< part inside the chamber
    double            outside_m = 0.0;  ///< part standing outside the box
    double            bore_m    = 0.0;  ///< height it shows in the side section
    PortFit           fit;
    bool              clash     = false;   ///< takes the same part of the baffle as the driver

    /// "Ø 68 × 251 mm", "150 × 40 × 434 mm", with "2 × " in front for several.
    QString sizeText() const
    {
        QString s = spec.shape == 0
            ? QStringLiteral("Ø %1").arg(mm(spec.width_m))
            : QStringLiteral("%1 × %2").arg(mm(spec.width_m), mm(spec.height_m));
        if (length_m > 0.0) s += QStringLiteral(" × %1 mm").arg(mm(length_m));
        else                s += QStringLiteral(" mm");
        return spec.count > 1 ? QStringLiteral("%1 × %2").arg(spec.count).arg(s) : s;
    }
};

inline PortView portView(const QString &name, const portgeo::PortSpec &spec, double chamberDepth_m)
{
    PortView v;
    if (!spec.valid) return v;
    v.present = true;
    v.name    = name;
    v.spec    = spec;
    v.bore_m  = portBore_m(spec);
    const double L = portgeo::portLength(spec).physical_m;
    if (L > 0.0) {
        v.length_m = L;
        // A round tube reaches into the box by its insertion depth and stands
        // outside for the rest; a rectangular (slot) port is built inside.
        v.inside_m  = spec.shape == 0 ? std::clamp(spec.insert_m, 0.0, L) : L;
        v.outside_m = L - v.inside_m;
        v.fit = portFit(v.inside_m, portgeo::equivDiameter_m(spec), chamberDepth_m);
    }
    return v;
}

struct Layout {
    BoxModel::EncType type  = BoxModel::EncType::Sealed;
    bool   valid            = false;

    // Box types (sealed, vented, bandpass). A bandpass splits the depth
    // between its chambers in proportion to their volumes.
    BoxDims box;                         ///< internal size of the whole box
    double  volume_L        = 0.0;       ///< sealed/vented: the box; bandpass: rear chamber
    double  frontVolume_L   = 0.0;       ///< bandpass: front chamber
    double  rearDepth_m     = 0.0;
    double  frontDepth_m    = 0.0;

    DriverDims driver;
    int     drivers         = 1;         ///< units on the baffle (pairs when isobaric)
    bool    isobaric        = false;

    PortView port;                       ///< vented: the port; BP4: front port; BP6: rear port
    PortView frontPort;                  ///< BP6 only

    // Transmission line, unfolded. Heights are the equal-area diameters, so a
    // taper shows whichever way the duct is actually built.
    double  lineLength_m    = 0.0;
    double  lineThroat_m    = 0.0;
    double  lineMouth_m     = 0.0;
    double  driverPos_m     = 0.0;       ///< from the closed end
    double  driver2Pos_m    = 0.0;       ///< dual: from the far end
    bool    lineClosed      = false;
    bool    lineDual        = false;
    bool    lineFlip        = false;

    // Damping wool: in the box (bandpass: its rear chamber) or along the line.
    double  stuffing_kgm3      = 0.0;
    double  frontStuffing_kgm3 = 0.0;    ///< bandpass: front chamber

    /// Entered box too low to put the port under the driver, but wide enough
    /// for the two side by side: the port is beyond the section plane.
    bool    portBeside      = false;

    QStringList warnings;                ///< what does not fit; plain language, most important first
    QStringList facts;                   ///< neutral remarks about an entered size

    bool hasWarning() const { return !warnings.isEmpty(); }
    /// Where the drawn size comes from:
    ///   "≈ 229 × 366 × 298 mm inside (W × H × D), assumed proportions"
    ///   "300 × 400 × 250 mm inside (W × H × D), as entered"
    ///   "≈ 280 × 447 × 200 mm inside (W × H × D): depth as entered, width and height from the volume"
    QString sizeNote() const
    {
        if (!(box.w > 0.0)) return {};
        const QString dims = QStringLiteral("%1 × %2 × %3 mm inside (W × H × D)")
                                 .arg(mm(box.w), mm(box.h), mm(box.d));
        switch (box.given()) {
        case 3:
            return dims + QStringLiteral(", as entered");
        case 0:
            return QStringLiteral("≈ %1, %2").arg(dims,
                       box.fitted ? QStringLiteral("assumed shape, sized to take the driver")
                                  : QStringLiteral("assumed proportions"));
        default: {
            QStringList own, rest;
            (box.wGiven ? own : rest) << QStringLiteral("width");
            (box.hGiven ? own : rest) << QStringLiteral("height");
            (box.dGiven ? own : rest) << QStringLiteral("depth");
            return QStringLiteral("≈ %1: %2 as entered, %3 from the volume")
                .arg(dims, own.join(QStringLiteral(" and ")), rest.join(QStringLiteral(" and ")));
        }
        }
    }
};

/// Width of baffle the drivers need, side by side, and the height one needs.
inline double driverRow_m(const Layout &l)
{
    return l.driver.frame_m > 0.0 ? l.drivers * l.driver.frame_m + (l.drivers + 1) * kMargin_m : 0.0;
}
inline double driverBand_m(const Layout &l)
{
    return l.driver.frame_m > 0.0 ? l.driver.frame_m + 2.0 * kMargin_m : 0.0;
}

/// A driver deeper than the chamber behind it does not fit. (With an assumed
/// box the baffle is already as small as the driver allows, so that depth is
/// the most the volume can give.) `exact`: the depth is the user's own figure,
/// not a derived one, and is quoted without "about".
inline void addDriverDepthWarning(Layout &l, double depth_m, const QString &where, bool exact = false)
{
    if (!(l.driver.depth_m > 0.0) || !(depth_m > 0.0)) return;
    const QString about = exact ? QString() : QStringLiteral("about ");
    if (depth_m < l.driver.depth_m)
        l.warnings << QStringLiteral("The driver needs about %1 mm behind the baffle; %2 is only "
                                     "%3%4 mm deep.")
                          .arg(mm(l.driver.depth_m), where, about, mm(depth_m));
    else if (depth_m < l.driver.depth_m + kMargin_m)
        l.facts << QStringLiteral("Tight behind the driver: it takes about %1 mm of the %2 mm depth.")
                       .arg(mm(l.driver.depth_m), mm(depth_m));
}

/// Entered dimensions against the model's volume. Fewer than three entered
/// always hold the volume (the rest is derived from it). All three: a box
/// that encloses less than the model uses cannot be right; one that encloses
/// more is normal — driver, port and bracing take up room — and is only noted.
inline void addVolumeRemark(Layout &l, double net_L, bool twoChambers)
{
    if (l.box.given() != 3 || !(net_L > 0.0)) return;
    const double gross_L = l.box.w * l.box.h * l.box.d * 1000.0;
    auto L1 = [](double v) { return QString::number(v, 'f', 1); };
    const QString uses = twoChambers ? QStringLiteral("the model's two chambers use")
                                     : QStringLiteral("the model uses");
    if (gross_L < net_L * 0.995)
        l.warnings << QStringLiteral("These dimensions enclose %1 L, less than the %2 L %3.")
                          .arg(L1(gross_L), L1(net_L), uses);
    else if (gross_L > net_L * 1.005)
        l.facts << QStringLiteral("These dimensions enclose %1 L; %2 %3 L, leaving %4 L for the "
                                  "driver, port and bracing.")
                       .arg(L1(gross_L), uses, L1(net_L), L1(gross_L - net_L));
}

/// An entered box whose baffle cannot carry the driver. Never raised for an
/// assumed box, which is sized to take it. The frame is an estimate from Sd.
inline bool addDriverBaffleWarnings(Layout &l)
{
    if (l.box.given() == 0 || !(l.driver.frame_m > 0.0)) return false;
    const double row = l.drivers * l.driver.frame_m;
    if (l.box.w < row - 1e-9) {
        l.warnings << (l.drivers > 1
            ? QStringLiteral("The box is %1 mm wide inside; %2 drivers side by side take about %3 mm.")
                  .arg(mm(l.box.w)).arg(l.drivers).arg(mm(row))
            : QStringLiteral("The box is %1 mm wide inside; the driver's frame is about %2 mm.")
                  .arg(mm(l.box.w), mm(row)));
        return true;
    }
    if (l.box.h < l.driver.frame_m - 1e-9) {
        l.warnings << QStringLiteral("The box is %1 mm high inside; the driver's frame is about %2 mm.")
                          .arg(mm(l.box.h), mm(l.driver.frame_m));
        return true;
    }
    return false;
}

/// An entered box whose wall cannot take a port's openings.
inline void addPortWallWarnings(Layout &l, const PortView &p)
{
    if (l.box.given() == 0 || !p.present) return;
    const double row = portRowMin_m(p.spec), band = portBandMin_m(p.spec);
    if (l.box.w < row - 1e-9)
        l.warnings << QStringLiteral("The box is %1 mm wide inside; %2 takes %3 mm of it%4.")
                          .arg(mm(l.box.w), p.name.toLower(), mm(row),
                               p.spec.count > 1 ? QStringLiteral(" (%1 side by side)").arg(p.spec.count)
                                                : QString());
    else if (l.box.h < band - 1e-9)
        l.warnings << QStringLiteral("The box is %1 mm high inside; %2 takes %3 mm of it.")
                          .arg(mm(l.box.h), p.name.toLower(), mm(band));
}

/// `exact`: the chamber depth is the user's own figure (see addDriverDepthWarning).
inline void addPortWarnings(Layout &l, const PortView &p, double chamberDepth_m, bool exact = false)
{
    if (!p.present) return;
    if (!(p.length_m > 0.0)) {
        // The end correction alone already carries more air mass than the
        // tuning allows, so no tube length is left.
        l.warnings << QStringLiteral("%1 is too small to tune this high: no tube length is left.")
                          .arg(p.name);
        return;
    }
    if (p.fit.status == PortFit::Status::TooLong)
        l.warnings << QStringLiteral("%1 reaches %2 mm into a chamber %3%4 mm deep: "
                                     "it needs a bend or a deeper box.")
                          .arg(p.name, mm(p.inside_m),
                               exact ? QString() : QStringLiteral("about "), mm(chamberDepth_m));
    else if (p.fit.status == PortFit::Status::Tight)
        l.warnings << QStringLiteral("%1 ends %2 mm from the facing wall: leave at least %3 mm "
                                     "(one port diameter).")
                          .arg(p.name, mm(p.fit.clearance_m), mm(p.fit.minClearance_m));
    const double longest = std::max({ l.box.w, l.box.h, l.box.d });
    if (longest > 0.0 && p.length_m > 3.0 * longest)
        l.warnings << QStringLiteral("%1 is %2 mm long, %3 times the size of the box: a narrower "
                                     "port or a higher tuning shortens it.")
                          .arg(p.name, mm(p.length_m)).arg(p.length_m / longest, 0, 'f', 0);
}

inline Layout layoutFor(const BoxModel &m)
{
    using ET = BoxModel::EncType;
    Layout l;
    l.type     = m.encType;
    l.driver   = driverFromSd(m.Sd_cm2);
    l.drivers  = std::max(1, m.numDrivers);
    l.isobaric = m.mounting == BoxModel::Mounting::Isobaric;

    switch (m.encType) {
    case ET::IB:
        l.valid = l.driver.frame_m > 0.0;
        break;

    case ET::Sealed:
    case ET::Vented: {
        // The port, when there is one, sits under the driver on the baffle.
        const portgeo::PortSpec port = m.encType == ET::Vented ? portgeo::mainPort(m) : portgeo::PortSpec{};
        l.volume_L = m.volumeL;
        l.stuffing_kgm3 = m.stuffing_kgm3;
        l.box      = boxFor(m.volumeL * 1e-3, std::max(driverRow_m(l), portRow_m(port)),
                            driverBand_m(l) + portBand_m(port), boxGiven(m));
        l.valid    = l.box.w > 0.0 && l.box.h > 0.0 && l.box.d > 0.0;
        if (!l.valid) break;
        const bool exact = l.box.dGiven;
        addVolumeRemark(l, m.volumeL, false);
        const bool driverOff = addDriverBaffleWarnings(l);
        if (m.encType == ET::Vented) {
            l.port = portView(QStringLiteral("Port"), port, l.box.d);
            // An entered baffle too low to put the port under the driver may
            // still take the two side by side (the usual car-sub layout).
            if (l.box.given() > 0 && l.port.present && !driverOff) {
                const double frame = l.driver.frame_m, drvRow = l.drivers * frame;
                const double band = portBandMin_m(port), row = portRowMin_m(port);
                const bool stack  = l.box.h >= frame + band - 1e-9 && l.box.w >= row - 1e-9;
                const bool beside = l.box.h >= std::max(frame, band) - 1e-9
                                 && l.box.w >= drvRow + row - 1e-9;
                if (!stack && beside) {
                    l.portBeside = true;
                    l.facts << QStringLiteral("Too low to put the port under the driver: it goes "
                                              "beside it (drawn behind the driver here).");
                } else if (!stack) {
                    l.port.clash = true;
                    l.warnings << QStringLiteral("The baffle is %1 × %2 mm inside: the driver (about "
                                                 "%3 mm) and the port (%4 × %5 mm) fit neither above "
                                                 "nor beside each other.")
                                      .arg(mm(l.box.w), mm(l.box.h), mm(frame), mm(row), mm(band));
                }
            }
            addPortWarnings(l, l.port, l.box.d, exact);
        }
        addDriverDepthWarning(l, l.box.d, QStringLiteral("this box"), exact);
        break;
    }

    case ET::Bandpass4:
    case ET::Bandpass6: {
        l.volume_L      = m.volumeL;
        l.frontVolume_L = m.volumeFront_L;
        l.stuffing_kgm3      = m.stuffing_kgm3;
        l.frontStuffing_kgm3 = m.stuffingFront_kgm3;
        // The driver sits on the divider; the ports leave through the end walls.
        const portgeo::PortSpec main  = portgeo::mainPort(m);
        const portgeo::PortSpec front = portgeo::frontPort(m);
        const double total = m.volumeL + m.volumeFront_L;
        // Entered dimensions are the whole box; the divider goes where the
        // chamber volumes put it, so the chamber depths are always derived.
        l.box   = boxFor(total * 1e-3,
                         std::max({ driverRow_m(l), portRow_m(main), portRow_m(front) }),
                         std::max({ driverBand_m(l), portBand_m(main) + kMargin_m,
                                    portBand_m(front) + kMargin_m }),
                         boxGiven(m));
        l.valid = l.box.w > 0.0 && l.box.h > 0.0 && l.box.d > 0.0
               && m.volumeL > 0.0 && m.volumeFront_L > 0.0;
        if (l.valid) {
            l.rearDepth_m  = l.box.d * m.volumeL / total;
            l.frontDepth_m = l.box.d - l.rearDepth_m;
            addVolumeRemark(l, total, true);
            addDriverBaffleWarnings(l);
        }
        if (m.encType == ET::Bandpass4) {
            l.port = portView(QStringLiteral("Port"), main, l.frontDepth_m);
            if (l.valid) addPortWallWarnings(l, l.port);
            addPortWarnings(l, l.port, l.frontDepth_m);
        } else {
            l.port      = portView(QStringLiteral("Rear port"),  main,  l.rearDepth_m);
            l.frontPort = portView(QStringLiteral("Front port"), front, l.frontDepth_m);
            if (l.valid) { addPortWallWarnings(l, l.frontPort); addPortWallWarnings(l, l.port); }
            addPortWarnings(l, l.frontPort, l.frontDepth_m);
            addPortWarnings(l, l.port,      l.rearDepth_m);
        }
        // Its motor stands in the rear chamber.
        if (l.valid) addDriverDepthWarning(l, l.rearDepth_m, QStringLiteral("the rear chamber"));
        break;
    }

    case ET::TransmissionLine:
        l.lineLength_m  = m.lineLength_cm / 100.0;
        l.lineThroat_m  = pp::lineThroatDiameter_m(m);
        l.lineMouth_m   = pp::lineMouthDiameter_m(m);
        l.lineClosed    = m.lineClosedEnd != 0;
        l.lineDual      = m.lineDualDriver != 0;
        l.lineFlip      = m.lineDualFlip != 0;
        l.stuffing_kgm3 = m.lineStuffing_kgm3;
        l.driverPos_m   = l.lineLength_m * std::clamp(m.lineDriverOffset_pct,  0.0, 45.0) / 100.0;
        l.driver2Pos_m  = l.lineLength_m * std::clamp(m.lineDriver2Offset_pct, 0.0, 45.0) / 100.0;
        l.valid = l.lineLength_m > 0.0 && l.lineThroat_m > 0.0;
        break;
    }
    return l;
}

} // namespace encgeo
