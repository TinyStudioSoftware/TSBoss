#include "diagrams/diagramview.h"
#include "theme.h"
#include <QPainter>

DiagramView::DiagramView(QWidget *parent) : QWidget(parent)
{
    setMinimumHeight(120);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent);
    connect(&Theme::instance(), &Theme::themeChanged, this, [this]{ update(); });
}

void DiagramView::setDraw(std::function<void(DiagramPainter &)> fn)
{
    m_draw = std::move(fn);
    update();
}

void DiagramView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    paintInto(p, rect());
}

QImage DiagramView::renderToImage(const QSize &size) const
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    paintInto(p, QRect(QPoint(0, 0), size));
    return img;
}

void DiagramView::paintInto(QPainter &p, const QRect &area) const
{
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(area, Theme::instance().sunkenBg());
    if (!m_draw) return;
    const QRectF content = QRectF(area).adjusted(10, 10, -10, -10);
    DiagramPainter d(p, content);
    m_draw(d);
}
