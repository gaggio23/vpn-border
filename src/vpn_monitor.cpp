#include "vpn_monitor.h"

#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <algorithm>
#include <array>

namespace {
const auto nmService = QStringLiteral("org.freedesktop.NetworkManager");
const auto nmPath = QStringLiteral("/org/freedesktop/NetworkManager");
const auto activePrefix = QStringLiteral("/org/freedesktop/NetworkManager/ActiveConnection/");
const auto activeInterface = QStringLiteral("org.freedesktop.NetworkManager.Connection.Active");
const auto vpnInterface = QStringLiteral("org.freedesktop.NetworkManager.VPN.Connection");
const auto properties = QStringLiteral("org.freedesktop.DBus.Properties");
const auto propertiesSignal = QStringLiteral("PropertiesChanged");
const auto activeConnections = QStringLiteral("ActiveConnections");
const auto stateProperty = QStringLiteral("State");
const auto vpnProperty = QStringLiteral("VpnState");
constexpr int callTimeoutMs = 1000;
constexpr int recoveryMs = 5000;
constexpr std::array retryDelaysMs{250, 750, 1750};

// D-Bus wire values from nm-dbus-interface.h and nm-vpn-dbus-interface.h.
enum class ActiveState : uint { Unknown, Activating, Activated, Deactivating, Deactivated };
enum class PluginState : uint { Unknown, Prepare, NeedAuth, Connect, IpConfigGet,
                                Activated, Failed, Disconnected };

VpnState fromActiveState(const QVariant &value)
{
    if (value.metaType() != QMetaType::fromType<uint>())
        return VpnState::Unknown;
    switch (static_cast<ActiveState>(value.toUInt())) {
    case ActiveState::Activating: return VpnState::Connecting;
    case ActiveState::Activated: return VpnState::Connected;
    case ActiveState::Deactivating: return VpnState::Disconnecting;
    case ActiveState::Deactivated: return VpnState::Disconnected;
    case ActiveState::Unknown: break;
    }
    return VpnState::Unknown;
}

VpnState fromPluginState(const QVariant &value)
{
    if (value.metaType() != QMetaType::fromType<uint>())
        return VpnState::Unknown;
    switch (static_cast<PluginState>(value.toUInt())) {
    case PluginState::Prepare:
    case PluginState::NeedAuth:
    case PluginState::Connect:
    case PluginState::IpConfigGet: return VpnState::Connecting;
    case PluginState::Activated: return VpnState::Connected;
    case PluginState::Failed:
    case PluginState::Disconnected: return VpnState::Disconnected;
    case PluginState::Unknown: break;
    }
    return VpnState::Unknown;
}

QDBusMessage propertyCall(const QString &owner, const QString &path, const QString &method,
                          const QVariantList &args)
{
    auto message = QDBusMessage::createMethodCall(owner, path, properties, method);
    message.setArguments(args);
    return message;
}
}

struct VpnMonitor::Snapshot {
    quint64 generation;
    QString owner;
    qsizetype pending = 0;
    VpnState state = VpnState::Disconnected;
    QString problem;
};

VpnMonitor::VpnMonitor(QUuid uuid)
    : m_uuid(uuid), m_busName(QStringLiteral("vpn-border-") + QUuid::createUuid().toString()),
      m_bus(m_busName)
{
    m_ownerWatcher.setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    m_ownerWatcher.setWatchedServices({nmService});
    connect(&m_ownerWatcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &VpnMonitor::refresh);

    m_snapshotTimer.setSingleShot(true);
    m_retry.setSingleShot(true);
    m_deadline.setSingleShot(true);
    m_deadline.setTimerType(Qt::PreciseTimer);
    connect(&m_snapshotTimer, &QTimer::timeout, this, &VpnMonitor::readSnapshot);
    connect(&m_retry, &QTimer::timeout, this, &VpnMonitor::queueSnapshot);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        m_conservative = true;
        qWarning() << "VPN state still unknown after 5 seconds. Showing the border conservatively.";
        setState(VpnState::Unknown);
        setVisible(true);
    });
}

VpnMonitor::~VpnMonitor()
{
    m_ownerWatcher.setConnection(QDBusConnection(QString()));
    QDBusConnection::disconnectFromBus(m_busName);
}

void VpnMonitor::start()
{
    refresh();
}

