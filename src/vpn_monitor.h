#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusServiceWatcher>
#include <QObject>
#include <QTimer>
#include <QUuid>
#include <QVariantMap>
#include <memory>

// Active states are ordered by precedence when the same profile has multiple objects.
enum class VpnState { Unknown, Disconnected, Disconnecting, Connecting, Connected };

class VpnMonitor final : public QObject {
    Q_OBJECT

public:
    explicit VpnMonitor(QUuid uuid);
    ~VpnMonitor() override;
    void start();
    VpnState state() const { return m_state; }
    bool isVisible() const { return m_visible; }

signals:
    void stateChanged(VpnState state);
    void visibilityChanged(bool visible);

private slots:
    void propertiesChanged(const QString &interface, const QVariantMap &changed,
                           const QStringList &invalidated, const QDBusMessage &message);
    void activeStateChanged(uint state, uint reason, const QDBusMessage &message);
    void prepareForSleep(bool sleeping);
    void busDisconnected();

private:
    struct Snapshot;
    bool connectBus();
    void refresh();
    void queueSnapshot();
    void readSnapshot();
    void readConnections(const std::shared_ptr<Snapshot> &snapshot);
    void readConnection(const std::shared_ptr<Snapshot> &snapshot, const QString &path);
    void readVpnState(const std::shared_ptr<Snapshot> &snapshot, const QString &path);
    void recordConnection(const std::shared_ptr<Snapshot> &snapshot, VpnState state,
                          const QString &problem = {});
    void fail(const QString &problem);
    void confirm(VpnState state);
    void setState(VpnState state);
    void setVisible(bool visible);

    template<typename Reply, typename Callback>
    void call(const QDBusMessage &message, quint64 generation, Callback callback);

    QUuid m_uuid;
    QString m_busName;
    QDBusConnection m_bus;
    QDBusServiceWatcher m_ownerWatcher;
    QTimer m_snapshotTimer;
    QTimer m_deadline;
    QTimer m_retry;
    quint64 m_generation = 0;
    std::size_t m_retryIndex = 0;
    VpnState m_state = VpnState::Unknown;
    bool m_visible = false;
    bool m_problemLogged = false;
    bool m_conservative = false;
};
