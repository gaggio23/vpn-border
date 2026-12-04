#pragma once

#include <QColor>
#include <QString>
#include <QUuid>
#include <variant>

struct Appearance {
    QColor color{0xFF, 0xB7, 0x4D};
    int thickness = 3;
    double opacity = 1.0;
};

struct Config {
    QUuid vpnUuid;
    Appearance border;
};

QString defaultConfigPath();
std::variant<Config, QString> loadConfig(const QString &path, bool preview,
                                         bool explicitPath);
