#include "border_manager.h"
#include "border_surface.h"

#include <LayerShellQt/Window>
#include <QPointer>
#include <QScreen>
#include <QTimer>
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

BorderSurface *horizontalEdge(LayerWindow::Anchor side)
{
    const LayerWindow::Anchors anchors{side, LayerWindow::AnchorLeft, LayerWindow::AnchorRight};
    for (auto *edge : visibleEdges()) {
        if (LayerWindow::get(edge)->anchors() == anchors)
            return edge;
    }
    return nullptr;
}

BorderSurface *topEdge()
{
    return horizontalEdge(LayerWindow::AnchorTop);
}

QList<QTimer *> activeRetries(const BorderManager &manager)
{
    auto timers = manager.findChildren<QTimer *>(Qt::FindDirectChildrenOnly);
    timers.removeIf([](const QTimer *timer) { return !timer->isActive(); });
    return timers;
}

bool dismiss(BorderManager &manager, BorderSurface *edge)
{
    if (!edge || !edge->close())
        return false;
    QCoreApplication::sendPostedEvents(&manager, QEvent::MetaCall);
    return true;
}

bool beginSlowRecovery(BorderManager &manager)
{
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (!dismiss(manager, topEdge()) || !QTest::qWaitFor([] { return topEdge() != nullptr; }, 3500))
            return false;
    }

    QTest::ignoreMessage(QtWarningMsg, "Compositor repeatedly dismissed a border edge. Retrying with backoff.");
    return dismiss(manager, topEdge());
}
}

class BorderManagerTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QGuiApplication::setQuitOnLastWindowClosed(false);
    }

    void paintsOnlyTheConfiguredOuterPixels_data()
    {
        QTest::addColumn<Qt::Edge>("side");
        QTest::addColumn<int>("thickness");
        for (const auto side : {Qt::TopEdge, Qt::BottomEdge, Qt::LeftEdge, Qt::RightEdge}) {
            for (const int thickness : {1, 2, 3})
                QTest::addRow("edge %d, thickness %d", int(side), thickness) << side << thickness;
        }
    }

    void paintsOnlyTheConfiguredOuterPixels()
    {
        QFETCH(Qt::Edge, side);
        QFETCH(int, thickness);
        // Inspect only this test window's backing image on Qt's offscreen platform.
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("offscreen"));
        auto *screen = QGuiApplication::primaryScreen();
        const QColor color(255, 183, 77);
        BorderSurface surface(screen, side, color, thickness);
        const int extent = thickness == 1 ? 2 : thickness;
        QCOMPARE(LayerWindow::get(&surface)->desiredSize(), QSize(extent, extent));
        const bool horizontal = side == Qt::TopEdge || side == Qt::BottomEdge;
        const bool reverse = side == Qt::BottomEdge || side == Qt::RightEdge;
        const QSize size = horizontal ? QSize(12, extent) : QSize(extent, 12);
        surface.resize(size);
        surface.show();

        QImage image;
        QTRY_VERIFY(([&] {
            image = screen->grabWindow(surface.winId()).toImage();
            return !image.isNull();
        })());
        QCOMPARE(image.size(), size);
        for (int depth = 0; depth < extent; ++depth) {
            const int coordinate = reverse ? extent - depth - 1 : depth;
            const QColor pixel = horizontal ? image.pixelColor(6, coordinate) : image.pixelColor(coordinate, 6);
            if (depth < thickness)
                QCOMPARE(pixel, color);
            else
                QCOMPARE(pixel.alpha(), 0);
        }
    }

    void restoresOnlyTheClosedEdgeAfterTheCloseEvent()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        QCOMPARE(visibleEdges().size(), 4);
        QVERIFY(activeRetries(manager).isEmpty());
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
        QVERIFY(activeRetries(manager).isEmpty());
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

    void restoresAfterTheRapidRetryBudget()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        QVERIFY(beginSlowRecovery(manager));
        QCOMPARE(visibleEdges().size(), 3);
        const auto retries = activeRetries(manager);
        QCOMPARE(retries.size(), 1);
        QCOMPARE(retries.front()->interval(), 5000);

        QTRY_COMPARE_WITH_TIMEOUT(visibleEdges().size(), 4, 6500);
        const QPointer<BorderSurface> restored(topEdge());
        QVERIFY(restored);
        QTest::qWait(250);
        QCOMPARE(restored, topEdge());
        QVERIFY(activeRetries(manager).isEmpty());
    }

    void backsOffDuringPersistentRejection()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        QVERIFY(beginSlowRecovery(manager));
        QTest::qWait(250);
        QVERIFY(!topEdge());

        for (const int delay : {5000, 10000, 20000, 40000, 60000, 60000}) {
            const auto retries = activeRetries(manager);
            QCOMPARE(retries.size(), 1);
            auto *retry = retries.front();
            QCOMPARE(retry->interval(), delay);
            QVERIFY(retry->isSingleShot());

            // Advance this checked timer without waiting through the full backoff.
            retry->start(0);
            QTRY_VERIFY(topEdge());
            QVERIFY(dismiss(manager, topEdge()));
        }
    }

    void cancelsSlowRecoveryOnTeardown_data()
    {
        QTest::addColumn<QString>("action");
        QTest::newRow("VPN disconnected") << QStringLiteral("hide");
        QTest::newRow("output removed") << QStringLiteral("remove");
        QTest::newRow("application shutdown") << QStringLiteral("shutdown");
    }

    void cancelsSlowRecoveryOnTeardown()
    {
        QFETCH(QString, action);
        auto manager = std::make_unique<BorderManager>(Appearance{});
        manager->setVisible(true);
        QVERIFY(beginSlowRecovery(*manager));
        const auto retries = activeRetries(*manager);
        QCOMPARE(retries.size(), 1);
        const QPointer<QTimer> retry(retries.front());

        if (action == QStringLiteral("hide"))
            manager->setVisible(false);
        else if (action == QStringLiteral("remove"))
            qGuiApp->screenRemoved(QGuiApplication::primaryScreen());
        else
            manager.reset();

        QVERIFY(retry.isNull());
        QVERIFY(visibleEdges().isEmpty());
    }

    void recoversMultipleEdgesIndependently()
    {
        BorderManager manager(Appearance{});
        manager.setVisible(true);
        QVERIFY(beginSlowRecovery(manager));
        const auto retries = activeRetries(manager);
        QCOMPARE(retries.size(), 1);
        auto *topRetry = retries.front();
        const auto bottomEdge = [] { return horizontalEdge(LayerWindow::AnchorBottom); };
        QVERIFY(dismiss(manager, bottomEdge()));
        QCOMPARE(activeRetries(manager).size(), 2);

        QTRY_VERIFY(bottomEdge());
        const QPointer<BorderSurface> bottom(bottomEdge());
        QVERIFY(!topEdge());
        QCOMPARE(activeRetries(manager), QList<QTimer *>{topRetry});
        topRetry->start(0);
        QTRY_COMPARE(visibleEdges().size(), 4);
        QCOMPARE(bottom, bottomEdge());
        QVERIFY(activeRetries(manager).isEmpty());
    }
};

QTEST_MAIN(BorderManagerTest)
#include "border_manager_test.moc"