bool VpnMonitor::connectBus()
{
    if (m_bus.isConnected())
        return true;

    m_ownerWatcher.setConnection(QDBusConnection(QString()));
    QDBusConnection::disconnectFromBus(m_busName);
    m_bus = QDBusConnection::connectToBus(QDBusConnection::SystemBus, m_busName);
    if (!m_bus.isConnected())
        return false;

    // Install every match before the initial GetNameOwner and state snapshot.
    m_ownerWatcher.setConnection(m_bus);
    const bool props = m_bus.connect(nmService, {}, properties, propertiesSignal,
                                     this, SLOT(propertiesChanged(QString,QVariantMap,QStringList,QDBusMessage)));
    const bool active = m_bus.connect(nmService, {}, activeInterface, QStringLiteral("StateChanged"),
                                      this, SLOT(activeStateChanged(uint,uint,QDBusMessage)));
    const bool vpn = m_bus.connect(nmService, {}, vpnInterface, QStringLiteral("VpnStateChanged"),
                                   this, SLOT(activeStateChanged(uint,uint,QDBusMessage)));
    const bool local = m_bus.connect({}, QStringLiteral("/org/freedesktop/DBus/Local"),
                                     QStringLiteral("org.freedesktop.DBus.Local"),
                                     QStringLiteral("Disconnected"), this, SLOT(busDisconnected()));
    if (!m_bus.connect(QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
                       QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("PrepareForSleep"),
                       this, SLOT(prepareForSleep(bool)))) {
        qWarning() << "Could not subscribe to logind resume events.";
    }
    if (props && active && vpn && local)
        return true;

    m_ownerWatcher.setConnection(QDBusConnection(QString()));
    QDBusConnection::disconnectFromBus(m_busName);
    m_bus = QDBusConnection(m_busName);
    return false;
}

void VpnMonitor::propertiesChanged(const QString &interface, const QVariantMap &changed,
                                   const QStringList &invalidated, const QDBusMessage &message)
{
    const auto has = [&](const QString &property) {
        return changed.contains(property) || invalidated.contains(property);
    };
    if (message.path() == nmPath && interface == nmService && has(activeConnections)) {
        refresh();
    } else if (message.path().startsWith(activePrefix)
               && ((interface == activeInterface && (has(stateProperty) || has(QStringLiteral("Uuid"))
                                                       || has(QStringLiteral("Vpn"))))
                   || (interface == vpnInterface && has(vpnProperty)))) {
        refresh();
    }
}

void VpnMonitor::activeStateChanged(uint, uint, const QDBusMessage &message)
{
    if (message.path().startsWith(activePrefix))
        refresh();
}

void VpnMonitor::prepareForSleep(bool sleeping)
{
    if (!sleeping)
        refresh();
}

void VpnMonitor::busDisconnected()
{
    refresh();
}

void VpnMonitor::refresh()
{
    m_retryIndex = 0;
    queueSnapshot();
}

void VpnMonitor::queueSnapshot()
{
    // Invalidate in-flight reads immediately, even when several signals coalesce into one scan.
    ++m_generation;
    m_retry.stop();
    m_snapshotTimer.start(0);
    if (!m_deadline.isActive() && !m_conservative)
        m_deadline.start(recoveryMs);
}

template<typename Reply, typename Callback>
void VpnMonitor::call(const QDBusMessage &message, quint64 generation, Callback callback)
{
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, callTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, generation, callback](QDBusPendingCallWatcher *finished) {
        finished->deleteLater();
        if (generation == m_generation)
            callback(QDBusPendingReply<Reply>(*finished));
    });
}

void VpnMonitor::readSnapshot()
{
    if (!connectBus()) {
        fail(QStringLiteral("Cannot subscribe to NetworkManager on the system bus"));
        return;
    }
    auto message = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"),
                                                  QStringLiteral("/org/freedesktop/DBus"),
                                                  QStringLiteral("org.freedesktop.DBus"),
                                                  QStringLiteral("GetNameOwner"));
    message << nmService;
    const auto generation = m_generation;
    call<QString>(message, generation, [this, generation](const auto &reply) {
        if (reply.isError() || !reply.value().startsWith(u':')) {
            fail(QStringLiteral("Cannot determine NetworkManager's bus owner (%1)").arg(reply.error().name()));
            return;
        }
        // Address the unique owner so a replacement daemon cannot answer an older scan.
        readConnections(std::make_shared<Snapshot>(Snapshot{generation, reply.value(), 0,
                                                            VpnState::Disconnected, {}}));
    });
}

