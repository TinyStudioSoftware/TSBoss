// Render tests for the to-scale enclosure diagram (diagrams/enclosurediagram):
// every enclosure type draws, each detail level adds what it says, a port that
// does not fit is marked, and several drawings can share one scale.
#include "diagrams/enclosurediagram.h"
#include "enclosuregeometry.h"
#include "theme.h"
#include <QApplication>
#include <QImage>
#include <QPainter>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <utility>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

using Detail = EnclosureDrawOptions::Detail;

static BoxModel driver()
{
    BoxModel m;
    m.fs = 41.6; m.Qms = 5.46; m.Qes = 0.37; m.Qts = 0.35;
    m.Re = 3.6;  m.mms_g = 56.2; m.BL = 11.96; m.Sd_cm2 = 208.7; m.Vas_L = 15.9;
    m.numDrivers = 1; m.color = QColor("#2563EB");
    return m;
}
static BoxModel sealed(double litres = 12.0)
{
    BoxModel m = driver(); m.encType = BoxModel::EncType::Sealed; m.volumeL = litres; return m;
}
static BoxModel vented()
{
    BoxModel m = driver();
    m.encType = BoxModel::EncType::Vented;
    m.volumeL = 25.0; m.fb = 38.0; m.QL = 7.0;
    m.portShape = 0; m.portWidth_mm = 68.0; m.numPorts = 1; m.portInsertDepth_mm = 150.0;
    return m;
}
static BoxModel bandpass(BoxModel::EncType t)
{
    BoxModel m = driver();
    m.encType = t;
    m.volumeL = 10.0; m.fb = 35.0; m.volumeFront_L = 12.0; m.fbFront = 65.0;
    m.portShape = 0; m.portWidth_mm = 75.0; m.numPorts = 1;
    m.portFrontShape = 0; m.portFrontWidth_mm = 75.0; m.numPortsFront = 1;
    return m;
}
static BoxModel line()
{
    BoxModel m = driver();
    m.encType = BoxModel::EncType::TransmissionLine;
    m.lineLength_cm = 160.0; m.lineShape = 1; m.lineWidth_mm = 180.0; m.lineHeight_mm = 100.0;
    m.lineStuffing_kgm3 = 6.0;
    return m;
}

static const QSize kSize(470, 320);

static QImage render(const BoxModel &m, Detail detail, double maxScale = 0.0, QSize size = kSize)
{
    QImage img(size, QImage::Format_RGB32);
    img.fill(Theme::instance().sunkenBg());
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    DiagramPainter d(p, QRectF(QPointF(0, 0), size).adjusted(10, 10, -10, -10));
    EnclosureDrawOptions o;
    o.accent = m.color; o.detail = detail; o.maxScale = maxScale;
    drawEnclosure(d, m, o);
    return img;
}
static double scaleOf(const BoxModel &m, double maxScale = 0.0, Detail detail = Detail::Section)
{
    QImage img(kSize, QImage::Format_RGB32);
    QPainter p(&img);
    DiagramPainter d(p, QRectF(QPointF(0, 0), kSize).adjusted(10, 10, -10, -10));
    EnclosureDrawOptions o; o.detail = detail; o.maxScale = maxScale;
    return enclosureScale(d, m, o);
}

