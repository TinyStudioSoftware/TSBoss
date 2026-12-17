// Types into the entry forms the way a person does, one key at a time.
// The forms recompute on every keystroke; what they recompute must not
// rewrite the number that is still being typed.
#include "datasheetentrywidget.h"
#include "driverdb.h"
#include "quickentrywidget.h"
#include "theme.h"
#include "tswizard.h"
#include <QApplication>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <cstdio>

static int g_failures = 0;
static void check(bool cond, const QString &msg) {
    std::printf("%s %s\n", cond ? "ok:  " : "FAIL:", qPrintable(msg));
    if (!cond) ++g_failures;
}

static void type(QDoubleSpinBox *s, const QString &text)
{
    s->setFocus();
    s->selectAll();
    for (const QChar c : text) {
        const int key = c == '.' ? int(Qt::Key_Period) : Qt::Key_0 + c.digitValue();
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier, QString(c));
        QKeyEvent up(QEvent::KeyRelease, key, Qt::NoModifier, QString(c));
        QApplication::sendEvent(s, &down);
        QApplication::sendEvent(s, &up);
    }
}

static QString labelOf(QWidget &form, QWidget *field)
{
    for (auto *layout : form.findChildren<QFormLayout *>())
        if (auto *l = qobject_cast<QLabel *>(layout->labelForField(field))) return l->text();
    return {};
}

// Every number field of a form keeps the digits it was given.
static void checkFields(QWidget &form, const QString &where)
{
    const auto fields = form.findChildren<QDoubleSpinBox *>();
    check(!fields.isEmpty(), where + ": has number fields");
    for (auto *s : fields) {
        const double before = s->value();
        // As many decimals as the field shows: 1.2345, 1.2, ...
        const QString text = QStringLiteral("1.2345").left(s->decimals() ? 2 + s->decimals() : 1);
        if (text.toDouble() > s->maximum() || text.toDouble() < s->minimum()) continue;
        type(s, text);
        check(std::fabs(s->value() - text.toDouble()) < 1e-9,
              QString("%1: %2 typed under '%3' reads %4")
                  .arg(where, text, labelOf(form, s)).arg(s->value(), 0, 'f', s->decimals()));
        s->setValue(before);
    }
}

static QDoubleSpinBox *zminField(QWidget &form)
{
    for (auto *s : form.findChildren<QDoubleSpinBox *>())
        if (labelOf(form, s).startsWith("V at Zmin")) return s;
    return nullptr;
}

static bool showsText(QWidget &form, const QString &text)
{
    for (auto *l : form.findChildren<QLabel *>())
        if (!l->isHidden() && l->text().contains(text)) return true;
    return false;
}

// ── Dual voice coil in the datasheet form ─────────────────────────
// The JBL Stage 122D prints "3.6+3.6" ohm beside a BL of 17.8, which is for
// the coils in series. However it is typed in, the values must end up
// belonging together.

struct CoilForm {
    DatasheetEntryWidget w;
    explicit CoilForm(DriverDatabase *db = nullptr) : w(db) { w.show(); }

    QDoubleSpinBox *f(const char *name) { return w.findChild<QDoubleSpinBox *>(name); }
    double v(const char *name)          { return f(name)->value(); }
    void set(const char *name, const char *text) { type(f(name), text); }
    void pick(const char *name)         { w.findChild<QRadioButton *>(name)->click(); }
    bool picked(const char *name)       { return w.findChild<QRadioButton *>(name)->isChecked(); }
    QString text(const char *name)      { return w.findChild<QLabel *>(name)->text(); }
    QPushButton *fix()                  { return w.findChild<QPushButton *>("entryCoilFix"); }
    bool offers(const char *what)       { return fix()->isVisible() && fix()->text().contains(what); }
    void restOfTheDatasheet()
    { set("entryFs", "32"); set("entryQes", "0.68"); set("entryMms", "145.6");
      set("entryBL", "17.8"); set("entryLe", "3.2"); }
    bool reads(double Re, double BL, double Le, double one)
    {
        const bool ok = std::fabs(v("entryRe") - Re) < 1e-9 && std::fabs(v("entryBL") - BL) < 1e-9
                     && std::fabs(v("entryLe") - Le) < 1e-9 && std::fabs(v("entryOneCoil") - one) < 1e-9;
        if (!ok) std::printf("      Re %g  BL %g  Le %g  one coil %g\n", v("entryRe"), v("entryBL"),
                             v("entryLe"), v("entryOneCoil"));
        return ok;
    }
};

