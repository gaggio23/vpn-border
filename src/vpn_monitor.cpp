#include "vpn_monitor.h"

#include <QDBusArgument>
#include <QDBusMetaType>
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
const auto settingsPath = nmPath + QStringLiteral("/Settings");
const auto settingsPrefix = settingsPath + u'/';
const auto settingsInterface = nmService + QStringLiteral(".Settings");
const auto profileInterface = settingsInterface + QStringLiteral(".Connection");
const auto missingProfile = settingsInterface + QStringLiteral(".InvalidConnection");
const auto properties = QStringLiteral("org.freedesktop.DBus.Properties");
const auto propertiesSignal = QStringLiteral("PropertiesChanged");
const auto activeConnections = QStringLiteral("ActiveConnections");
const auto stateProperty = QStringLiteral("State");
const auto vpnProperty = QStringLiteral("VpnState");
constexpr int callTimeoutMs = 1000;
constexpr int recoveryMs = 5000;
constexpr std::array retryDelaysMs{250, 750, 1750, 5000, 10000, 30000, 60000};
using ProfileSettings = QMap<QString, QVariantMap>;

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
    QSet<QString> relevantPaths;
    QSet<QString> unrelatedPaths;
};

VpnMonitor::VpnMonitor(QUuid uuid, QString busAddress)
    : m_uuid(uuid), m_busAddress(std::move(busAddress)),
      m_busName(QStringLiteral("vpn-border-") + QUuid::createUuid().toString()),
      m_bus(m_busName)
{
    qDBusRegisterMetaType<ProfileSettings>();
    m_ownerWatcher.setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    m_ownerWatcher.setWatchedServices({nmService});
    connect(&m_ownerWatcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &VpnMonitor::resetPeer);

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
    queueSnapshot();
}

bool VpnMonitor::connectBus()
{
    if (m_bus.isConnected())
        return true;

    m_ownerWatcher.setConnection(QDBusConnection(QString()));
    QDBusConnection::disconnectFromBus(m_busName);
    m_bus = QDBusConnection(QString());
    m_bus = m_busAddress.isEmpty()
        ? QDBusConnection::connectToBus(QDBusConnection::SystemBus, m_busName)
        : QDBusConnection::connectToBus(m_busAddress, m_busName);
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
    const bool added = m_bus.connect(nmService, settingsPath, settingsInterface, QStringLiteral("NewConnection"),
                                     this, SLOT(profileListChanged(QDBusObjectPath)));
    const bool removed = m_bus.connect(nmService, settingsPath, settingsInterface, QStringLiteral("ConnectionRemoved"),
                                       this, SLOT(profileListChanged(QDBusObjectPath)));
    const bool updated = m_bus.connect(nmService, {}, profileInterface, QStringLiteral("Updated"),
                                       this, SLOT(profileChanged(QDBusMessage)));
    const bool profileRemoved = m_bus.connect(nmService, {}, profileInterface, QStringLiteral("Removed"),
                                              this, SLOT(profileChanged(QDBusMessage)));
    const bool local = m_bus.connect({}, QStringLiteral("/org/freedesktop/DBus/Local"),
                                     QStringLiteral("org.freedesktop.DBus.Local"),
                                     QStringLiteral("Disconnected"), this, SLOT(busDisconnected()));
    if (!m_bus.connect(QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
                       QStringLiteral("org.freedesktop.login1.Manager"), QStringLiteral("PrepareForSleep"),
                       this, SLOT(prepareForSleep(bool)))) {
        qWarning() << "Could not subscribe to logind resume events.";
    }
    if (props && active && vpn && added && removed && updated && profileRemoved && local)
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
        m_unrelatedPaths.clear();
        queueSnapshot();
    } else if (message.path().startsWith(activePrefix)) {
        if (interface == activeInterface && (has(QStringLiteral("Uuid")) || has(QStringLiteral("Vpn")))) {
            m_unrelatedPaths.remove(message.path());
            queueSnapshot();
        } else if ((interface == activeInterface && has(stateProperty))
                   || (interface == vpnInterface && has(vpnProperty))) {
            activePathChanged(message.path());
        }
    }
}

void VpnMonitor::activeStateChanged(uint, uint, const QDBusMessage &message)
{
    if (message.path().startsWith(activePrefix))
        activePathChanged(message.path());
}