/// Pixels that are not background.
static int ink(const QImage &img)
{
    const QRgb bg = Theme::instance().sunkenBg().rgb();
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            if (img.pixel(x, y) != bg) ++n;
    return n;
}
/// Pixels drawn in (nearly) the given colour.
static int near(const QImage &img, const QColor &c, int tol = 24)
{
    int n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const QColor q(img.pixel(x, y));
            if (std::abs(q.red() - c.red()) <= tol && std::abs(q.green() - c.green()) <= tol
                && std::abs(q.blue() - c.blue()) <= tol) ++n;
        }
    return n;
}
/// Width of the drawn content, in pixels.
static int inkWidth(const QImage &img)
{
    const QRgb bg = Theme::instance().sunkenBg().rgb();
    int lo = img.width(), hi = -1;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            if (img.pixel(x, y) != bg) { lo = std::min(lo, x); hi = std::max(hi, x); }
    return hi < lo ? 0 : hi - lo + 1;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    using ET = BoxModel::EncType;
    const QColor red = Theme::instance().statusError();

    // ── Every enclosure type draws, at every detail level ─────────
    {
        BoxModel ib = driver(); ib.encType = ET::IB;
        BoxModel dual = line(); dual.lineDualDriver = 1; dual.lineClosedEnd = 1; dual.lineDriver2Offset_pct = 12.0;
        struct Case { const char *name; BoxModel m; };
        const Case cases[] = {
            { "sealed", sealed() }, { "vented", vented() }, { "bandpass 4th", bandpass(ET::Bandpass4) },
            { "bandpass 6th", bandpass(ET::Bandpass6) }, { "infinite baffle", ib },
            { "transmission line", line() }, { "line, two drivers", dual },
        };
        bool all = true, roomMade = true, differ = true;
        for (const Case &c : cases) {
            const QImage sectImg = render(c.m, Detail::Section), fullImg = render(c.m, Detail::Full);
            const int thumb = ink(render(c.m, Detail::Thumbnail));
            const int sect  = ink(sectImg);
            const int full  = ink(fullImg);
            const double sSect = scaleOf(c.m, 0.0, Detail::Section), sFull = scaleOf(c.m, 0.0, Detail::Full);
            std::printf("      %-18s ink: thumbnail %5d  section %5d  full %5d   px/m: section %4.0f  full %4.0f\n",
                        c.name, thumb, sect, full, sSect, sFull);
            all      = all && thumb > 400 && sect > 400 && full > 400;
            roomMade = roomMade && sFull > 0.0 && sFull <= sSect + 1e-9;
            differ   = differ && fullImg != sectImg;
        }
        check(all, "every enclosure type draws at every detail level");
        // A drawing limited by its height shrinks to make room for the notes;
        // one limited by its width (a long line, long outside ports) does not need to.
        check(roomMade && differ, "the full view adds dimensions and notes, never a larger section");
        check(scaleOf(sealed(), 0.0, Detail::Full) < scaleOf(sealed(), 0.0, Detail::Section),
              "a box that fills the height is drawn smaller to make room for them");
        check(render(vented(), Detail::Section) != render(vented(), Detail::Thumbnail),
              "the section adds the air path to the thumbnail");
    }

    // ── Stuffing shows as dots in the chamber that has it ─────────
    {
        BoxModel s = sealed(), v = vented();
        const int emptyS = ink(render(s, Detail::Section)), emptyV = ink(render(v, Detail::Section));
        s.stuffing_kgm3 = 16.0; v.stuffing_kgm3 = 8.0;
        check(ink(render(s, Detail::Section)) > emptyS + 200 && ink(render(v, Detail::Section)) > emptyV + 200,
              "a stuffed box is dotted");
        check(ink(render(s, Detail::Thumbnail)) > ink(render(sealed(), Detail::Thumbnail)),
              "also in the thumbnail");
        check(render(s, Detail::Full) != render(sealed(), Detail::Full)
              && scaleOf(s, 0.0, Detail::Full) <= scaleOf(sealed(), 0.0, Detail::Full),
              "the full view says how much wool that is, and makes room for it");

        // Bandpass: each chamber on its own. The front one is on the left.
        // Stuffing the front chamber also shortens its port, which would move
        // the whole drawing; the empty box it is compared with is therefore
        // tuned higher by what the wool adds, which takes the very same port.
        const BoxModel bp = bandpass(ET::Bandpass4);
        BoxModel front = bp, frontEmpty = bp, rear = bp;
        front.stuffingFront_kgm3 = 16.0;
        frontEmpty.fbFront = bp.fbFront * std::sqrt(stuffing::apparentVolumeFactor(16.0));
        rear.stuffing_kgm3 = 16.0;
        auto changedColumns = [&](const BoxModel &with, const BoxModel &without) {
            const QImage a = render(with, Detail::Section), b = render(without, Detail::Section);
            int lo = a.width(), hi = -1;                        // first and last column that differs
            for (int x = 0; x < a.width(); ++x)
                for (int y = 0; y < a.height(); ++y)
                    if (a.pixel(x, y) != b.pixel(x, y)) { lo = std::min(lo, x); hi = std::max(hi, x); break; }
            return std::pair<int, int>(lo, hi);
        };
        const auto cf = changedColumns(front, frontEmpty), cr = changedColumns(rear, bp);
        std::printf("      bandpass dots: front chamber columns %d-%d, rear %d-%d\n",
                    cf.first, cf.second, cr.first, cr.second);
        check(cf.second >= 0 && cr.second >= 0 && cf.second < cr.first,
              "bandpass: front and rear stuffing are drawn in their own chambers");

        BoxModel ib = driver(); ib.encType = ET::IB;
        BoxModel ibStuffed = ib; ibStuffed.stuffing_kgm3 = 16.0;
        check(render(ib, Detail::Full) == render(ibStuffed, Detail::Full),
              "an infinite baffle has nothing to stuff");
    }

    // ── Nothing to draw ───────────────────────────────────────────
    {
        check(ink(render(sealed(0.0), Detail::Thumbnail)) == 0, "no volume: a thumbnail stays empty");
        check(ink(render(sealed(0.0), Detail::Full)) > 50, "no volume: the full view says what is missing");
        BoxModel noLine = line(); noLine.lineLength_cm = 0.0;
        check(ink(render(noLine, Detail::Full)) > 50 && ink(render(noLine, Detail::Section)) > 50,
              "no line length: says what is missing");
        QImage tiny(QSize(30, 20), QImage::Format_RGB32);
        tiny.fill(Theme::instance().sunkenBg());
        { QPainter p(&tiny); DiagramPainter d(p, QRectF(0, 0, 30, 20)); drawEnclosure(d, vented(), {}); }
        check(true, "an area too small to draw in is survived");
    }

    // ── A port that does not fit is marked ────────────────────────
    {
        const BoxModel ok = vented();                       // 150 mm into a ~290 mm deep box
        BoxModel tight = vented(); tight.portInsertDepth_mm = 250.0;
        BoxModel slot = vented();                           // a slot port far longer than the box
        slot.portShape = 1; slot.portWidth_mm = 150.0; slot.portHeight_mm = 40.0; slot.numPorts = 2;
        check(encgeo::layoutFor(ok).warnings.isEmpty()
              && encgeo::layoutFor(tight).port.fit.status == encgeo::PortFit::Status::Tight
              && encgeo::layoutFor(slot).port.fit.status == encgeo::PortFit::Status::TooLong,
              "the three cases are: fits, too close to the back wall, longer than the box");
        const int rOk = near(render(ok, Detail::Section), red), rTight = near(render(tight, Detail::Section), red),
                  rSlot = near(render(slot, Detail::Section), red);
        std::printf("      warning-colour pixels: fits %d, tight %d, too long %d\n", rOk, rTight, rSlot);
        check(rOk == 0, "a port that fits is drawn without the warning colour");
        check(rTight > 40 && rSlot > 40, "a port that does not fit is drawn in the warning colour");
        // The words stand under the drawing. Look there, and for reddish ink
        // rather than the exact colour: how solid small text comes out depends
        // on the fonts of the machine.
        auto redWords = [](const QImage &img) {
            int n = 0;
            for (int y = img.height() * 3 / 4; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const QColor q(img.pixel(x, y));
                    if (q.red() - q.green() > 30 && q.red() - q.blue() > 30) ++n;
                }
            return n;
        };
        const int wOk = redWords(render(ok, Detail::Full)), wTight = redWords(render(tight, Detail::Full));
        std::printf("      reddish pixels in the notes: fits %d, tight %d\n", wOk, wTight);
        check(wOk == 0 && wTight > 40, "the full view also says why, in words");
        // A box too shallow for the driver is said in words on the full view only.
        check(near(render(sealed(5.0), Detail::Full), red) > 40 && near(render(sealed(5.0), Detail::Section), red) == 0,
              "a box too shallow for the driver is flagged in the full view");
    }

    // ── The model's colour tints the cone ─────────────────────────
    {
        BoxModel a = sealed(), b = sealed();
        a.color = QColor("#DC2626"); b.color = QColor("#16A34A");
        check(render(a, Detail::Section) != render(b, Detail::Section), "the cone takes the model's colour");
        BoxModel none = sealed(); none.color = QColor();
        check(ink(render(none, Detail::Section)) > 400, "a model without a colour still draws");
    }

    // ── To scale, and sharing a scale ─────────────────────────────
    {
        const double s12 = scaleOf(sealed(12.0)), s96 = scaleOf(sealed(96.0));
        std::printf("      px per metre: 12 L %.0f, 96 L %.0f\n", s12, s96);
        check(s12 > 0.0 && s96 > 0.0 && s96 < s12, "a bigger box is drawn at a smaller scale to fit");
        check(std::fabs(scaleOf(sealed(12.0), s96) - s96) < 1e-9, "a scale ceiling is kept");
        check(std::fabs(scaleOf(sealed(12.0), s12 * 4.0) - s12) < 1e-9, "a ceiling never enlarges a drawing");
        check(scaleOf(sealed(0.0)) == 0.0, "nothing to draw: no scale");
        // At the shared scale the small box is drawn smaller than the big one,
        // in the ratio of their real widths (depth plus panels and flange).
        const int wBig = inkWidth(render(sealed(96.0), Detail::Thumbnail, s96));
        const int wSmall = inkWidth(render(sealed(12.0), Detail::Thumbnail, s96));
        const double dBig = encgeo::layoutFor(sealed(96.0)).box.d, dSmall = encgeo::layoutFor(sealed(12.0)).box.d;
        std::printf("      shared scale: widths %d and %d px for depths %.0f and %.0f mm\n",
                    wBig, wSmall, dBig * 1e3, dSmall * 1e3);
        check(wSmall < wBig, "at a shared scale the smaller box is drawn smaller");
        const double extra = 2.0 * encgeo::kPanel_m;         // both end panels
        check(std::fabs(double(wSmall) / wBig - (dSmall + extra) / (dBig + extra)) < 0.06,
              "at a shared scale drawn widths follow the real ones");
        // A longer line is drawn at a smaller scale; its length fills the width either way.
        BoxModel longLine = line(); longLine.lineLength_cm = 320.0;
        check(scaleOf(longLine) < scaleOf(line()), "a longer line is drawn at a smaller scale");
    }

    // ── Entered inside dimensions ─────────────────────────────────
    {
        const QColor red = Theme::instance().statusError();
        // A deep, low box of the same volume is drawn wider and lower than the
        // assumed shape: the section follows the entered depth and height.
        BoxModel assumed = vented(); assumed.portInsertDepth_mm = 0.0;
        BoxModel deep = assumed;
        deep.boxWidth_mm = 300.0; deep.boxHeight_mm = 280.0; deep.boxDepth_mm = 500.0;     // 42 L for 25 L
        const QImage ia = render(assumed, Detail::Section), id = render(deep, Detail::Section);
        check(ia != id, "entered dimensions change the drawing");
        const double sa = scaleOf(assumed), sd = scaleOf(deep);
        const auto la = encgeo::layoutFor(assumed), ld = encgeo::layoutFor(deep);
        check(ld.box.d == 0.500 && ld.box.h == 0.280 && sd < sa
              && inkWidth(id) > inkWidth(ia), "a deeper entered box is drawn deeper, at a smaller scale");
        check(near(id, red) == 0, "an entered box everything fits in has no red");
        check(render(deep, Detail::Full) != id, "the full view adds the entered size and the volume remark");

        // Dimensions nothing fits in still draw (parts overlap) and say so in red.
        BoxModel tiny = assumed;
        tiny.boxWidth_mm = 120.0; tiny.boxHeight_mm = 110.0; tiny.boxDepth_mm = 60.0;
        for (Detail det : { Detail::Thumbnail, Detail::Section, Detail::Full })
            check(ink(render(tiny, det)) > 50, "a box far too small for its parts is still drawn");
        check(near(render(tiny, Detail::Full), red) > 40, "and its findings are written in red");

        // Low and wide: the port goes beside the driver; nothing is red.
        BoxModel sub = assumed;
        sub.boxWidth_mm = 400.0; sub.boxHeight_mm = 210.0; sub.boxDepth_mm = 320.0;         // 26.9 L
        check(encgeo::layoutFor(sub).portBeside && near(render(sub, Detail::Full), red) == 0
              && ink(render(sub, Detail::Section)) > 50, "a low, wide box draws with the port beside the driver");

        // Bandpass and one-dimension cases render at every level too.
        BoxModel bp = bandpass(BoxModel::EncType::Bandpass6);
        bp.boxWidth_mm = 320.0; bp.boxHeight_mm = 300.0; bp.boxDepth_mm = 260.0;
        BoxModel one = assumed; one.boxDepth_mm = 180.0;
        bool drawn = true;
        for (const BoxModel &m : { bp, one })
            for (Detail det : { Detail::Thumbnail, Detail::Section, Detail::Full })
                drawn = drawn && ink(render(m, det)) > 50;
        check(drawn, "bandpass and partly-entered boxes draw at every detail level");
    }

    // ── Long ports, and labels in tight boxes ─────────────────────
    {
        BoxModel m = vented();
        m.Sd_cm2 = 208.7; m.volumeL = 5.16; m.portWidth_mm = 75.0; m.portInsertDepth_mm = 0.0;
        m.boxWidth_mm = 235.0; m.boxHeight_mm = 200.0; m.boxDepth_mm = 110.0;
        BoxModel sealed = m; sealed.encType = BoxModel::EncType::Sealed;
        BoxModel longer = m; longer.fb = 25.0;
        m.fb = 35.0;                                                       // 2 m of tube
        check(scaleOf(m) > 0.45 * scaleOf(sealed), "a 2 m port does not shrink the box to a stamp");
        check(std::fabs(scaleOf(longer) - scaleOf(m)) < 1e-9, "past the break, more length changes nothing but the figure");

        // Same box, other net volume: the pictures can only differ by the label.
        // (Headless fonts draw every digit alike: "5.2 L" against "12 L".)
        BoxModel other = sealed; other.volumeL = 12.0;
        check(render(sealed, Detail::Section) != render(other, Detail::Section),
              "the volume is written even where the driver fills the box");
    }

    // ── Print palette ─────────────────────────────────────────────
    {
        Theme::PrintScope paper;
        QImage img(kSize, QImage::Format_RGB32);
        img.fill(Qt::white);
        {
            QPainter p(&img);
            DiagramPainter d(p, QRectF(QPointF(0, 0), kSize));
            EnclosureDrawOptions o; o.accent = QColor("#1D4ED8"); o.detail = Detail::Section;
            drawEnclosure(d, vented(), o);
        }
        int dark = 0;
        for (int y = 0; y < img.height(); y += 2)
            for (int x = 0; x < img.width(); x += 2)
                if (QColor(img.pixel(x, y)).lightness() < 90) ++dark;
        check(dark > 200, "on paper the outlines are dark ink on white");
    }

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll enclosurediagram tests passed.\n");
    return g_failures;
}
