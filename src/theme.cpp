#include "theme.h"
#include <QApplication>
#include <QSettings>
#include <QWidget>

Theme &Theme::instance() {
    static Theme t;
    return t;
}

// Every colour themed() can substitute, in a fixed order, so a mode switch
// can map the previous palette onto the new one (see setMode).
static QList<QColor> paletteSnapshot(const Theme &t)
{
    return { t.pageBg(), t.panelBg(), t.sunkenBg(), t.inputBgFocus(), t.inputBg(),
             t.statusBarBg(), t.borderStrong(), t.border(), t.gridLine(),
             t.textSecondary(), t.textPrimary(), t.textMuted(), t.textDisabled(),
             t.textUnit(), t.textOnAccent(), t.accentHover(), t.accentLight(),
             t.accentPressed(), t.accent(), t.statusError(), t.statusWarn(), t.statusOk() };
}

Theme::Theme() { loadFromSettings(); }

void Theme::loadFromSettings() {
    QSettings s;
    const QString v = s.value("ui/themeMode", "dark").toString();
    m_mode = (v.compare("light", Qt::CaseInsensitive) == 0) ? Mode::Light : Mode::Dark;
}

void Theme::saveToSettings() const {
    QSettings s;
    s.setValue("ui/themeMode", m_mode == Mode::Light ? "light" : "dark");
}

void Theme::setMode(Mode m) {
    if (m == m_mode) return;
    const QList<QColor> oldPal = paletteSnapshot(*this);
    m_mode = m;
    saveToSettings();
    const QList<QColor> newPal = paletteSnapshot(*this);
    emit themeChanged();
    if (auto *app = qobject_cast<QApplication *>(QApplication::instance())) {
        app->setStyleSheet(globalStylesheet());
        // Inline stylesheets built via themed() before the switch still hold
        // the old palette's colours. Rewrite them in place (old hex → new
        // hex) so a live switch needs no restart. Widgets with their own
        // themeChanged hooks have already re-styled above; their sheets no
        // longer contain stale colours and pass through unchanged.
        for (QWidget *top : QApplication::topLevelWidgets()) {
            QList<QWidget *> widgets = top->findChildren<QWidget *>();
            widgets.prepend(top);
            for (QWidget *w : widgets) {
                QString ss = w->styleSheet();
                if (ss.isEmpty()) continue;
                bool changed = false;
                for (int i = 0; i < oldPal.size(); ++i) {
                    const QString o = hex(oldPal[i]);
                    const QString n = hex(newPal[i]);
                    if (o != n && ss.contains(o, Qt::CaseInsensitive)) {
                        ss.replace(o, n, Qt::CaseInsensitive);
                        changed = true;
                    }
                }
                if (changed) w->setStyleSheet(ss);
            }
        }
    }
}

// ─── Dark palette ────────────────────────────────────────────────────
// Tektronix scope × RME interface — warm near-black, cream text.
static QColor d_pageBg()        { return QColor("#0E1116"); }
static QColor d_panelBg()       { return QColor("#161A21"); }
static QColor d_sunkenBg()      { return QColor("#14181F"); }
static QColor d_inputBg()       { return QColor("#1A1F28"); }
static QColor d_inputBgFocus()  { return QColor("#1E2530"); }
static QColor d_statusBarBg()   { return QColor("#0A0C10"); }
static QColor d_plotBg()        { return QColor("#14181F"); }
static QColor d_sidebarBg()     { return QColor("#0A0C10"); }
static QColor d_border()        { return QColor("#262C36"); }
static QColor d_borderStrong()  { return QColor("#3A4150"); }
static QColor d_gridLine()      { return QColor("#262C36"); }
static QColor d_textPrimary()   { return QColor("#E8E1D3"); }
static QColor d_textSecondary() { return QColor("#BAB3A4"); }
static QColor d_textMuted()     { return QColor("#8A8579"); }
static QColor d_textDisabled()  { return QColor("#5A5A5A"); }
static QColor d_textUnit()      { return QColor("#6E6960"); }
static QColor d_accent()        { return QColor("#D97706"); }
static QColor d_accentHover()   { return QColor("#F59E0B"); }
static QColor d_accentLight()   { return QColor("#F5C887"); }
static QColor d_accentPressed() { return QColor("#B45309"); }
static QColor d_plotDim()       { return QColor("#4A4F58"); }
static QColor d_cursorBg()      { return QColor("#1A1F28"); }
static QColor d_statusError()   { return QColor("#FCA5A5"); }
static QColor d_statusWarn()    { return QColor("#FDBA74"); }
static QColor d_statusOk()      { return QColor("#A3E635"); }

