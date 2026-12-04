#include "border_surface.h"

#include <LayerShellQt/Window>
#include <QBackingStore>
#include <QCloseEvent>
#include <QEvent>
#include <QPainter>
#include <QScreen>
#include <QSurfaceFormat>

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
    // LayerShellQt sends zero along the stretched axis so the compositor sizes it.
    m_layer->setDesiredSize(QSize(thickness, thickness));
    // Full-width top and bottom strips own the corners at every opacity.
    if (m_edge == Qt::LeftEdge || m_edge == Qt::RightEdge)
        m_layer->setMargins(QMargins(0, thickness, 0, thickness));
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
    render();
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
            painter.fillRect(area, m_color);
            painted = true;
        }
    }
    m_backing->endPaint();
    if (painted)
        m_backing->flush(area);
    else
        qWarning() << "Could not paint a border edge on" << screen()->name();
}
