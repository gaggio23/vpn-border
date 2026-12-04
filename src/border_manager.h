#pragma once

#include "config.h"

#include <QElapsedTimer>
#include <QObject>
#include <array>
#include <map>
#include <memory>

class BorderSurface;
class QScreen;
class QTimer;

bool waylandSupportsLayerShell();

class BorderManager final : public QObject {
public:
    explicit BorderManager(Appearance appearance);
    ~BorderManager() override;
    void setVisible(bool visible);

private:
    struct Edge {
        std::unique_ptr<BorderSurface> surface;
        std::unique_ptr<QTimer> retry;
        QElapsedTimer opened;
        std::size_t dismissals = 0;
    };
    using Edges = std::array<Edge, 4>;

    void addScreen(QScreen *screen);
    void updateScreen(QScreen *screen);
    int thicknessFor(QScreen *screen) const;
    void openEdge(QScreen *screen, std::size_t index, Edge &edge, int thickness);
    void edgeDismissed(QScreen *screen, std::size_t index, BorderSurface *surface);

    Appearance m_appearance;
    std::map<QScreen *, Edges> m_screens;
    bool m_visible = false;
};