void VpnMonitor::readConnections(const std::shared_ptr<Snapshot> &snapshot)
{
    auto message = propertyCall(snapshot->owner, nmPath, QStringLiteral("Get"), {nmService, activeConnections});
    call<QDBusVariant>(message, snapshot->generation, [this, snapshot](const auto &reply) {
        if (reply.isError()) {
            fail(QStringLiteral("Cannot read NetworkManager's active connections (%1)").arg(reply.error().name()));
            return;
        }
        const QVariant value = reply.value().variant();
        if (value.metaType() != QMetaType::fromType<QDBusArgument>()
            || value.value<QDBusArgument>().currentSignature() != QStringLiteral("ao")) {
            fail(QStringLiteral("NetworkManager returned an invalid active connection list"));
            return;
        }
        const auto paths = qdbus_cast<QList<QDBusObjectPath>>(value);
        if (paths.isEmpty()) {
            confirm(VpnState::Disconnected);
            return;
        }
        snapshot->pending = paths.size();
        for (const auto &path : paths)
            readConnection(snapshot, path.path());
    });
}

void VpnMonitor::readConnection(const std::shared_ptr<Snapshot> &snapshot, const QString &path)
{
    auto message = propertyCall(snapshot->owner, path, QStringLiteral("GetAll"), {activeInterface});
    call<QVariantMap>(message, snapshot->generation, [this, snapshot, path](const auto &reply) {
        if (reply.isError()) {
            recordConnection(snapshot, VpnState::Unknown,
                             QStringLiteral("Cannot read a NetworkManager active connection (%1)").arg(reply.error().name()));
            return;
        }
        const auto data = reply.value();
        const auto vpn = data.value(QStringLiteral("Vpn"));
        const auto uuid = QUuid(data.value(QStringLiteral("Uuid")).toString());
        if (vpn.metaType() != QMetaType::fromType<bool>() || (vpn.toBool() && uuid.isNull())) {
            recordConnection(snapshot, VpnState::Unknown, QStringLiteral("NetworkManager returned incomplete connection properties"));
        } else if (!vpn.toBool() || uuid != m_uuid) {
            recordConnection(snapshot, VpnState::Disconnected);
        } else {
            const auto state = fromActiveState(data.value(stateProperty));
            if (state == VpnState::Unknown)
                readVpnState(snapshot, path);
            else
                recordConnection(snapshot, state);
        }
    });
}

void VpnMonitor::readVpnState(const std::shared_ptr<Snapshot> &snapshot, const QString &path)
{
    // Active.State is authoritative when known because it describes teardown explicitly.
    auto message = propertyCall(snapshot->owner, path, QStringLiteral("Get"), {vpnInterface, vpnProperty});
    call<QDBusVariant>(message, snapshot->generation, [this, snapshot](const auto &reply) {
        const auto state = reply.isError() ? VpnState::Unknown : fromPluginState(reply.value().variant());
        recordConnection(snapshot, state, QStringLiteral("NetworkManager could not determine the monitored VPN state"));
    });
}

void VpnMonitor::recordConnection(const std::shared_ptr<Snapshot> &snapshot, VpnState state,
                                  const QString &problem)
{
    snapshot->state = std::max(snapshot->state, state);
    if (state == VpnState::Unknown && snapshot->problem.isEmpty())
        snapshot->problem = problem;
    if (--snapshot->pending > 0)
        return;

    // A known active match suffices. Proving disconnection requires every listed object to be resolved.
    if (snapshot->state == VpnState::Disconnected && !snapshot->problem.isEmpty())
        fail(snapshot->problem);
    else
        confirm(snapshot->state);
}

void VpnMonitor::fail(const QString &problem)
{
    if (!m_problemLogged) {
        qWarning().noquote() << problem + u'.';
        m_problemLogged = true;
    }
    setState(VpnState::Unknown);
    if (m_retryIndex < retryDelaysMs.size())
        m_retry.start(retryDelaysMs[m_retryIndex++]);
}

void VpnMonitor::confirm(VpnState state)
{
    m_deadline.stop();
    m_retry.stop();
    m_retryIndex = 0;
    if (m_problemLogged || m_conservative)
        qInfo() << "NetworkManager VPN state synchronized again.";
    m_problemLogged = false;
    m_conservative = false;
    setState(state);
    setVisible(state != VpnState::Disconnected);
}

void VpnMonitor::setState(VpnState state)
{
    if (state == m_state)
        return;
    m_state = state;
    switch (state) {
    case VpnState::Connecting: qInfo() << "Monitored VPN is connecting."; break;
    case VpnState::Connected: qInfo() << "Monitored VPN is connected."; break;
    case VpnState::Disconnecting: qInfo() << "Monitored VPN is disconnecting."; break;
    case VpnState::Disconnected: qInfo() << "Monitored VPN is disconnected."; break;
    case VpnState::Unknown: break;
    }
    emit stateChanged(state);
}

void VpnMonitor::setVisible(bool visible)
{
    if (visible == m_visible)
        return;
    m_visible = visible;
    emit visibilityChanged(visible);
}
