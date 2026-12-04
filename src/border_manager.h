#pragma once

#include "config.h"

#include <QObject>
#include <array>
#include <map>
#include <memory>

class BorderSurface;
class QScreen;

bool waylandSupportsLayerShell();

class BorderManager final : public QObject {
public:
    explicit BorderManager(Appearance appearance);
    ~BorderManager() override;
    void setVisible(bool visible);

private:
    using Edges = std::array<std::unique_ptr<BorderSurface>, 4>;

    void addScreen(QScreen *screen);
    void updateScreen(QScreen *screen);

    Appearance m_appearance;
    std::map<QScreen *, Edges> m_screens;
    bool m_visible = false;
};
