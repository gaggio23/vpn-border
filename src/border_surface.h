#pragma once

#include <QColor>
#include <QWindow>
#include <memory>

class QBackingStore;
namespace LayerShellQt { class Window; }

class BorderSurface final : public QWindow {
    Q_OBJECT

public:
    BorderSurface(QScreen *screen, Qt::Edge edge, QColor color, int thickness);
    ~BorderSurface() override;
    void setThickness(int thickness);

signals:
    void dismissed();

protected:
    bool event(QEvent *event) override;
    void exposeEvent(QExposeEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void render();

    Qt::Edge m_edge;
    QColor m_color;
    int m_thickness = 0;
    LayerShellQt::Window *m_layer;
    std::unique_ptr<QBackingStore> m_backing;
};
