#include "border_manager.h"
#include "border_surface.h"

#include <QGuiApplication>
#include <QScreen>
#include <algorithm>
#include <cstring>
#include <wayland-client.h>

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
    if (visible && m_appearance.opacity > 0) {
        const auto screens = QGuiApplication::screens();
        for (auto *screen : screens)
            addScreen(screen);
    } else {
        for (const auto &[screen, edges] : m_screens)
            screen->disconnect(this);
        m_screens.clear();
    }
}

void BorderManager::addScreen(QScreen *screen)
{
    if (!m_visible || m_appearance.opacity == 0 || m_screens.contains(screen))
        return;
    const auto *wayland = screen->nativeInterface<QNativeInterface::QWaylandScreen>();
    if (!wayland || !wayland->output()) // Qt can expose a placeholder when no outputs exist.
        return;

    m_screens.try_emplace(screen);
    connect(screen, &QScreen::geometryChanged, this, [this, screen] { updateScreen(screen); });
    updateScreen(screen);
}

void BorderManager::updateScreen(QScreen *screen)
{
    auto &surfaces = m_screens.at(screen);
    const auto size = screen->size();
    const int limit = (std::min(size.width(), size.height()) - 1) / 2;
    if (limit < 1) {
        qWarning() << "Output is too small for four border edges:" << screen->name();
        surfaces = {};
        return;
    }

    const int thickness = std::min(m_appearance.thickness, limit);
    auto color = m_appearance.color;
    color.setAlphaF(m_appearance.opacity);
    static constexpr std::array edges{Qt::TopEdge, Qt::BottomEdge, Qt::LeftEdge, Qt::RightEdge};
    for (std::size_t i = 0; i < edges.size(); ++i) {
        auto &surface = surfaces[i];
        if (!surface || !surface->isVisible()) {
            surface = std::make_unique<BorderSurface>(screen, edges[i], color, thickness);
            surface->show();
        } else {
            surface->setThickness(thickness);
        }
    }
}
