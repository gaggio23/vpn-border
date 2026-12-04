#include "vpn_monitor.h"

#include <QDBusObjectPath>
#include <QDBusMetaType>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QProcess>
#include <QTemporaryDir>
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
const auto settings = root + QStringLiteral("/Settings");
const auto settingsInterface = service + QStringLiteral(".Settings");
const auto profileInterface = settingsInterface + QStringLiteral(".Connection");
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

using ProfileSettings = QMap<QString, QVariantMap>;

class MockNetworkManager final : public QDBusVirtualObject {
public:
    explicit MockNetworkManager(const QString &address = {}) : name(QUuid::createUuid().toString()),
        bus(address.isEmpty() ? QDBusConnection::connectToBus(QDBusConnection::SessionBus, name)
                              : QDBusConnection::connectToBus(address, name))
    {
        qDBusRegisterMetaType<ProfileSettings>();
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
        const auto path = message.path();
        const auto args = message.arguments();
        if (path == settings && message.interface() == settingsInterface
            && message.member() == QStringLiteral("GetConnectionByUuid")) {
            ++profileLookups;
            if (!lookupError.isEmpty())
                return connection.send(message.createErrorReply(lookupError, QStringLiteral("Temporary lookup failure")));
            if (profilePath.isEmpty() || args != QVariantList{uuid.toString(QUuid::WithoutBraces)}) {
                return connection.send(message.createErrorReply(settingsInterface + QStringLiteral(".InvalidConnection"),
                                                                QStringLiteral("No connection with the UUID was found.")));
            }
            return connection.send(message.createReply(QVariant::fromValue(QDBusObjectPath(profilePath))));
        }
        if (path == profilePath && message.interface() == profileInterface
            && message.member() == QStringLiteral("GetSettings")) {
            ++settingsReads;
            if (!settingsError.isEmpty())
                return connection.send(message.createErrorReply(settingsError, QStringLiteral("Temporary settings failure")));
            const QVariantMap data{{QStringLiteral("uuid"), profileUuid}, {QStringLiteral("type"), profileType}};
            return connection.send(message.createReply(QVariant::fromValue(ProfileSettings{{QStringLiteral("connection"), data}})));
        }
        if (message.interface() != props)
            return false;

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

    void announceProfile(const QString &path, const QString &member)
    {
        auto message = QDBusMessage::createSignal(settings, settingsInterface, member);
        message << QVariant::fromValue(QDBusObjectPath(path));
        QVERIFY(bus.send(message));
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
    int profileLookups = 0;
    int settingsReads = 0;
    QString profilePath = settings + QStringLiteral("/1");
    QString profileType = QStringLiteral("vpn");
    QString profileUuid = uuid.toString(QUuid::WithoutBraces);
    QString lookupError;
    QString settingsError;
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

    void validatesExistingDisconnectedProfile()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        VpnMonitor monitor(uuid);
        QSignalSpy errors(&monitor, &VpnMonitor::configurationError);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QVERIFY(!monitor.isVisible());
        QCOMPARE(errors.size(), 0);
        QCOMPARE(nm.profileLookups, 1);
        QCOMPARE(nm.settingsReads, 1);
    }

    void rejectsInvalidProfileAtStartup_data()
    {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QString>("error");
        QTest::newRow("nonexistent") << QString() << QStringLiteral("No NetworkManager profile");
        QTest::newRow("native WireGuard") << QStringLiteral("wireguard") << QStringLiteral("profile of type vpn");
    }

    void rejectsInvalidProfileAtStartup()
    {
        QFETCH(QString, type);
        QFETCH(QString, error);
        MockNetworkManager nm;
        QVERIFY(nm.start());
        if (type.isEmpty())
            nm.profilePath.clear();
        else
            nm.profileType = type;
        VpnMonitor monitor(uuid);
        QSignalSpy errors(&monitor, &VpnMonitor::configurationError);
        monitor.start();
        QTRY_COMPARE(errors.size(), 1);
        QVERIFY(errors.at(0).at(0).toString().contains(error));
        QCOMPARE(monitor.state(), VpnState::Unknown);
        QCOMPARE(nm.listReads, 0);
    }

    void retriesTemporaryProfileFailuresAndStopsAfterRecovery()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.lookupError = settingsInterface + QStringLiteral(".PermissionDenied");
        VpnMonitor monitor(uuid);
        QSignalSpy errors(&monitor, &VpnMonitor::configurationError);
        monitor.start();
        QTRY_COMPARE(nm.profileLookups, 1);
        nm.lookupError.clear();
        nm.settingsError = QStringLiteral("org.freedesktop.DBus.Error.UnknownObject");
        QTRY_COMPARE(nm.settingsReads, 1);
        nm.settingsError.clear();
        nm.profileUuid = unrelatedUuid;
        QTRY_COMPARE(nm.settingsReads, 2);
        QCOMPARE(monitor.state(), VpnState::Unknown);
        nm.profileUuid = uuid.toString(QUuid::WithoutBraces);
        nm.announceProfile(nm.profilePath, QStringLiteral("NewConnection"));
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(nm.profileLookups, 4);
        QCOMPARE(nm.listReads, 1);
        QCOMPARE(errors.size(), 0);
        QTest::qWait(2100); // Past the cancelled third retry.
        QCOMPARE(nm.profileLookups, 4);
        QCOMPARE(nm.listReads, 1);
    }

