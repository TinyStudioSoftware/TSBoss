#pragma once
#include <QGridLayout>
#include <QLabel>
#include <QList>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>
#include <QWidget>
#include <initializer_list>

// ─────────────────────────────────────────────────────────────────
//  uikit – the pieces every parameter panel is built from, so that the
//  panels share one set of measurements and one set of text roles. How a
//  role looks is decided in Theme::globalStylesheet(), not here.
// ─────────────────────────────────────────────────────────────────
namespace ui {

// Measurements [px]
inline constexpr int kFieldH   = 26;    ///< every input and drop-down
inline constexpr int kFieldW   = 106;   ///< one field column
inline constexpr int kRowGap   = 5;     ///< between rows of a form
inline constexpr int kColGap   = 8;     ///< between field columns
inline constexpr int kLabelGap = 10;    ///< between a label and its field
inline constexpr int kGroupGap = 24;    ///< between groups side by side
inline constexpr int kPad      = 12;    ///< panel margin
inline constexpr int kSpan2W   = 2 * kFieldW + kColGap;   ///< a field across both columns

inline void setRole(QWidget *w, const char *role)
{
    if (w->property("role").toString() == QLatin1String(role)) return;
    w->setProperty("role", role);
    w->style()->unpolish(w);          // property selectors are matched on polish
    w->style()->polish(w);
}

inline QLabel *text(const QString &s, const char *role)
{
    auto *l = new QLabel(s);
    l->setProperty("role", role);
    return l;
}
inline QLabel *section(const QString &s) { return text(s.toUpper(), "section"); }
inline QLabel *hint(const QString &s = {})
{
    auto *l = text(s, "hint");
    l->setWordWrap(true);
    return l;
}

/// f_s, Q_ts, V_as … as real subscripts. (The Unicode subscript letters are
/// missing from most fonts and came out at random sizes and heights.)
inline QString sym(const QString &base, const QString &sub)
{
    return QStringLiteral("%1<sub>%2</sub>").arg(base, sub);
}

/// A label / field grid: one label column, then field columns whose left and
/// right edges line up from the first row to the last. A row disappears,
/// label included, as soon as none of its fields is meant to be seen.
class FormGrid : public QWidget
{
public:
    explicit FormGrid(int fieldCols = 1, int fieldW = kFieldW, QWidget *parent = nullptr)
        : QWidget(parent), m_cols(fieldCols), m_fieldW(fieldW)
    {
        m_g = new QGridLayout(this);
        m_g->setContentsMargins(0, 0, 0, 0);
        m_g->setHorizontalSpacing(kColGap);
        m_g->setVerticalSpacing(kRowGap);
        m_g->setColumnStretch(fieldCols + 1, 1);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    }

    /// One field per column (nullptr leaves the cell empty).
    QLabel *row(const QString &label, std::initializer_list<QWidget *> fields,
                const QString &tip = {})
    {
        QLabel *l = addLabel(label, tip);
        int c = 1;
        for (QWidget *f : fields) { if (f) place(f, c, 1, tip); ++c; }
        ++m_r;
        return l;
    }
    /// One field across every column.
    QLabel *wide(const QString &label, QWidget *field, const QString &tip = {})
    {
        QLabel *l = addLabel(label, tip);
        place(field, 1, m_cols, tip);
        ++m_r;
        return l;
    }
    /// A widget across the whole grid, label column included.
    void full(QWidget *w)
    {
        m_g->addWidget(w, m_r, 0, 1, m_cols + 1);
        m_rows.append(Row{nullptr, {w}});
        ++m_r;
    }

    void setFieldVisible(QWidget *field, bool on)
    {
        field->setVisible(on);
        for (const Row &r : m_rows)
            if (r.label && r.fields.contains(field)) syncRow(r);
    }
    void setFieldsVisible(std::initializer_list<QWidget *> fields, bool on)
    { for (QWidget *f : fields) if (f) setFieldVisible(f, on); }

