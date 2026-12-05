#include "border_manager.h"
#include "config.h"
#include "vpn_monitor.h"

#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLockFile>
#include <QSocketNotifier>
#include <QTextStream>
#include <QTimer>
#include <csignal>
#include <memory>
#include <sys/signalfd.h>
#include <unistd.h>

namespace {
constexpr int configError = 78;
constexpr int unavailable = 69;
constexpr int noSession = 75;

int startupError(int code, const QString &message)
{
    QTextStream(stderr) << message << '\n';
    return code;
}

QString displayPath()
{
    const auto display = qEnvironmentVariable("WAYLAND_DISPLAY");
    const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (display.isEmpty() || !QDir::isAbsolutePath(runtime))
        return {};
    const auto path = QDir(runtime).absoluteFilePath(display);
    return QFileInfo(path).canonicalFilePath();
}
}

int main(int argc, char **argv)
{
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Display a border while a configured NetworkManager VPN is active."));
    const QCommandLineOption helpOption(QStringLiteral("help"), QStringLiteral("Show usage information."));
    const QCommandLineOption versionOption(QStringLiteral("version"), QStringLiteral("Show the application version."));
    const QCommandLineOption configOption(QStringLiteral("config"), QStringLiteral("Use an alternative INI file."),
                                          QStringLiteral("path"));
    const QCommandLineOption previewOption(QStringLiteral("preview"), QStringLiteral("Show the border independently of VPN state."));
    parser.addOptions({helpOption, versionOption, configOption, previewOption});
    if (!parser.parse(arguments) || !parser.positionalArguments().isEmpty()) {
        const auto error = parser.errorText().isEmpty() ? QStringLiteral("Unexpected positional arguments.")
                                                        : parser.errorText();
        return startupError(2, error + QStringLiteral(" Use --help for usage."));
    }
    if (parser.isSet(helpOption)) {
        QTextStream(stdout) << parser.helpText().replace(QStringLiteral("<executable_name>"), QStringLiteral("vpn-border"));
        return 0;
    }
    if (parser.isSet(versionOption)) {
        QTextStream(stdout) << "vpn-border " << VPN_BORDER_VERSION << '\n';
        return 0;
    }

    const bool preview = parser.isSet(previewOption);
    const bool explicitPath = parser.isSet(configOption);
    const auto path = explicitPath ? parser.value(configOption) : defaultConfigPath();
    const auto config = loadConfig(path, preview, explicitPath);
    if (const auto *error = std::get_if<QString>(&config))
        return startupError(configError, *error);

    const auto display = displayPath();
    if (display.isEmpty()) {
        return startupError(noSession, QStringLiteral("Wayland display unavailable. "
                                                      "Check WAYLAND_DISPLAY and XDG_RUNTIME_DIR in the graphical session."));
    }

    // Start the Unix signal handling before Qt can create any threads.
    sigset_t signalsToHandle;
    sigemptyset(&signalsToHandle);
    sigaddset(&signalsToHandle, SIGINT);
    sigaddset(&signalsToHandle, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &signalsToHandle, nullptr) != 0)
        return startupError(1, QStringLiteral("Could not block shutdown signals."));
    const int signalFd = signalfd(-1, &signalsToHandle, SFD_CLOEXEC | SFD_NONBLOCK);
    if (signalFd < 0)
        return startupError(1, QStringLiteral("Could not initialize shutdown signal handling."));

    const auto name = QCryptographicHash::hash(display.toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const auto lockPrefix = preview ? QStringLiteral("/vpn-border-preview-") : QStringLiteral("/vpn-border-");
    QLockFile lock(runtime + lockPrefix + QString::fromLatin1(name) + QStringLiteral(".lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) {
        close(signalFd);
        if (lock.error() == QLockFile::LockFailedError) {
            return startupError(configError, preview
                ? QStringLiteral("A vpn-border preview is already running on this Wayland display.")
                : QStringLiteral("vpn-border is already running on this Wayland display."));
        }
        return startupError(1, QStringLiteral("Could not create the vpn-border runtime lock."));
    }

    qputenv("QT_QPA_PLATFORM", "wayland");
    // Qt can register with the desktop portal during platform initialization.
    QGuiApplication::setDesktopFileName(QStringLiteral(VPN_BORDER_DESKTOP_ID));
    int guiArgc = 1;
    QGuiApplication app(guiArgc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("vpn-border"));
    QCoreApplication::setApplicationVersion(QStringLiteral(VPN_BORDER_VERSION));
    QGuiApplication::setQuitOnLastWindowClosed(false);
    if (!waylandSupportsLayerShell()) {
        close(signalFd);
        return startupError(unavailable, QStringLiteral("The Wayland compositor does not advertise zwlr_layer_shell_v1."));
    }

    QSocketNotifier stop(signalFd, QSocketNotifier::Read);
    QObject::connect(&stop, &QSocketNotifier::activated, &app, [&stop, signalFd] {
        signalfd_siginfo signalInfo{};
        if (read(signalFd, &signalInfo, sizeof(signalInfo)) == sizeof(signalInfo)) {
            stop.setEnabled(false);
            QCoreApplication::quit();
        }
    });
    BorderManager borders(std::get<Config>(config).border);
    qInfo().noquote() << "vpn-border" << VPN_BORDER_VERSION << (preview ? "starting in preview mode." : "starting.");
    std::unique_ptr<VpnMonitor> monitor;
    if (preview) {
        QTimer::singleShot(0, &borders, [&borders] { borders.setVisible(true); });
    } else {
        monitor = std::make_unique<VpnMonitor>(std::get<Config>(config).vpnUuid);
        QObject::connect(monitor.get(), &VpnMonitor::visibilityChanged, &borders, &BorderManager::setVisible);
        QObject::connect(monitor.get(), &VpnMonitor::configurationError, &app, [](const QString &message) {
            QCoreApplication::exit(startupError(configError, message));
        });
        monitor->start();
    }
    const int exitCode = app.exec();
    borders.setVisible(false);
    stop.setEnabled(false);
    close(signalFd);
    qInfo() << "vpn-border stopped.";
    return exitCode;
}
