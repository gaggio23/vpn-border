#include "border_surface.h"

#include <LayerShellQt/Window>
#include <QBackingStore>
#include <QCloseEvent>
#include <QEvent>
#include <QPainter>
#include <QScreen>
#include <QSurfaceFormat>
#include <algorithm>

using LayerWindow = LayerShellQt::Window;

BorderSurface::BorderSurface(QScreen *screen, Qt::Edge edge, QColor color, int thickness)
    : QWindow(screen), m_edge(edge), m_color(color), m_layer(LayerWindow::get(this))
{
    // Qt Wayland sends a wl_region with no rectangles for WindowTransparentForInput.
    setFlags(Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus
             | Qt::WindowTransparentForInput);
    setSurfaceType(QSurface::RasterSurface);
    QSurfaceFormat format = requestedFormat();
    format.setAlphaBufferSize(8);
    setFormat(format);

    m_layer->setScreen(screen);
    m_layer->setScope(QStringLiteral("vpn-border"));
    m_layer->setLayer(LayerWindow::LayerOverlay);
    m_layer->setExclusiveZone(-1);
    m_layer->setKeyboardInteractivity(LayerWindow::KeyboardInteractivityNone);
    m_layer->setActivateOnShow(false);

    using enum LayerWindow::Anchor;
    switch (edge) {
    case Qt::TopEdge: m_layer->setAnchors({AnchorTop, AnchorLeft, AnchorRight}); break;
    case Qt::BottomEdge: m_layer->setAnchors({AnchorBottom, AnchorLeft, AnchorRight}); break;
    case Qt::LeftEdge: m_layer->setAnchors({AnchorLeft, AnchorTop, AnchorBottom}); break;
    case Qt::RightEdge: m_layer->setAnchors({AnchorRight, AnchorTop, AnchorBottom}); break;
    }
    setThickness(thickness);
}

BorderSurface::~BorderSurface() = default;

void BorderSurface::setThickness(int thickness)
{
    if (m_thickness == thickness)
        return;
    m_thickness = thickness;

    // At a mixed-scale seam KWin can assign a one-pixel surface to either output
    // as it snaps the geometry. Keep its center farther inside its output and
    // paint only the outer pixel. LayerShellQt handles the stretched dimension.
    const int extent = std::max(2, thickness);
    m_layer->setDesiredSize(QSize(extent, extent));
    // Full-width top and bottom strips own the corners at every opacity.
    if (m_edge == Qt::LeftEdge || m_edge == Qt::RightEdge)
        m_layer->setMargins(QMargins(0, thickness, 0, thickness));
    if (isExposed())
        requestUpdate();
}

bool BorderSurface::event(QEvent *event)
{
    if (event->type() == QEvent::UpdateRequest) {
        render();
        return true;
    }
    if (event->type() == QEvent::DevicePixelRatioChange && isExposed())
        requestUpdate();
    return QWindow::event(event);
}

void BorderSurface::exposeEvent(QExposeEvent *)
{
    // Qt Wayland can deliver exposes synchronously inside a scale event.
    if (isExposed())
        requestUpdate();
}

void BorderSurface::resizeEvent(QResizeEvent *)
{
    if (isExposed())
        requestUpdate();
}

void BorderSurface::closeEvent(QCloseEvent *event)
{
    QWindow::closeEvent(event);
    if (event->isAccepted() && isVisible())
        emit dismissed();
}

void BorderSurface::render()
{
    if (!isExposed() || size().isEmpty())
        return;

    if (!m_backing)
        m_backing = std::make_unique<QBackingStore>(this);
    // QBackingStore converts logical sizes and coordinates to native pixels.
    m_backing->resize(size());
    const QRect area(QPoint(), size());
    m_backing->beginPaint(area);
    bool painted = false;
    {
        QPainter painter(m_backing->paintDevice());
        if (painter.isActive()) {
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            QRect strip = area;
            switch (m_edge) {
            case Qt::TopEdge: strip.setHeight(std::min(area.height(), m_thickness)); break;
            case Qt::BottomEdge: strip.setTop(std::max(area.top(), area.bottom() - m_thickness + 1)); break;
            case Qt::LeftEdge: strip.setWidth(std::min(area.width(), m_thickness)); break;
            case Qt::RightEdge: strip.setLeft(std::max(area.left(), area.right() - m_thickness + 1)); break;
            }
            if (strip != area)
                painter.fillRect(area, Qt::transparent);
            painter.fillRect(strip, m_color);
            painted = true;
        }
    }
    m_backing->endPaint();
    if (painted)
        m_backing->flush(area);
    else
        qWarning() << "Could not paint a border edge on" << screen()->name();
}