void VpnMonitor::activePathChanged(const QString &path)
{
    if (m_unrelatedPaths.contains(path))
        return;

    // In a scan, defer the relevance check until the path's UUID is known.
    // Unrelated signals can otherwise keep invalidating initial discovery.
    if (m_pendingCalls > 0)
        m_changedPaths.insert(path);
    else
        queueSnapshot();
}

void VpnMonitor::profileListChanged(const QDBusObjectPath &path)
{
    if (m_profilePath.isEmpty() || m_profilePath == path.path()) {
        m_profilePath.clear();
        queueSnapshot();
    }
}

void VpnMonitor::profileChanged(const QDBusMessage &message)
{
    if (message.path().startsWith(settingsPrefix)
        && (m_profilePath.isEmpty() || m_profilePath == message.path())) {
        m_profilePath.clear();
        queueSnapshot();
    }
}

void VpnMonitor::prepareForSleep(bool sleeping)
{
    if (!sleeping)
        resetPeer();
}

void VpnMonitor::busDisconnected()
{
    if (!m_bus.isConnected())
        resetPeer();
}

void VpnMonitor::resetPeer()
{
    m_profilePath.clear();
    m_profileOwner.clear();
    m_unrelatedPaths.clear();
    queueSnapshot();
}

void VpnMonitor::queueSnapshot()
{
    // Invalidate in-flight reads immediately, even when several signals coalesce into one scan.
    ++m_generation;
    m_retry.stop();
    m_snapshotNeeded = true;
    scheduleSnapshot();
    if (!m_deadline.isActive() && !m_conservative)
        m_deadline.start(recoveryMs);
}

void VpnMonitor::scheduleSnapshot()
{
    // Drain outstanding calls from an obsolete scan before starting another.
    if (m_snapshotNeeded && m_pendingCalls == 0 && !m_snapshotTimer.isActive())
        m_snapshotTimer.start(0);
}

template<typename Reply, typename Callback>
void VpnMonitor::call(const QDBusMessage &message, quint64 generation, Callback callback)
{
    ++m_pendingCalls;
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, callTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, generation, callback](QDBusPendingCallWatcher *finished) {
        finished->deleteLater();
        --m_pendingCalls;
        if (generation == m_generation)
            callback(QDBusPendingReply<Reply>(*finished));
        scheduleSnapshot();
    });
}

void VpnMonitor::readSnapshot()
{
    m_snapshotNeeded = false;
    m_changedPaths.clear();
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
        auto snapshot = std::make_shared<Snapshot>();
        snapshot->generation = generation;
        snapshot->owner = reply.value();
        if (m_profileOwner == snapshot->owner && !m_profilePath.isEmpty()) {
            readConnections(snapshot);
        } else {
            m_unrelatedPaths.clear();
            validateProfile(snapshot);
        }
    });
}

void VpnMonitor::validateProfile(const std::shared_ptr<Snapshot> &snapshot)
{
    auto message = QDBusMessage::createMethodCall(snapshot->owner, settingsPath, settingsInterface,
                                                 QStringLiteral("GetConnectionByUuid"));
    message << m_uuid.toString(QUuid::WithoutBraces);
    call<QDBusObjectPath>(message, snapshot->generation, [this, snapshot](const auto &reply) {
        if (reply.isError()) {
            // NetworkManager returns this error for a missing UUID, and PermissionDenied for ACL failures.
            if (reply.error().name() == missingProfile)
                invalidProfile(QStringLiteral("No NetworkManager profile has the configured [vpn] uuid"));
            else
                fail(QStringLiteral("Cannot look up the configured NetworkManager profile (%1)").arg(reply.error().name()));
            return;
        }
        const auto path = reply.value().path();
        if (!path.startsWith(settingsPrefix)) {
            fail(QStringLiteral("NetworkManager returned an invalid settings profile path"));
            return;
        }
        readProfile(snapshot, path);
    });
}