    void tracksProfileRemovalAndReplacementAtRuntime()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        VpnMonitor monitor(uuid);
        QSignalSpy errors(&monitor, &VpnMonitor::configurationError);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);

        const auto oldProfile = nm.profilePath;
        nm.profilePath.clear();
        nm.announceProfile(oldProfile, QStringLiteral("ConnectionRemoved"));
        QTRY_COMPARE(monitor.state(), VpnState::Unknown);
        QVERIFY(!monitor.isVisible());
        QCOMPARE(errors.size(), 0);

        nm.profilePath = settings + QStringLiteral("/5");
        nm.announceProfile(nm.profilePath, QStringLiteral("NewConnection"));
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(nm.settingsReads, 2);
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

    void rapidTransitionsDrainObsoleteCallsWithoutApplyingTheirState()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(4));
        nm.updatePaths({tracked});
        VpnMonitor monitor(uuid);
        QSignalSpy visible(&monitor, &VpnMonitor::visibilityChanged);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);
        nm.holdNext = tracked;
        nm.activeState(tracked, 1);
        QTRY_VERIFY(nm.held.has_value());
        const int scans = nm.listReads;
        for (int i = 0; i < 10; ++i) {
            nm.activeState(tracked, 2);
            nm.activeState(tracked, 3);
            nm.activeState(tracked, 4);
            QTest::qWait(5);
        }
        QCOMPARE(nm.listReads, scans);
        nm.releaseHeld(); // The held Connecting reply was superseded by Deactivated.
        QTRY_COMPARE(nm.listReads, scans + 1);
        QTest::qWait(100);
        QCOMPARE(monitor.state(), VpnState::Disconnected);
        QCOMPARE(visible.size(), 0);
    }

    void discoversVpnAmidSustainedUnrelatedSignals()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.objects.insert(tracked, matching(2));
        nm.objects.insert(other, {unrelatedUuid, true, 2, 5});
        nm.updatePaths({tracked, other});
        nm.holdNext = tracked;
        QTimer noise;
        connect(&noise, &QTimer::timeout, &nm, [&nm] {
            nm.activeState(other, 2);
            nm.activeState(other, 3);
        });
        noise.start(2);
        VpnMonitor monitor(uuid);
        monitor.start();
        QTRY_VERIFY(nm.held.has_value());
        QTest::qWait(100);
        QCOMPARE(nm.listReads, 1);
        nm.releaseHeld();
        QTRY_COMPARE_WITH_TIMEOUT(monitor.state(), VpnState::Connected, 500);
        QTest::qWait(150);
        QCOMPARE(nm.listReads, 1);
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

    void showsConservativelyAndRecoversOnResume()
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

    void recoversWithoutSignalsAfterOriginalRetryBudget()
    {
        MockNetworkManager nm;
        QVERIFY(nm.start());
        nm.paths = {QDBusObjectPath(tracked)};
        VpnMonitor monitor(uuid);
        monitor.start();
        QTRY_VERIFY_WITH_TIMEOUT(monitor.isVisible(), 6000);
        QCOMPARE(monitor.state(), VpnState::Unknown);
        QCOMPARE(nm.listReads, 4);
        nm.objects.insert(tracked, matching(4));
        QTRY_COMPARE_WITH_TIMEOUT(monitor.state(), VpnState::Disconnected, 5500);
        QVERIFY(!monitor.isVisible());
        QCOMPARE(nm.listReads, 5);
    }

    void reconnectsAfterProlongedLossOfPrivateBus()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto address = QStringLiteral("unix:path=") + directory.filePath(QStringLiteral("bus"));
        QProcess daemon;
        daemon.setProgram(QStringLiteral("dbus-daemon"));
        daemon.setArguments({QStringLiteral("--session"), QStringLiteral("--nofork"),
                             QStringLiteral("--print-address=1"), QStringLiteral("--address=") + address});
        daemon.start();
        QVERIFY(daemon.waitForReadyRead(3000));
        QVERIFY(daemon.readAllStandardOutput().startsWith(address.toUtf8()));
        auto nm = std::make_unique<MockNetworkManager>(address);
        QVERIFY(nm->start());
        VpnMonitor monitor(uuid, address);
        monitor.start();
        QTRY_COMPARE(monitor.state(), VpnState::Disconnected);

        daemon.terminate();
        QVERIFY(daemon.waitForFinished(3000));
        nm.reset();
        QTRY_COMPARE(monitor.state(), VpnState::Unknown);
        QTRY_VERIFY_WITH_TIMEOUT(monitor.isVisible(), 6000);

        daemon.start();
        QVERIFY(daemon.waitForReadyRead(3000));
        QVERIFY(daemon.readAllStandardOutput().startsWith(address.toUtf8()));
        nm = std::make_unique<MockNetworkManager>(address);
        QVERIFY(nm->start());
        QTRY_COMPARE_WITH_TIMEOUT(monitor.state(), VpnState::Disconnected, 6000);
        QVERIFY(!monitor.isVisible());
        QCOMPARE(nm->listReads, 1);
        QCOMPARE(nm->profileLookups, 1);
        nm->objects.insert(tracked, matching(2));
        nm->updatePaths({tracked});
        QTRY_COMPARE(monitor.state(), VpnState::Connected);
        QCOMPARE(nm->listReads, 2);
        daemon.terminate();
        QVERIFY(daemon.waitForFinished(3000));
    }
};

QTEST_GUILESS_MAIN(VpnMonitorTest)
#include "vpn_monitor_test.moc"
