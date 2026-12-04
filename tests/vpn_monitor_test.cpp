#include "vpn_monitor.h"

#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QtTest>
#include <optional>

namespace {
const auto service = QStringLiteral("org.freedesktop.NetworkManager");
const auto root = QStringLiteral("/org/freedesktop/NetworkManager");
const auto tracked = root + QStringLiteral("/ActiveConnection/1");
const auto other = root + QStringLiteral("/ActiveConnection/2");
const auto duplicate = root + QStringLiteral("/ActiveConnection/3");
const auto activeInterface = service + QStringLiteral(".Connection.Active");
const auto vpnInterface = service + QStringLiteral(".VPN.Connection");
const auto props = QStringLiteral("org.freedesktop.DBus.Properties");
const QUuid uuid(QStringLiteral("01234567-89ab-cdef-8123-456789abcdef"));
const auto unrelatedUuid = QStringLiteral("89abcdef-0123-4567-8123-456789abcdef");

struct ActiveConnection {
    QString uuid;
    bool vpn = true;
    uint state = 0;
    uint vpnState = 0;
};

ActiveConnection matching(uint state, uint vpnState = 0)
{
    return {uuid.toString(QUuid::WithoutBraces).toUpper(), true, state, vpnState};
}

class MockNetworkManager final : public QDBusVirtualObject {
public:
    MockNetworkManager() : name(QUuid::createUuid().toString()),
                           bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, name))
    {
    }

    ~MockNetworkManager() override
    {
        QDBusConnection::disconnectFromBus(name);
    }

    bool start()
    {
        return bus.registerVirtualObject(root, this, QDBusConnection::SubPath) && bus.registerService(service);
    }

    bool stop() { return bus.unregisterService(service); }

    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override
    {
        if (message.interface() != props)
            return false;

        const auto path = message.path();
        const auto args = message.arguments();
        if (path == root && message.member() == QStringLiteral("Get")
            && args == QVariantList{service, QStringLiteral("ActiveConnections")}) {
            ++listReads;
            const auto response = message.createReply(QVariant::fromValue(QDBusVariant(QVariant::fromValue(paths))));
            return sendOrHold(connection, response, path);
        }
        if (!objects.contains(path)) {
            return connection.send(message.createErrorReply(QDBusError::UnknownObject, QStringLiteral("Removed")));
        }
        const auto object = objects.value(path);
        if (message.member() == QStringLiteral("GetAll") && args == QVariantList{activeInterface}) {
            const QVariantMap data{{QStringLiteral("Vpn"), object.vpn}, {QStringLiteral("Uuid"), object.uuid},
                                   {QStringLiteral("State"), object.state}};
            return sendOrHold(connection, message.createReply(QVariant::fromValue(data)), path);
        }
        if (message.member() == QStringLiteral("Get") && args == QVariantList{vpnInterface, QStringLiteral("VpnState")}) {
            return connection.send(message.createReply(QVariant::fromValue(QDBusVariant(object.vpnState))));
        }
        return false;
    }

    void updatePaths(std::initializer_list<QString> updatedPaths)
    {
        paths.clear();
        for (const auto &path : updatedPaths)
            paths.append(QDBusObjectPath(path));
        auto message = QDBusMessage::createSignal(root, props, QStringLiteral("PropertiesChanged"));
        message << service << QVariantMap{} << QStringList{QStringLiteral("ActiveConnections")};
        QVERIFY(bus.send(message));
    }

    void activeState(const QString &path, uint state)
    {
        objects[path].state = state;
        auto message = QDBusMessage::createSignal(path, activeInterface, QStringLiteral("StateChanged"));
        message << state << 0u;
        QVERIFY(bus.send(message));
    }

    void pluginState(const QString &path, uint state)
    {
        objects[path].vpnState = state;
        auto message = QDBusMessage::createSignal(path, vpnInterface, QStringLiteral("VpnStateChanged"));
        message << state << 0u;
        QVERIFY(bus.send(message));
    }

    bool sendOrHold(const QDBusConnection &connection, const QDBusMessage &reply, const QString &path)
    {
        if (holdNext == path) {
            holdNext.clear();
            held = reply;
            return true;
        }
        return connection.send(reply);
    }

    void releaseHeld()
    {
        QVERIFY(held.has_value());
        QVERIFY(bus.send(*held));
        held.reset();
    }

    const QString name;
    QDBusConnection bus;
    QHash<QString, ActiveConnection> objects;
    QList<QDBusObjectPath> paths;
    QString holdNext;
    std::optional<QDBusMessage> held;
    int listReads = 0;
};
}

class VpnMonitorTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // CTest starts dbus-run-session with a fresh address. Never fall back to a real system bus.
        const auto address = qgetenv("DBUS_SESSION_BUS_ADDRESS");
        QVERIFY(!address.isEmpty());
        QCOMPARE(qgetenv("DBUS_SYSTEM_BUS_ADDRESS"), QByteArray("vpn-border-test-placeholder"));
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", address);
    }

    void discoversExistingMatchAndTracksTransitions()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(2));
        nm.updatePaths({tracked});
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        QCOMPARE(visible.size(), 1);
        QVERIFY(monitor.isVisible());

        nm.activeState(tracked, 3);
        QTRY_COMPARE(monitor.state(), VpnState::Disconnecting);
        QVERIFY(monitor.isVisible());
        nm.activeState(tracked, 4);
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QVERIFY(!monitor.isVisible());
        QCOMPARE(visible.size(), 2);

        nm.activeState(tracked, 1);
        QTRY_COMPARE(monitor.state(), VpnState::Connecting);
        QVERIFY(monitor.isVisible());
        nm.activeState(tracked, 4); // A failed activation reaches Deactivated.
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QVERIFY(!monitor.isVisible());
    }

    void ignoresUnrelatedAndNonVpnConnections()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        auto nonVpn = matching(2);
        nonVpn.vpn = false;
        nm.objects.insert(duplicate, nonVpn);
        nm.objects.insert(other, {unrelatedUuid, true, 2, 5});
        nm.updatePaths({other, duplicate});
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(visible.size(), 0);

        nm.objects.insert(tracked, matching(1));
        nm.updatePaths({other, duplicate, tracked});
        QTRY_COMPARE(monitor.state(), VpnState::Connecting);
        QVERIFY(monitor.isVisible());
        nm.activeState(tracked, 2);
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        nm.objects.remove(tracked);
        nm.updatePaths({other, duplicate});
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(visible.size(), 2);
    }

    void resolvesMultipleMatchesAndRedundantEvents()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(2));
        nm.objects.insert(duplicate, matching(3));
        nm.updatePaths({tracked, duplicate});
        VpnMonitor monitor(uuid);
        QSignalSpy states(&monitor, &VpnMonitor::stateChanged);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        nm.activeState(duplicate, 3);
        QTRY_VERIFY(nm.listReads >= 2);
        nm.updatePaths({duplicate});
        QTRY_COMPARE(monitor.state(), VpnState::Disconnecting);
        QCOMPARE(states.size(), 2);
        QCOMPARE(visible.size(), 1);
    }

    void usesPluginStateWhenActiveStateIsUnknown()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(0, 2));
        nm.updatePaths({tracked});
        VpnMonitor monitor(uuid);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Connecting);
        nm.pluginState(tracked, 5);
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        nm.activeState(tracked, 3);
        nm.pluginState(tracked, 7);
        QTRY_COMPARE(monitor.state(), VpnState::Disconnecting);
        nm.activeState(tracked, 0);
        nm.pluginState(tracked, 6);
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
    }

    void rejectsStartupReplyOvertakenByAListSignal()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(2));
        nm.holdNext = root;
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_VERIFY(nm.held.has_value());
        nm.updatePaths({tracked});
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        nm.releaseHeld();
        QTest::qWait(100);
        QCOMPARE(monitor.state(), VpnState::Connected);
        QCOMPARE(visible.size(), 1);
    }

    void rejectsDelayedObjectAfterOwnerReplacement()
    {
        MockNetworkManager original;
        QVERIFY(original.start());
        original.objects.insert(tracked, matching(2));
        original.updatePaths({tracked});
        original.holdNext = tracked;
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_VERIFY(original.held.has_value());
        QVERIFY(original.stop());
        MockNetworkManager replacement;
        QVERIFY(replacement.start());
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        original.releaseHeld();
        QTest::qWait(100);
        QCOMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(visible.size(), 0);
    }

    void preservesLastVisibleStateUntilTheServiceRecovers()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(2));
        nm.updatePaths({tracked});
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        QVERIFY(nm.stop());
        QTRY_COMPARE(monitor.state(), VpnState::Unknown);
        QVERIFY(monitor.isVisible());

        MockNetworkManager replacement;
        QVERIFY(replacement.start());
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(visible.size(), 2);
        QVERIFY(!monitor.isVisible());
    }

    void unknownAfterBoundedRetriesAndRecoversOnResume()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        const int initialReads = nm.listReads;
        nm.updatePaths({tracked}); // Listed but removed before GetAll can resolve its UUID.
        QTRY_COMPARE(monitor.state(), VpnState::Unknown);
        QVERIFY(!monitor.isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(monitor.isVisible(), 6000);
        QCOMPARE(monitor.state(), VpnState::Unknown);
        QCOMPARE(nm.listReads, initialReads + 4);

        QVERIFY(nm.bus.registerService(QStringLiteral("org.freedesktop.login1")));
        nm.paths.clear(); // No NetworkManager signal, as can happen during sleep.
        auto resume = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/login1"),
                                                  QStringLiteral("org.freedesktop.login1.Manager"),
                                                  QStringLiteral("PrepareForSleep"));
        resume << false;
        QVERIFY(nm.bus.send(resume));
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QVERIFY(!monitor.isVisible());
        QCOMPARE(visible.size(), 2);
    }
};

QTEST_GUILESS_MAIN(VpnMonitorTest)
#include "vpn_monitor_test.moc"