// ─── Light palette ───────────────────────────────────────────────────
// Lab notebook on warm paper — deep ink, same amber accent.
// Background and panel surfaces tinted slightly warm so amber doesn't
// look out of place; borders and grid lines use beige-grey so the chart
// doesn't strobe.
static QColor l_pageBg()        { return QColor("#F4EFE3"); }  // warm paper
static QColor l_panelBg()       { return QColor("#FBF8EE"); }  // brighter card
static QColor l_sunkenBg()      { return QColor("#ECE5D2"); }  // inset
static QColor l_inputBg()       { return QColor("#FFFDF6"); }
static QColor l_inputBgFocus()  { return QColor("#FFFFFF"); }
static QColor l_statusBarBg()   { return QColor("#E8E0CB"); }
static QColor l_plotBg()        { return QColor("#FFFDF6"); }
static QColor l_sidebarBg()     { return QColor("#E8E0CB"); }
static QColor l_border()        { return QColor("#CFC6AE"); }
static QColor l_borderStrong()  { return QColor("#A89E83"); }
static QColor l_gridLine()      { return QColor("#E1D9C2"); }
static QColor l_textPrimary()   { return QColor("#1F1B14"); }  // deep warm ink
static QColor l_textSecondary() { return QColor("#5C5448"); }
static QColor l_textMuted()     { return QColor("#7C7460"); }
static QColor l_textDisabled()  { return QColor("#B5AC95"); }
static QColor l_textUnit()      { return QColor("#8C8270"); }
static QColor l_accent()        { return QColor("#B45309"); }  // deeper for contrast on paper
static QColor l_accentHover()   { return QColor("#D97706"); }
static QColor l_accentLight()   { return QColor("#8C3F06"); }
static QColor l_accentPressed() { return QColor("#7C3D08"); }
static QColor l_plotDim()       { return QColor("#A89E83"); }
static QColor l_cursorBg()      { return QColor("#FBF8EE"); }
static QColor l_statusError()   { return QColor("#B91C1C"); }
static QColor l_statusWarn()    { return QColor("#B45309"); }
static QColor l_statusOk()      { return QColor("#4D7C0F"); }

// ─── Print palette ───────────────────────────────────────────────────
// Paper: pure white surfaces (a tinted plot would print as a grey box) and
// neutral ink. Everything not listed here falls back to the light palette.
static QColor p_pageBg()        { return QColor("#FFFFFF"); }
static QColor p_panelBg()       { return QColor("#FFFFFF"); }
static QColor p_sunkenBg()      { return QColor("#F3F3F3"); }
static QColor p_inputBg()       { return QColor("#FFFFFF"); }
static QColor p_inputBgFocus()  { return QColor("#FFFFFF"); }
static QColor p_statusBarBg()   { return l_statusBarBg(); }
static QColor p_plotBg()        { return QColor("#FFFFFF"); }
static QColor p_sidebarBg()     { return l_sidebarBg(); }
static QColor p_border()        { return QColor("#C4C4C4"); }
static QColor p_borderStrong()  { return QColor("#8C8C8C"); }
static QColor p_gridLine()      { return QColor("#D6D6D6"); }
static QColor p_textPrimary()   { return QColor("#111111"); }
static QColor p_textSecondary() { return QColor("#333333"); }
static QColor p_textMuted()     { return QColor("#3F3F3F"); }  // tick labels
static QColor p_textDisabled()  { return QColor("#9A9A9A"); }
static QColor p_textUnit()      { return QColor("#555555"); }
static QColor p_accent()        { return l_accent(); }
static QColor p_accentHover()   { return l_accentHover(); }
static QColor p_accentLight()   { return l_accentLight(); }
static QColor p_accentPressed() { return l_accentPressed(); }
static QColor p_plotDim()       { return QColor("#7A7A7A"); }
static QColor p_statusError()   { return QColor("#B91C1C"); }
static QColor p_statusWarn()    { return l_statusWarn(); }
static QColor p_statusOk()      { return l_statusOk(); }

