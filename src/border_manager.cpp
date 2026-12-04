#include "border_manager.h"
#include "border_surface.h"

#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QTimer>
#include <algorithm>
#include <cstring>
#include <wayland-client.h>

namespace {
constexpr std::array edges{Qt::TopEdge, Qt::BottomEdge, Qt::LeftEdge, Qt::RightEdge};
constexpr std::array reopenDelaysMs{100, 500, 2000, 5000, 10000, 20000, 40000, 60000};
constexpr std::size_t rapidReopenAttempts = 3;
constexpr int stableSurfaceMs = 10000;
}

bool waylandSupportsLayerShell()
{
    const auto *wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!wayland)
        return false;

    // Prevent LayerShellQt from falling back to ordinary windows on an unsupported compositor.
    auto *display = wayland->display();
    if (!display)
        return false;
    const auto destroyRegistry = [](wl_registry *registry) { wl_registry_destroy(registry); };
    const std::unique_ptr<wl_registry, decltype(destroyRegistry)> registry(
        wl_display_get_registry(display), destroyRegistry);
    if (!registry)
        return false;

    bool supported = false;
    static constexpr wl_registry_listener listener{
        [](void *data, wl_registry *, uint32_t, const char *interface, uint32_t) {
            if (std::strcmp(interface, "zwlr_layer_shell_v1") == 0)
                *static_cast<bool *>(data) = true;
        },
        [](void *, wl_registry *, uint32_t) {},
    };
    wl_registry_add_listener(registry.get(), &listener, &supported);
    return wl_display_roundtrip(display) >= 0 && supported;
}

BorderManager::BorderManager(Appearance appearance) : m_appearance(appearance)
{
    connect(qGuiApp, &QGuiApplication::screenAdded, this, &BorderManager::addScreen);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *screen) {
        // Remove the windows before Qt can move them to another screen.
        screen->disconnect(this);
        m_screens.erase(screen);
    });
}

BorderManager::~BorderManager() = default;

void BorderManager::setVisible(bool visible)
{
    if (m_visible == visible)
        return;

    m_visible = visible;
    if (visible) {
        const auto screens = QGuiApplication::screens();
        for (auto *screen : screens)
            addScreen(screen);
    } else {
        for (const auto &[screen, surfaces] : m_screens)
            screen->disconnect(this);
        m_screens.clear();
    }
}

void BorderManager::addScreen(QScreen *screen)
{
    if (!m_visible || m_screens.contains(screen))
        return;
    const auto *wayland = screen->nativeInterface<QNativeInterface::QWaylandScreen>();
    // On Wayland, Qt can expose a placeholder when no outputs exist.
    if (qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() && (!wayland || !wayland->output()))
        return;

    m_screens.try_emplace(screen);
    connect(screen, &QScreen::geometryChanged, this, [this, screen] { updateScreen(screen); });
    updateScreen(screen);
}

void BorderManager::updateScreen(QScreen *screen)
{
    auto &surfaces = m_screens.at(screen);
    const int thickness = thicknessFor(screen);
    if (thickness < 1) {
        qWarning() << "Output is too small for four border edges:" << screen->name();
        surfaces = {};
        return;
    }

    for (std::size_t i = 0; i < edges.size(); ++i) {
        auto &edge = surfaces[i];
        if (!edge.surface) {
            if (!edge.retry || !edge.retry->isActive())
                openEdge(screen, i, edge, thickness);
        } else if (edge.surface->isVisible()) {
            edge.surface->setThickness(thickness);
        }
    }
}

int BorderManager::thicknessFor(QScreen *screen) const
{
    const auto size = screen->size();
    const int limit = (std::min(size.width(), size.height()) - 1) / 2;
    return std::min(m_appearance.thickness, limit);
}

void BorderManager::openEdge(QScreen *screen, std::size_t index, Edge &edge, int thickness)
{
    auto color = m_appearance.color;
    color.setAlphaF(m_appearance.opacity);
    edge.surface = std::make_unique<BorderSurface>(screen, edges[index], color, thickness);
    const QPointer<BorderSurface> surface(edge.surface.get());
    // Let QWindow finish closing before releasing the dismissed window and backing store.
    connect(surface, &BorderSurface::dismissed, this, [this, screen, index, surface] {
        if (surface)
            edgeDismissed(screen, index, surface);
    }, Qt::QueuedConnection);
    edge.opened.start();
    edge.surface->show();
}

void BorderManager::edgeDismissed(QScreen *screen, std::size_t index, BorderSurface *surface)
{
    const auto output = m_screens.find(screen);
    if (!m_visible || output == m_screens.end())
        return;
    auto &edge = output->second[index];
    if (edge.surface.get() != surface || surface->isVisible())
        return;

    if (edge.opened.hasExpired(stableSurfaceMs))
        edge.dismissals = 0;
    if (edge.dismissals == rapidReopenAttempts)
        qWarning() << "Compositor repeatedly dismissed a border edge. Retrying with backoff.";
    const int delay = reopenDelaysMs[edge.dismissals];
    edge.dismissals = std::min(edge.dismissals + 1, reopenDelaysMs.size() - 1);
    edge.surface.reset();

    if (!edge.retry) {
        edge.retry = std::make_unique<QTimer>(this);
        edge.retry->setSingleShot(true);
        // The timer is owned by this edge, so clearing the output or border cancels it.
        connect(edge.retry.get(), &QTimer::timeout, this, [this, screen, index, &edge] {
            const int thickness = thicknessFor(screen);
            if (!edge.surface && thickness > 0)
                openEdge(screen, index, edge, thickness);
        });
    }
    edge.retry->start(delay);
}
