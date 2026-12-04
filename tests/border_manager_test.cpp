#include "border_manager.h"
#include "border_surface.h"

#include <LayerShellQt/Window>
#include <QPointer>
#include <QtTest>

namespace {
using LayerWindow = LayerShellQt::Window;

QList<BorderSurface *> visibleEdges()
{
    QList<BorderSurface *> edges;
    for (auto *window : QGuiApplication::allWindows()) {
        if (auto *edge = qobject_cast<BorderSurface *>(window); edge && edge->isVisible())
            edges.append(edge);
    }
    return edges;
}

BorderSurface *topEdge()
{
    const LayerWindow::Anchors top{LayerWindow::AnchorTop, LayerWindow::AnchorLeft, LayerWindow::AnchorRight};
    for (auto *edge : visibleEdges()) {
        if (LayerWindow::get(edge)->anchors() == top)
            return edge;
    }
    return nullptr;
}
}

class BorderManagerTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QGuiApplication::setQuitOnLastWindowClosed(false);
    }

    void restoresOnlyTheClosedEdgeAfterTheCloseEvent()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        QCOMPARE(visibleEdges().size(), 4);
        const QPointer<BorderSurface> original(topEdge());
        QVERIFY(original);
        auto others = visibleEdges();
        others.removeOne(original);

        // LayerShellQt calls QWindow::close() in its layer-surface closed handler.
        QVERIFY(original->close());
        QVERIFY(original); // The manager must not delete it from closeEvent.
        QCOMPARE(visibleEdges().size(), 3);
        QTRY_COMPARE(visibleEdges().size(), 4);
        QVERIFY(original.isNull());
        QVERIFY(topEdge());
        for (auto *edge : others)
            QVERIFY(visibleEdges().contains(edge));
    }

    void dropsQueuedWorkOnHideShowAndShutdown()
    {
        {
            BorderManager manager(Appearance{});
            manager.setVisible(true);
            auto *edge = topEdge();
            QVERIFY(edge);
            QVERIFY(edge->close());
            manager.setVisible(false);
            manager.setVisible(true);
            const QPointer<BorderSurface> newEdge(topEdge());
            QVERIFY(newEdge);
            QTest::qWait(250);
            QCOMPARE(newEdge, topEdge());
            QVERIFY(newEdge);
            QVERIFY(newEdge->close());
        }
        QTest::qWait(250);
        QVERIFY(visibleEdges().isEmpty());
    }

    void stopsRecreatingAfterRepeatedDismissals()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        for (int i = 0; i < 3; ++i) {
            auto *edge = topEdge();
            QVERIFY(edge);
            QVERIFY(edge->close());
            QCOMPARE(visibleEdges().size(), 3);
            QTRY_COMPARE(visibleEdges().size(), 4);
        }

        QTest::ignoreMessage(QtWarningMsg, "Compositor repeatedly dismissed a border edge. Waiting for an output or visibility change.");
        const QPointer<BorderSurface> last(topEdge());
        QVERIFY(last);
        QVERIFY(last->close());
        QTRY_VERIFY(last.isNull());
        QTest::qWait(250);
        QCOMPARE(visibleEdges().size(), 3);
        manager.setVisible(false);
        manager.setVisible(true);
        QCOMPARE(visibleEdges().size(), 4);
    }

    void dropsQueuedWorkWhenTheOutputIsRemoved()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        auto *edge = topEdge();
        QVERIFY(edge);
        auto *screen = edge->screen();
        QVERIFY(edge->close());
        qGuiApp->screenRemoved(screen);
        QTest::qWait(250);
        QVERIFY(visibleEdges().isEmpty());
    }
};

QTEST_MAIN(BorderManagerTest)
#include "border_manager_test.moc"