Theme::PrintScope::PrintScope()  { ++Theme::instance().m_printDepth; }
Theme::PrintScope::~PrintScope() { --Theme::instance().m_printDepth; }

// ─── Mode dispatch ───────────────────────────────────────────────────
#define DISPATCH(NAME) \
    QColor Theme::NAME() const { \
        if (m_printDepth > 0) return p_##NAME(); \
        return m_mode == Mode::Light ? l_##NAME() : d_##NAME(); \
    }

DISPATCH(pageBg)
DISPATCH(panelBg)
DISPATCH(sunkenBg)
DISPATCH(inputBg)
DISPATCH(inputBgFocus)
DISPATCH(statusBarBg)
DISPATCH(plotBg)
DISPATCH(sidebarBg)
DISPATCH(border)
DISPATCH(borderStrong)
DISPATCH(gridLine)
DISPATCH(textPrimary)
DISPATCH(textSecondary)
DISPATCH(textMuted)
DISPATCH(textDisabled)
DISPATCH(textUnit)
DISPATCH(accent)
DISPATCH(accentHover)
DISPATCH(accentLight)
DISPATCH(accentPressed)
DISPATCH(statusError)
DISPATCH(statusWarn)
DISPATCH(statusOk)
#undef DISPATCH

QColor Theme::textOnAccent() const {
    return (m_printDepth > 0 || m_mode == Mode::Light) ? QColor("#FBF8EE") : QColor("#0E1116");
}

QColor Theme::plotAxis() const { return textPrimary(); }
QColor Theme::plotTickLabel() const { return textMuted(); }
QColor Theme::plotDimLine() const {
    if (m_printDepth > 0) return p_plotDim();
    return m_mode == Mode::Light ? l_plotDim() : d_plotDim();
}
QColor Theme::plotCursorBg() const {
    return (m_printDepth > 0 || m_mode == Mode::Light) ? l_cursorBg() : d_cursorBg();
}
QColor Theme::plotCursorBorder() const { return accent(); }

// Saturated, separable on cream paper. Darker than the dark-mode siblings so
// they punch through a bright background. Index-aligned with darkCurves().
static QList<QColor> lightCurves() {
    return {
        QColor("#B45309"),  // burnt amber (primary)
        QColor("#0F766E"),  // deep teal
        QColor("#BE185D"),  // magenta
        QColor("#4D7C0F"),  // olive green
        QColor("#0369A1"),  // ocean blue
        QColor("#B91C1C"),  // brick red
        QColor("#6D28D9"),  // imperial purple
        QColor("#C2410C"),  // rust
    };
}
static QList<QColor> darkCurves() {
    return {
        QColor("#F59E0B"),  // amber
        QColor("#5EEAD4"),  // phosphor cyan
        QColor("#F472B6"),  // rose
        QColor("#A3E635"),  // lime
        QColor("#7DD3FC"),  // sky
        QColor("#FCA5A5"),  // peach
        QColor("#C4B5FD"),  // lavender
        QColor("#FDBA74"),  // burnt orange
    };
}

QList<QColor> Theme::curvePalette() const {
    return (m_printDepth > 0 || m_mode == Mode::Light) ? lightCurves() : darkCurves();
}

QColor Theme::printCurveColor(const QColor &c) {
    const QList<QColor> dark = darkCurves(), light = lightCurves();
    for (int i = 0; i < dark.size(); ++i)
        if (dark[i].rgb() == c.rgb()) return light[i];
    // A light-palette or hand-picked colour: keep it unless it is too pale to
    // read as a thin line on white paper.
    float h = 0, sat = 0, l = 0;
    c.getHslF(&h, &sat, &l);
    if (l <= 0.52f) return c;
    return QColor::fromHslF(h < 0 ? 0.0f : h, sat, 0.40f);
}