void VpnMonitor::readProfile(const std::shared_ptr<Snapshot> &snapshot, const QString &path)
{
    const auto message = QDBusMessage::createMethodCall(snapshot->owner, path, profileInterface,
                                                       QStringLiteral("GetSettings"));
    call<ProfileSettings>(message, snapshot->generation, [this, snapshot, path](const auto &reply) {
        if (reply.isError()) {
            fail(QStringLiteral("Cannot read the configured NetworkManager profile (%1)").arg(reply.error().name()));
            return;
        }
        // GetSettings omits secrets. Retain only the validated owner's name and object path.
        const auto connection = reply.value().value(QStringLiteral("connection"));
        const auto type = connection.value(QStringLiteral("type"));
        const auto uuid = connection.value(QStringLiteral("uuid"));
        if (type.metaType() != QMetaType::fromType<QString>() || type.toString().isEmpty()
            || uuid.metaType() != QMetaType::fromType<QString>() || QUuid(uuid.toString()) != m_uuid) {
            fail(QStringLiteral("NetworkManager returned incomplete or inconsistent VPN profile metadata"));
            return;
        }
        if (type.toString() != QStringLiteral("vpn")) {
            invalidProfile(QStringLiteral("The configured [vpn] uuid does not identify a NetworkManager profile of type vpn"));
            return;
        }
        m_hadValidProfile = true;
        m_invalidProfileLogged = false;
        m_profileOwner = snapshot->owner;
        m_profilePath = path;
        readConnections(snapshot);
    });
}

void VpnMonitor::invalidProfile(const QString &problem)
{
    const auto error = problem + QStringLiteral(". Run nmcli -f NAME,UUID,TYPE connection show to check the UUID.");
    if (m_hadValidProfile) {
        if (m_problemLogged && !m_invalidProfileLogged)
            qWarning().noquote() << error;
        m_invalidProfileLogged = true;
        fail(error);
    } else {
        m_deadline.stop();
        m_retry.stop();
        emit configurationError(error);
    }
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
            m_unrelatedPaths.clear();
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
            recordConnection(snapshot, path, VpnState::Unknown,
                             QStringLiteral("Cannot read a NetworkManager active connection (%1)").arg(reply.error().name()));
            return;
        }
        const auto data = reply.value();
        const auto vpn = data.value(QStringLiteral("Vpn"));
        const auto uuid = QUuid(data.value(QStringLiteral("Uuid")).toString());
        if (vpn.metaType() != QMetaType::fromType<bool>() || (vpn.toBool() && uuid.isNull())) {
            recordConnection(snapshot, path, VpnState::Unknown, QStringLiteral("NetworkManager returned incomplete connection properties"));
        } else if (!vpn.toBool() || uuid != m_uuid) {
            snapshot->unrelatedPaths.insert(path);
            recordConnection(snapshot, path, VpnState::Disconnected);
        } else {
            const auto state = fromActiveState(data.value(stateProperty));
            if (state == VpnState::Unknown)
                readVpnState(snapshot, path);
            else
                recordConnection(snapshot, path, state);
        }
    });
}

void VpnMonitor::readVpnState(const std::shared_ptr<Snapshot> &snapshot, const QString &path)
{
    // Active.State is authoritative when known because it describes teardown explicitly.
    auto message = propertyCall(snapshot->owner, path, QStringLiteral("Get"), {vpnInterface, vpnProperty});
    call<QDBusVariant>(message, snapshot->generation, [this, snapshot, path](const auto &reply) {
        const auto state = reply.isError() ? VpnState::Unknown : fromPluginState(reply.value().variant());
        recordConnection(snapshot, path, state, QStringLiteral("NetworkManager could not determine the monitored VPN state"));
    });
}

void VpnMonitor::recordConnection(const std::shared_ptr<Snapshot> &snapshot, const QString &path, VpnState state,
                                  const QString &problem)
{
    if (!snapshot->unrelatedPaths.contains(path))
        snapshot->relevantPaths.insert(path);
    snapshot->state = std::max(snapshot->state, state);
    if (state == VpnState::Unknown && snapshot->problem.isEmpty())
        snapshot->problem = problem;
    if (--snapshot->pending > 0)
        return;

    m_unrelatedPaths = std::move(snapshot->unrelatedPaths);
    if (m_changedPaths.intersects(snapshot->relevantPaths)) {
        queueSnapshot();
        return;
    }

    // A known active match suffices. Proving disconnection requires every listed object to be resolved.
    if (snapshot->state == VpnState::Disconnected && !snapshot->problem.isEmpty())
        fail(snapshot->problem);
    else
        confirm(snapshot->state);
}

void VpnMonitor::fail(const QString &problem)
{
    if (!m_problemLogged) {
        qWarning().noquote() << problem;
        m_problemLogged = true;
    }
    setState(VpnState::Unknown);
    m_retry.start(retryDelaysMs[m_retryIndex]);
    if (m_retryIndex + 1 < retryDelaysMs.size())
        ++m_retryIndex;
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
