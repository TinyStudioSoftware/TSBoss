#pragma once
#include <QObject>
#include <QColor>
#include <QFont>
#include <QString>
#include <QList>

class QApplication;

// Centralised theme tokens for TSBoss.
//
// Two modes ship: Dark (Tektronix × RME warm near-black) and Light
// (lab-notebook paper warm-white). Both keep the amber accent and IBM
// Plex typography so the brand reads identically across modes.
//
// Widgets with custom paint or inline stylesheets should:
//   1. read colours via Theme::instance().<accessor>() at paint time, AND
//   2. connect to Theme::themeChanged() and call update() / re-apply
//      their stylesheet so the switch is live.
class Theme : public QObject {
    Q_OBJECT
public:
    enum class Mode { Dark, Light };

    static Theme &instance();

    Mode mode() const { return m_mode; }
    void setMode(Mode m);
    void loadFromSettings();
    void saveToSettings() const;

    // ── Surfaces ────────────────────────────────────────────────
    QColor pageBg() const;        ///< Outermost background
    QColor panelBg() const;       ///< GroupBox / tab pane background
    QColor sunkenBg() const;      ///< Inset surfaces (list, table)
    QColor inputBg() const;       ///< Input fields
    QColor inputBgFocus() const;  ///< Input field on focus
    QColor statusBarBg() const;   ///< Status bar darker variant
    QColor plotBg() const;        ///< Inside plot rectangle
    QColor sidebarBg() const;     ///< Left navigation rail

    // ── Borders ─────────────────────────────────────────────────
    QColor border() const;        ///< Hairline divider
    QColor borderStrong() const;  ///< Secondary border (input bottom)
    QColor gridLine() const;      ///< Plot grid

    // ── Text ────────────────────────────────────────────────────
    QColor textPrimary() const;
    QColor textSecondary() const;
    QColor textMuted() const;
    QColor textDisabled() const;
    QColor textUnit() const;      ///< Smallest hint text
    QColor textOnAccent() const;  ///< Text drawn on accent fill

    // ── Accent ──────────────────────────────────────────────────
    QColor accent() const;        ///< Primary amber
    QColor accentHover() const;
    QColor accentLight() const;   ///< Highlight tint on text
    QColor accentPressed() const;

    // ── Plot helpers ────────────────────────────────────────────
    QColor plotAxis() const;      ///< Axis lines and prominent labels
    QColor plotTickLabel() const; ///< Tick numbers, secondary text
    QColor plotDimLine() const;   ///< Dashed reference lines
    QColor plotCursorBg() const;
    QColor plotCursorBorder() const;

    // ── Curve palette (cycles for multi-model plots) ────────────
    QList<QColor> curvePalette() const;

    // ── Status colours (errors, warnings) ───────────────────────
    QColor statusError() const;
    QColor statusWarn() const;
    QColor statusOk() const;

    // ── Type ────────────────────────────────────────────────────
    /// Font stacks for stylesheets. IBM Plex is the house face but is not
    /// shipped, so every stack names what each platform really has: without
    /// that, each widget falls back on its own and no two panels match.
    static QString sansStack();
    static QString monoStack();
    static QString serifStack();
    static QFont   monoFont(double pointSize);   ///< for painted text

    // ── Global stylesheet (regenerated on theme change) ─────────
    QString globalStylesheet() const;
    void    applyToApplication(QApplication *app);

    // ── Print / PDF rendering ───────────────────────────────────
    /// While a PrintScope is alive every colour accessor returns a paper
    /// palette — white surfaces, neutral ink, the light-mode curve hues —
    /// whatever the UI mode is. Nothing is emitted and no stylesheet is
    /// touched, so it is safe to wrap an offscreen render in one.
    class PrintScope {
    public:
        PrintScope();
        ~PrintScope();
        PrintScope(const PrintScope &) = delete;
        PrintScope &operator=(const PrintScope &) = delete;
    };
    bool printing() const { return m_printDepth > 0; }

    /// Paper-safe version of a curve colour. Model colours are picked from
    /// the palette of the mode that was active at the time, and the dark-mode
    /// palette is pastel (unreadable on white): those map to their light-mode
    /// siblings; any other colour is only darkened if it is too pale.
    static QColor printCurveColor(const QColor &c);

signals:
    void themeChanged();

private:
    Theme();
    Mode m_mode = Mode::Dark;
    int  m_printDepth = 0;    ///< > 0 while a PrintScope is alive
};

// Convenience — return CSS hex string for a colour.
inline QString hex(const QColor &c) { return c.name(QColor::HexRgb); }

// Substitute %tokens% in a QSS string with current theme colours.
// Tokens: %page%, %panel%, %sunken%, %input%, %inputFocus%, %statusbar%,
//         %border%, %border2%, %grid%, %text%, %text2%, %muted%,
//         %disabled%, %unit%, %onAccent%, %accent%, %accentHov%,
//         %accentLt%, %accentPr%, %error%, %warn%, %ok%.
// The font names %sans%, %mono% and %serif% expand to the stacks above, and so
// do the older literal spellings ('IBM Plex Mono',monospace and friends).
QString themed(const QString &qss);