// ─── Type ────────────────────────────────────────────────────────────
QString Theme::sansStack()
{
    return QStringLiteral("\"IBM Plex Sans\", \"Segoe UI\", \"Helvetica Neue\", "
                          "\"Noto Sans\", \"Liberation Sans\", sans-serif");
}
QString Theme::monoStack()
{
    return QStringLiteral("\"IBM Plex Mono\", \"Consolas\", \"Menlo\", "
                          "\"Noto Sans Mono\", \"Liberation Mono\", monospace");
}
QString Theme::serifStack()
{
    return QStringLiteral("\"IBM Plex Serif\", \"Georgia\", \"Noto Serif\", "
                          "\"Liberation Serif\", serif");
}
QFont Theme::monoFont(double pointSize)
{
    QFont f;
    f.setFamilies({"IBM Plex Mono", "Consolas", "Menlo", "Noto Sans Mono", "Liberation Mono"});
    f.setStyleHint(QFont::Monospace);
    f.setPointSizeF(pointSize);
    return f;
}

QString Theme::globalStylesheet() const {
    return QString(R"(
        /* ── Surfaces ───────────────────────────────────────────── */
        QWidget {
            font-family: %SANS%;
            font-size: 10pt;
            color: %TEXT_PRIMARY%;
            background: transparent;
        }
        QMainWindow, QDialog {
            background: %PAGE_BG%;
        }
        QStackedWidget > QWidget,
        QSplitter, QScrollArea, QScrollArea > QWidget > QWidget {
            background: %PAGE_BG%;
        }

        /* ── Group boxes — hairline panels with serif titles ────── */
        QGroupBox {
            font-family: %SANS%;
            font-size: 10pt;
            font-weight: 600;
            color: %TEXT_PRIMARY%;
            border: 1px solid %BORDER%;
            border-radius: 2px;
            margin-top: 18px;
            padding: 14px 10px 10px 10px;
            background: %PANEL_BG%;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 10px;
            padding: 0 8px;
            color: %ACCENT%;
            letter-spacing: 1px;
            text-transform: uppercase;
            font-size: 8.5pt;
            font-family: %SANS%;
            font-weight: 600;
            background: %PAGE_BG%;
        }
        QGroupBox QLabel,
        QFormLayout QLabel {
            color: %TEXT_SECONDARY%;
            background: transparent;
        }

        /* ── Inputs — flat with amber underline on focus ─────────── */
        QDoubleSpinBox, QSpinBox, QLineEdit, QDateEdit, QTextEdit, QComboBox {
            border: 1px solid %BORDER%;
            border-bottom: 1px solid %BORDER_STRONG%;
            border-radius: 0px;
            padding: 4px 8px;
            background: %INPUT_BG%;
            color: %TEXT_PRIMARY%;
            font-family: %MONO%;
            font-size: 9.5pt;
            selection-background-color: %ACCENT%;
            selection-color: %TEXT_ON_ACCENT%;
        }
        QComboBox { font-family: %SANS%; font-size: 9pt; padding: 4px 4px 4px 8px; }
        QTextBrowser { font-family: %SANS%; font-size: 10pt; }   /* for reading, not typing */
        QDoubleSpinBox::up-button, QDoubleSpinBox::down-button,
        QSpinBox::up-button,       QSpinBox::down-button {
            width: 0;
            border: none;
        }
        QDoubleSpinBox:focus, QSpinBox:focus, QLineEdit:focus,
        QDateEdit:focus, QTextEdit:focus, QComboBox:focus {
            border: 1px solid %BORDER%;
            border-bottom: 2px solid %ACCENT%;
            background: %INPUT_BG_FOCUS%;
            outline: none;
        }
        QDoubleSpinBox:disabled, QSpinBox:disabled, QLineEdit:disabled,
        QComboBox:disabled {
            color: %TEXT_DISABLED%;
            background: %SUNKEN_BG%;
            border-bottom: 1px solid %BORDER%;
        }
        QDoubleSpinBox:read-only, QSpinBox:read-only, QLineEdit:read-only {
            color: %TEXT_MUTED%;
            background: %SUNKEN_BG%;
        }
        QComboBox::drop-down { border: none; width: 18px; }
        QComboBox::down-arrow {
            image: url(:/ui/chevron-down.png);
            width: 10px;
            height: 10px;
            margin-right: 6px;
        }
        QComboBox QAbstractItemView {
            background: %PANEL_BG%;
            color: %TEXT_PRIMARY%;
            border: 1px solid %BORDER_STRONG%;
            selection-background-color: %ACCENT%;
            selection-color: %TEXT_ON_ACCENT%;
            outline: none;
        }

        /* ── Buttons — outline default, filled amber for primary ── */
        QPushButton {
            background: transparent;
            color: %TEXT_PRIMARY%;
            border: 1px solid %BORDER_STRONG%;
            border-radius: 0px;
            padding: 6px 18px;
            font-family: %SANS%;
            font-size: 9pt;
            font-weight: 500;
            letter-spacing: 0.5px;
        }
        QPushButton:hover   { border-color: %ACCENT%; color: %ACCENT_LIGHT%; }
        QPushButton:pressed { background: %ACCENT%; color: %TEXT_ON_ACCENT%; }
        QPushButton:disabled{ color: %TEXT_DISABLED%; border-color: %BORDER%; }
        QPushButton:default {
            background: %ACCENT%;
            color: %TEXT_ON_ACCENT%;
            border-color: %ACCENT%;
        }
        QPushButton:default:hover  { background: %ACCENT_HOVER%; border-color: %ACCENT_HOVER%; }
        QPushButton:default:pressed{ background: %ACCENT_PRESSED%; border-color: %ACCENT_PRESSED%; }

        /* ── Radio buttons, check boxes, sliders ────────────────── */
        QRadioButton, QCheckBox {
            color: %TEXT_SECONDARY%;
            font-family: %SANS%;
            font-size: 9pt;
            spacing: 6px;
            background: transparent;
        }
        QRadioButton:checked, QCheckBox:checked { color: %TEXT_PRIMARY%; }
        QRadioButton:disabled, QCheckBox:disabled { color: %TEXT_DISABLED%; }
        QRadioButton::indicator, QCheckBox::indicator {
            width: 11px;
            height: 11px;
            border: 1px solid %TEXT_MUTED%;
            background: %INPUT_BG%;
        }
        QRadioButton::indicator { border-radius: 6px; }
        QRadioButton::indicator:hover, QCheckBox::indicator:hover { border-color: %ACCENT%; }
        QRadioButton::indicator:checked {
            border-color: %ACCENT%;
            background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5,
                stop:0 %ACCENT%, stop:0.55 %ACCENT%, stop:0.65 %INPUT_BG%, stop:1 %INPUT_BG%);
        }
        QCheckBox::indicator:checked {
            border-color: %ACCENT%;
            background: %ACCENT%;
            image: url(:/ui/check.png);
        }
        QRadioButton::indicator:disabled, QCheckBox::indicator:disabled {
            border-color: %BORDER_STRONG%;
            background: %SUNKEN_BG%;
        }
        QRadioButton::indicator:checked:disabled {
            background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5,
                stop:0 %TEXT_DISABLED%, stop:0.55 %TEXT_DISABLED%, stop:0.65 %SUNKEN_BG%, stop:1 %SUNKEN_BG%);
        }
        QSlider::groove:horizontal { height: 3px; background: %BORDER_STRONG%; }
        QSlider::sub-page:horizontal { background: %ACCENT%; }
        QSlider::handle:horizontal {
            width: 9px;
            margin: -5px 0;
            background: %TEXT_SECONDARY%;
            border: none;
        }
        QSlider::handle:horizontal:hover { background: %ACCENT%; }
        QSlider::handle:horizontal:disabled,
        QSlider::sub-page:horizontal:disabled { background: %TEXT_DISABLED%; }

        /* ── Tabs ───────────────────────────────────────────────── */
        QTabWidget::pane {
            border: 1px solid %BORDER%;
            background: %PANEL_BG%;
            top: -1px;
        }
        QTabBar::tab {
            background: %PAGE_BG%;
            color: %TEXT_MUTED%;
            border: none;
            border-bottom: 1px solid %BORDER%;
            padding: 8px 18px;
            font-family: %SANS%;
            font-size: 8.5pt;
            letter-spacing: 1px;
            text-transform: uppercase;
            min-width: 60px;
        }
        QTabBar::tab:hover    { color: %TEXT_PRIMARY%; }
        QTabBar::tab:disabled { color: %TEXT_DISABLED%; }
        QTabBar::tab:selected {
            color: %TEXT_PRIMARY%;
            background: %PANEL_BG%;
            border-bottom: 2px solid %ACCENT%;
        }

        /* ── Splitter handles ───────────────────────────────────── */
        QSplitter::handle {
            background: %PAGE_BG%;
            border: 0;
        }
        QSplitter::handle:horizontal { width: 2px; }
        QSplitter::handle:vertical   { height: 2px; }
        QSplitter::handle:hover { background: %ACCENT%; }

        /* ── List widgets ───────────────────────────────────────── */
        QListWidget {
            background: %SUNKEN_BG%;
            border: 1px solid %BORDER%;
            color: %TEXT_PRIMARY%;
            font-family: %MONO%;
            font-size: 9pt;
            padding: 4px;
            outline: 0;
        }
        QListWidget::item { padding: 6px 8px; border: none; }
        QListWidget::item:hover { background: %INPUT_BG%; }
        QListWidget::item:selected {
            background: %INPUT_BG%;
            color: %ACCENT_LIGHT%;
            border-left: 2px solid %ACCENT%;
        }

        /* ── Scrollbars ─────────────────────────────────────────── */
        QScrollBar:vertical, QScrollBar:horizontal {
            background: %PAGE_BG%;
            border: none;
            width: 8px;
            height: 8px;
        }
        QScrollBar::handle:vertical, QScrollBar::handle:horizontal {
            background: %BORDER_STRONG%;
            border-radius: 0;
            min-height: 28px;
            min-width: 28px;
        }
        QScrollBar::handle:vertical:hover,
        QScrollBar::handle:horizontal:hover { background: %ACCENT%; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

        /* ── Tree / list views (file dialog, model trees, etc.) ── */
        QTreeView, QListView, QColumnView {
            background: %SUNKEN_BG%;
            alternate-background-color: %PANEL_BG%;
            color: %TEXT_PRIMARY%;
            border: 1px solid %BORDER%;
            outline: 0;
            selection-background-color: %ACCENT%;
            selection-color: %TEXT_ON_ACCENT%;
        }
        QTreeView::item, QListView::item, QColumnView::item {
            padding: 4px 6px;
            border: none;
        }
        QTreeView::item:hover, QListView::item:hover, QColumnView::item:hover {
            background: %INPUT_BG%;
        }
        QTreeView::item:selected, QListView::item:selected, QColumnView::item:selected {
            background: %ACCENT%;
            color: %TEXT_ON_ACCENT%;
        }
        QTreeView::branch {
            background: %SUNKEN_BG%;
        }
        QTreeView::branch:selected {
            background: %ACCENT%;
        }

        /* ── Tables ─────────────────────────────────────────────── */
        QTableWidget, QTableView {
            background: %SUNKEN_BG%;
            gridline-color: %BORDER%;
            alternate-background-color: %PANEL_BG%;
            border: 1px solid %BORDER%;
            color: %TEXT_PRIMARY%;
            selection-background-color: %ACCENT%;
            selection-color: %TEXT_ON_ACCENT%;
        }
        QHeaderView::section {
            background: %PANEL_BG%;
            border: none;
            border-bottom: 1px solid %BORDER%;
            padding: 6px 10px;
            color: %ACCENT%;
            font-family: %SANS%;
            font-size: 8.5pt;
            font-weight: 600;
        }
        QTableCornerButton::section {
            background: %PANEL_BG%;
            border: none;
            border-bottom: 1px solid %BORDER%;
        }

        /* ── Wizard / status bar / menus ────────────────────────── */
        QWizard QLabel { color: %TEXT_PRIMARY%; }
        QStatusBar {
            background: %STATUSBAR_BG%;
            color: %TEXT_MUTED%;
            font-family: %MONO%;
            font-size: 8.5pt;
            border-top: 1px solid %BORDER%;
        }
        QMenuBar { background: %STATUSBAR_BG%; color: %TEXT_PRIMARY%; border-bottom: 1px solid %BORDER%; }
        QMenuBar::item { background: transparent; padding: 4px 12px; }
        QMenuBar::item:selected { background: %INPUT_BG%; color: %ACCENT%; }
        QMenu { background: %PANEL_BG%; color: %TEXT_PRIMARY%; border: 1px solid %BORDER_STRONG%; }
        QMenu::item:selected { background: %INPUT_BG%; color: %ACCENT%; }

        QToolTip {
            background: %INPUT_BG%;
            color: %TEXT_PRIMARY%;
            border: 1px solid %ACCENT%;
            padding: 4px 8px;
            font-family: %MONO%;
            font-size: 9pt;
        }

        /* ── Named structural panels (live theme switching) ─────── */
        QWidget#encLeftPanel     { background: %PAGE_BG%; }
        QWidget#encChambersPanel { background: %PAGE_BG%; border-top: 1px solid %BORDER%; }
        QWidget#encParamPanel    { background: %PAGE_BG%; border-top: 1px solid %BORDER%; }
        QTabBar#encPlotTabs::tab, QTabWidget#encParamTabs QTabBar::tab { border-bottom: 2px solid transparent; }
        QTabBar#encPlotTabs::tab:selected, QTabWidget#encParamTabs QTabBar::tab:selected {
            border-bottom: 2px solid %ACCENT%;
        }
        QTabWidget#encParamTabs::pane {
            border: none;
            border-top: 1px solid %BORDER%;
            background: %PAGE_BG%;
        }
        QTableWidget#driverTable {
            border: 1px solid %BORDER%;
            border-radius: 4px;
            background: %PANEL_BG%;
        }
        QTableWidget#driverTable::item {
            padding: 4px 8px;
            color: %TEXT_PRIMARY%;
            background: %PANEL_BG%;
        }
        QTableWidget#driverTable::item:selected {
            background: %ACCENT_HOVER%;
            color: %TEXT_ON_ACCENT%;
        }

        /* ── Text roles ─────────────────────────────────────────────
           One place decides how each KIND of text looks; widgets only say
           what a text is (see ui/uikit.h). Two faces, on purpose: sans for
           words, mono for numbers. */
        QLabel[role="section"] {
            color: %ACCENT%;
            font-family: %SANS%;
            font-size: 8pt;
            font-weight: 600;
            letter-spacing: 1.5px;
        }
        QLabel[role="column"] {
            color: %TEXT_PRIMARY%;
            font-family: %SANS%;
            font-size: 9pt;
            font-weight: 600;
        }
        QLabel[role="field"], QLabel#FormCaption {
            color: %TEXT_SECONDARY%;
            font-family: %SANS%;
            font-size: 9pt;
        }
        QLabel[role="field"]:disabled { color: %TEXT_DISABLED%; }
        QLabel[role="value"] {
            color: %TEXT_PRIMARY%;
            font-family: %MONO%;
            font-size: 10pt;
        }
        QLabel[role="key"] {
            color: %ACCENT_LIGHT%;
            font-family: %MONO%;
            font-size: 12.5pt;
        }
        QLabel[role="unit"] {
            color: %TEXT_MUTED%;
            font-family: %SANS%;
            font-size: 9pt;
        }
        QLabel[role="hint"] {
            color: %TEXT_MUTED%;
            font-family: %SANS%;
            font-size: 8.5pt;
        }
        QLabel[role="error"] { color: %STATUS_ERROR%; font-family: %SANS%; font-size: 8.5pt; }
        QLabel[role="warn"]  { color: %STATUS_WARN%;  font-family: %SANS%; font-size: 8.5pt; }
        QLabel[role="ok"]    { color: %STATUS_OK%;    font-family: %SANS%; font-size: 8.5pt; }

        QPushButton[role="quiet"] {
            padding: 3px 10px;
            font-size: 8.5pt;
            letter-spacing: 0px;
            border-color: %BORDER_STRONG%;
        }
        QPushButton[role="quiet"]:hover { border-color: %ACCENT%; }
        QPushButton[role="quiet"]:checked {
            border-color: %ACCENT%;
            color: %ACCENT_LIGHT%;
            background: %INPUT_BG%;
        }
        QPushButton[role="quiet"]:disabled { border-color: %BORDER%; }
        QPushButton[role="suggestion"] {
            background: %PANEL_BG%;
            border: 1px solid %BORDER%;
            padding: 0;
            text-align: left;
        }
        QPushButton[role="suggestion"]:hover { border-color: %ACCENT%; background: %INPUT_BG%; }
        QPushButton[role="suggestion"]:pressed { background: %INPUT_BG_FOCUS%; }
        QPushButton[role="suggestion"][applied="true"] { border-color: %ACCENT_PRESSED%; }

        /* Driver values that come from the database: readable, plainly not a
           field until they are unlocked. */
        QDoubleSpinBox[locked="true"] {
            color: %TEXT_PRIMARY%;
            background: transparent;
            border: 1px solid transparent;
            border-bottom: 1px solid %BORDER%;
        }
        QListWidget#encModelList { padding: 0; }
    )")
        .replace("%SANS%",           sansStack())
        .replace("%MONO%",           monoStack())
        .replace("%SERIF%",          serifStack())
        .replace("%PAGE_BG%",        hex(pageBg()))
        .replace("%PANEL_BG%",       hex(panelBg()))
        .replace("%SUNKEN_BG%",      hex(sunkenBg()))
        .replace("%INPUT_BG_FOCUS%", hex(inputBgFocus()))
        .replace("%INPUT_BG%",       hex(inputBg()))
        .replace("%STATUSBAR_BG%",   hex(statusBarBg()))
        .replace("%BORDER_STRONG%",  hex(borderStrong()))
        .replace("%BORDER%",         hex(border()))
        .replace("%TEXT_PRIMARY%",   hex(textPrimary()))
        .replace("%TEXT_SECONDARY%", hex(textSecondary()))
        .replace("%TEXT_DISABLED%",  hex(textDisabled()))
        .replace("%TEXT_MUTED%",     hex(textMuted()))
        .replace("%TEXT_UNIT%",      hex(textUnit()))
        .replace("%TEXT_ON_ACCENT%", hex(textOnAccent()))
        .replace("%STATUS_ERROR%",   hex(statusError()))
        .replace("%STATUS_WARN%",    hex(statusWarn()))
        .replace("%STATUS_OK%",      hex(statusOk()))
        .replace("%ACCENT_PRESSED%", hex(accentPressed()))
        .replace("%ACCENT_HOVER%",   hex(accentHover()))
        .replace("%ACCENT_LIGHT%",   hex(accentLight()))
        .replace("%ACCENT%",         hex(accent()));
}