static void dualCoilTests()
{
    {   // As intended: one coil, the wiring, the rest; then the other wiring and back.
        CoilForm c;
        c.pick("entryDVC");
        check(!c.picked("entrySeries") && !c.picked("entryParallel"), "dual coil: no wiring is assumed");
        c.set("entryOneCoil", "3.6");
        check(c.v("entryRe") == 0.0, "dual coil: no Re before the wiring is known");
        c.pick("entrySeries");
        check(std::fabs(c.v("entryRe") - 7.2) < 1e-9, "dual coil: 3.6 + 3.6 in series fills in 7.2");
        c.restOfTheDatasheet();
        check(c.reads(7.2, 17.8, 3.2, 3.6), "dual coil: typing the rest changes nothing else");
        check(c.text("entryCoilNote").contains("fit the coils in series") && !c.fix()->isVisible(),
              "dual coil: the datasheet is recognised as series");
        c.set("entryZnom", "8");
        c.pick("entryParallel");
        check(c.reads(1.8, 8.9, 0.8, 3.6), "dual coil: parallel converts Re, BL and Le");
        check(std::fabs(c.v("entryZnom") - 2.0) < 1e-9, "dual coil: ... and the nominal impedance");
        check(c.text("entryCoilChange").contains("17.800 Tm → 8.900 Tm"),
              "dual coil: what was converted is written down");
        check(c.text("entryCoilNote").contains("fit the coils in parallel"), "dual coil: and it fits");
        c.pick("entrySeries");
        check(c.reads(7.2, 17.8, 3.2, 3.6), "dual coil: back in series, the datasheet's values");
    }
    {   // As it went wrong: the parallel resistance beside the series BL.
        CoilForm c;
        c.set("entryRe", "1.8");
        c.pick("entryDVC");
        c.pick("entryParallel");
        check(c.reads(1.8, 0, 0, 3.6), "mixed: the first wiring chosen is for the Re typed");
        c.restOfTheDatasheet();
        check(c.reads(1.8, 17.8, 3.2, 3.6), "mixed: one coil is 3.6, not worked out from BL");
        check(c.text("entryCoilNote").contains("for the coils in series"), "mixed: the series BL is noticed");
        check(c.offers("Convert BL and Lₑ to parallel"), "mixed: and converting it is offered");
        c.fix()->click();
        check(c.reads(1.8, 8.9, 0.8, 3.6), "mixed: one click puts BL and Le right");
        check(!c.fix()->isVisible(), "mixed: then there is nothing left to offer");
    }
    {   // The same mix, put right by choosing series instead: BL must not double.
        CoilForm c;
        c.set("entryRe", "1.8");
        c.pick("entryDVC");
        c.pick("entryParallel");
        c.restOfTheDatasheet();
        c.pick("entrySeries");
        check(c.reads(7.2, 17.8, 3.2, 3.6), "mixed: switching to series leaves the series BL alone");
        check(c.text("entryCoilChange").contains("already for series"), "mixed: and says so");
    }
    {   // "3.6" typed as the resistance itself.
        CoilForm c;
        c.set("entryRe", "3.6");
        c.restOfTheDatasheet();
        c.pick("entryDVC");
        c.pick("entrySeries");
        check(c.offers("3.600 Ω is one coil"), "one coil as Re: asked about");
        c.fix()->click();
        check(c.reads(7.2, 17.8, 3.2, 3.6), "one coil as Re: one click puts Re right");
    }
    {   // Not enough to judge by: BL and Le follow the wiring all the same.
        CoilForm c;
        c.pick("entryDVC");
        c.set("entryOneCoil", "3.555");
        c.pick("entrySeries");
        c.set("entryBL", "18.711");
        c.set("entryLe", "0.185");
        c.set("entryKLe", "0.5");
        for (int i = 0; i < 3; ++i) { c.pick("entryParallel"); c.pick("entrySeries"); }
        check(c.reads(7.11, 18.711, 0.185, 3.555), "switching back and forth does not drift");
        check(std::fabs(c.v("entryKLe") - 0.5) < 1e-9, "... nor does the semi-inductance");
        c.pick("entryParallel");
        c.set("entryBL", "10");
        c.pick("entrySeries");
        check(std::fabs(c.v("entryBL") - 20.0) < 1e-9, "a value typed over is converted as typed");
    }
    {   // A single coil never sees any of this.
        CoilForm c;
        c.set("entryRe", "1.8");
        c.restOfTheDatasheet();
        check(!c.fix()->isVisible() && !c.f("entryOneCoil")->isVisible(), "single coil: nothing extra shown");
        check(std::fabs(c.v("entryRe") - 1.8) < 1e-9, "single coil: Re as typed");
    }
    {   // Saved, reopened, cleared.
        QTemporaryDir dir;
        DriverDatabase db(dir.filePath("t.db"));   // never the real one
        check(db.open(), "dual coil: test database opens");
        CoilForm c(&db);
        const auto edits = c.w.findChildren<QLineEdit *>();
        auto press = [&c](const char *text) {
            for (auto *b : c.w.findChildren<QPushButton *>())
                if (b->text().contains(text)) { b->click(); return; }
            check(false, QString("there is a button '%1'").arg(text));
        };
        int named = 0;
        for (auto *form : c.w.findChildren<QFormLayout *>())
            for (auto *e : edits)
                if (auto *l = qobject_cast<QLabel *>(form->labelForField(e)))
                    if (l->text().startsWith("Manuf") || l->text().startsWith("Model")) {
                        e->setText(l->text().left(5)); ++named;
                    }
        check(named == 2, "dual coil: make and model filled in");
        c.pick("entryDVC");
        c.set("entryOneCoil", "3.6");
        c.restOfTheDatasheet();
        press("Save");
        check(db.allDrivers().isEmpty(), "dual coil: not saved before the wiring is chosen");
        c.pick("entrySeries");
        c.pick("entryParallel");
        press("Save");
        const auto saved = db.allDrivers();
        check(saved.size() == 1 && saved[0].isDVC && saved[0].dvcWiring == 1
              && std::fabs(saved[0].Re - 1.8) < 1e-9 && std::fabs(saved[0].BL - 8.9) < 1e-9
              && std::fabs(saved[0].Le - 0.8e-3) < 1e-12, "dual coil: saved as connected in parallel");
        c.w.clear();
        check(!c.picked("entryDVC") && !c.picked("entryParallel") && c.reads(0, 0, 0, 0),
              "dual coil: cleared");
        if (!saved.isEmpty()) {
            c.w.loadRecord(saved[0]);
            check(c.picked("entryDVC") && c.picked("entryParallel") && c.reads(1.8, 8.9, 0.8, 3.6),
                  "dual coil: reopened as it was saved");
            check(!c.f("entryRe")->styleSheet().isEmpty(), "dual coil: reopened with its colours");
            c.pick("entrySeries");
            check(c.reads(7.2, 17.8, 3.2, 3.6), "dual coil: reopened, it still converts");
        }
    }
}