    /// Exchange the two field columns (fields given per column only).
    void setSwapped(bool on)
    {
        if (on == m_swapped) return;
        m_swapped = on;
        for (const Cell &c : m_cells) m_g->removeWidget(c.w);
        for (const Cell &c : m_cells)
            m_g->addWidget(c.w, c.row, on ? 3 - c.col : c.col, Qt::AlignLeft | Qt::AlignVCenter);
    }

private:
    struct Row { QLabel *label; QList<QWidget *> fields; };
    struct Cell { QWidget *w; int row, col; };

    QLabel *addLabel(const QString &label, const QString &tip)
    {
        auto *l = text(label, "field");
        l->setToolTip(tip);
        l->setContentsMargins(0, 0, kLabelGap - kColGap, 0);
        m_g->addWidget(l, m_r, 0, Qt::AlignLeft | Qt::AlignVCenter);
        m_rows.append(Row{l, {}});
        return l;
    }
    void place(QWidget *f, int col, int span, const QString &tip)
    {
        if (!tip.isEmpty() && f->toolTip().isEmpty()) f->setToolTip(tip);
        const bool readout = qobject_cast<QLabel *>(f) != nullptr;
        if (!readout) f->setFixedWidth(span * m_fieldW + (span - 1) * kColGap);
        m_g->addWidget(f, m_r, col, 1, span, Qt::AlignLeft | Qt::AlignVCenter);
        if (span == 1 && m_cols == 2) m_cells.append(Cell{f, m_r, col});
        m_rows.last().fields.append(f);
    }
    static void syncRow(const Row &r)
    {
        bool any = false;
        for (QWidget *f : r.fields) any = any || !f->isHidden();
        r.label->setVisible(any);
    }

    QGridLayout *m_g;
    QList<Row>   m_rows;
    QList<Cell>  m_cells;
    int          m_cols, m_fieldW, m_r = 0;
    bool         m_swapped = false;
};

/// A titled block: section heading on top, content below, packed upwards.
inline QWidget *group(const QString &title, std::initializer_list<QWidget *> content,
                      QLabel **titleOut = nullptr)
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(kRowGap + 1);
    auto *t = section(title);
    if (titleOut) *titleOut = t;
    v->addWidget(t);
    for (QWidget *c : content) v->addWidget(c, 0, Qt::AlignLeft);
    v->addStretch();
    w->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    return w;
}

/// A button that says what it is for, what it would set, and its name.
class SuggestionButton : public QPushButton
{
public:
    explicit SuggestionButton(QWidget *parent = nullptr) : QPushButton(parent)
    {
        setProperty("role", "suggestion");
        setCursor(Qt::PointingHandCursor);
        auto *g = new QGridLayout(this);
        g->setContentsMargins(10, 6, 10, 7);
        g->setHorizontalSpacing(10);
        g->setVerticalSpacing(1);
        m_goal = ui::text({}, "column"); m_result = ui::text({}, "value"); m_name = hint();
        for (QLabel *l : {m_goal, m_result, m_name})
            l->setAttribute(Qt::WA_TransparentForMouseEvents);
        g->addWidget(m_goal,   0, 0);
        g->addWidget(m_result, 0, 1, Qt::AlignRight);
        g->addWidget(m_name,   1, 0, 1, 2);
        g->setColumnStretch(0, 1);
        setFixedWidth(kSpan2W + 16);
    }
    void show(const QString &goal, const QString &result, const QString &name,
              bool applied, bool possible)
    {
        m_goal->setText(goal);
        m_result->setText(result);
        m_name->setText(applied ? name + QStringLiteral("  ·  in use") : name);
        setEnabled(possible);
        m_goal->setEnabled(possible);
        if (property("applied").toBool() != applied) {
            setProperty("applied", applied);
            style()->unpolish(this);
            style()->polish(this);
        }
        setAccessibleName(goal + QStringLiteral(": ") + result);
    }
    QString resultText() const { return m_result->text(); }
    QString nameText() const { return m_name->text(); }
    QSize sizeHint() const override { return layout()->sizeHint(); }
    bool hasHeightForWidth() const override { return true; }
    int  heightForWidth(int w) const override { return layout()->heightForWidth(w); }

private:
    QLabel *m_goal, *m_result, *m_name;
};

} // namespace ui