void Theme::applyToApplication(QApplication *app) {
    if (app) app->setStyleSheet(globalStylesheet());
}

QString themed(const QString &qss) {
    const Theme &t = Theme::instance();
    QString s = qss;
    s.replace("%page%",       hex(t.pageBg()))
     .replace("%panel%",      hex(t.panelBg()))
     .replace("%sunken%",     hex(t.sunkenBg()))
     .replace("%inputFocus%", hex(t.inputBgFocus()))
     .replace("%input%",      hex(t.inputBg()))
     .replace("%statusbar%",  hex(t.statusBarBg()))
     .replace("%border2%",    hex(t.borderStrong()))
     .replace("%border%",     hex(t.border()))
     .replace("%grid%",       hex(t.gridLine()))
     .replace("%text2%",      hex(t.textSecondary()))
     .replace("%text%",       hex(t.textPrimary()))
     .replace("%muted%",      hex(t.textMuted()))
     .replace("%disabled%",   hex(t.textDisabled()))
     .replace("%unit%",       hex(t.textUnit()))
     .replace("%onAccent%",   hex(t.textOnAccent()))
     .replace("%accentHov%",  hex(t.accentHover()))
     .replace("%accentLt%",   hex(t.accentLight()))
     .replace("%accentPr%",   hex(t.accentPressed()))
     .replace("%accent%",     hex(t.accent()))
     .replace("%error%",      hex(t.statusError()))
     .replace("%warn%",       hex(t.statusWarn()))
     .replace("%ok%",         hex(t.statusOk()))
     .replace("%sans%",       Theme::sansStack())
     .replace("%mono%",       Theme::monoStack())
     .replace("%serif%",      Theme::serifStack());
    // Older call sites spell the house fonts out; give them the same stacks.
    s.replace("'IBM Plex Mono',monospace", Theme::monoStack())
     .replace("'IBM Plex Sans',sans-serif", Theme::sansStack())
     .replace("'IBM Plex Serif',serif", Theme::serifStack());
    return s;
}
