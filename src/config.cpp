#include "config.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <cmath>

QString defaultConfigPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/vpn-border/config.ini");
}

std::variant<Config, QString> loadConfig(const QString &path, bool preview, bool explicitPath)
{
    const auto error = [&path](const QString &message) { return path + QStringLiteral(": ") + message; };
    if (preview && !explicitPath && !QFileInfo::exists(path))
        return Config{};

    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        return error(QStringLiteral("Cannot read configuration. Create it from config.ini.example."));
    QSettings settings(path, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);

    const auto uuid = settings.value(QStringLiteral("vpn/uuid")).toString();
    Config config;
    if (settings.status() != QSettings::NoError)
        return error(QStringLiteral("Cannot parse the INI configuration."));
    if (!preview) {
        static const QRegularExpression uuidPattern(
            QStringLiteral(R"(\A[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\z)"),
            QRegularExpression::CaseInsensitiveOption);
        config.vpnUuid = QUuid(uuid);
        if (!uuidPattern.match(uuid).hasMatch() || config.vpnUuid.isNull()) {
            return error(QStringLiteral("Set [vpn] uuid to a nonzero NetworkManager connection UUID. "
                                        "Run nmcli -f NAME,UUID,TYPE connection show to find it."));
        }
    }

    if (settings.contains(QStringLiteral("border/color"))) {
        const auto color = settings.value(QStringLiteral("border/color")).toString();
        static const QRegularExpression colorPattern(QStringLiteral(R"(\A#[0-9A-Fa-f]{6}\z)"));
        if (!colorPattern.match(color).hasMatch())
            return error(QStringLiteral("Set [border] color to a hex RGB value such as #FFB74D."));
        config.border.color = QColor::fromString(color);
    }
    if (settings.contains(QStringLiteral("border/thickness"))) {
        bool ok = false;
        const auto thickness = settings.value(QStringLiteral("border/thickness")).toString().toInt(&ok);
        if (!ok || thickness < 1 || thickness > 64)
            return error(QStringLiteral("Set [border] thickness to a whole number from 1 to 64 logical pixels."));
        config.border.thickness = thickness;
    }
    if (settings.contains(QStringLiteral("border/opacity"))) {
        bool ok = false;
        const auto opacity = settings.value(QStringLiteral("border/opacity")).toString().toDouble(&ok);
        // Keep at least one alpha step in the 8-bit Wayland raster buffer.
        if (!ok || !std::isfinite(opacity) || opacity < 1.0 / 255.0 || opacity > 1.0)
            return error(QStringLiteral("Set [border] opacity to a number from 1/255 to 1 (for example 0.004 or 0.5)."));
        config.border.opacity = opacity;
    }
    if (settings.status() != QSettings::NoError)
        return error(QStringLiteral("Cannot parse the INI configuration."));
    return config;
}