// WCAG contrast ratio: 1 = invisible, 4.5 = comfortable to read.
static double contrast(const QColor &a, const QColor &b)
{
    auto lum = [](const QColor &c) {
        auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
    };
    const double x = lum(a), y = lum(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

// The integrity check table can be read in both themes, also when the theme is
// switched while the table is showing.
static void integrityTableTests()
{
    QTemporaryDir dir;   // a theme switch is remembered; never in the real settings
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QCoreApplication::setOrganizationName("TSBossTests");
    QCoreApplication::setApplicationName("entryfields_tests");

    CoilForm c;
    for (auto *s : c.w.findChildren<QDoubleSpinBox *>())
        if (s->minimum() <= 1.0 && s->maximum() >= 1.0) s->setValue(1.0);
    for (auto *b : c.w.findChildren<QPushButton *>())
        if (b->text().contains("Integrity Check")) b->click();

    auto table = [&c]() -> QString {
        for (auto *box : c.w.findChildren<QGroupBox *>())
            if (box->title() == "Integrity Check Results" && box->isVisible())
                return box->findChild<QLabel *>()->text();
        return {};
    };
    for (Theme::Mode mode : {Theme::Mode::Dark, Theme::Mode::Light, Theme::Mode::Dark}) {
        Theme::instance().setMode(mode);
        const QString where = mode == Theme::Mode::Dark ? "dark" : "light", html = table();
        check(html.contains("Deviation"), "integrity check, " + where + ": the table is there");
        const auto head = QRegularExpression("background:(#\\w{6});color:(#\\w{6})").match(html);
        check(head.hasMatch() && contrast(QColor(head.captured(1)), QColor(head.captured(2))) >= 4.5,
              "integrity check, " + where + ": the heading can be read");
        double worst = 99;
        auto it = QRegularExpression("style='color:(#\\w{6})").globalMatch(html);
        while (it.hasNext())
            worst = std::min(worst, contrast(QColor(it.next().captured(1)), Theme::instance().panelBg()));
        check(worst >= 4.0 && worst < 99, QString("integrity check, %1: the results can be read (%2)")
                                              .arg(where).arg(worst, 0, 'f', 1));
    }
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QLocale::setDefault(QLocale::c());
    QApplication app(argc, argv);

    {
        QuickEntryWidget quick(nullptr);
        quick.show();
        checkFields(quick, "quick entry");

        auto *zmin = zminField(quick);
        check(zmin, "quick entry: the Zmin voltage field is there");
        if (zmin) {
            type(zmin, "0.0775");
            check(std::fabs(zmin->value() - 0.0775) < 1e-9, "quick entry: 0.0775 V at Zmin stays 0.0775");
            check(showsText(quick, "Computed Zmin"), "quick entry: Zmin is worked out while typing");

            // The unit still follows the voltage format, and keeps the number.
            for (auto *b : quick.findChildren<QRadioButton *>())
                if (b->text().contains("pp", Qt::CaseInsensitive)) b->click();
            check(zmin->suffix() == " V pp", "quick entry: the unit follows the voltage format");
            check(std::fabs(zmin->value() - 0.0775) < 1e-9, "quick entry: a new unit keeps the number");
        }
    }
    {
        TSWizard wizard;
        auto *page = wizard.findChild<PhysicalPage *>();
        check(page, "wizard: the Zmin page is there");
        if (page) {
            page->initializePage();
            checkFields(*page, "wizard");
            auto *zmin = zminField(*page);
            check(zmin, "wizard: the Zmin voltage field is there");
            if (zmin) {
                type(zmin, "0.0775");
                check(std::fabs(zmin->value() - 0.0775) < 1e-9, "wizard: 0.0775 V at Zmin stays 0.0775");
            }
        }
    }

    {
        CoilForm c;
        checkFields(c.w, "datasheet entry");
        c.pick("entryDVC");
        c.pick("entryParallel");
        checkFields(c.w, "datasheet entry, dual coil");
    }
    dualCoilTests();
    integrityTableTests();

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll entry field tests passed.\n");
    return g_failures;
}
