#include "config.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {
constexpr auto sampleUuid = "01234567-89AB-CDEF-8123-456789ABCDEF";
constexpr auto profile = "[vpn]\nuuid=01234567-89AB-CDEF-8123-456789ABCDEF\n";

void writeConfig(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(contents), contents.size());
}
}

class ConfigTest final : public QObject {
    Q_OBJECT

private slots:
    void readsValidValues()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("test.ini"));
        writeConfig(path, QByteArray(profile) + "[border]\ncolor=#12cDEF\nthickness=11\nopacity=0.25\n");
        const auto config = loadConfig(path, false, true);
        QVERIFY2(std::holds_alternative<Config>(config), qPrintable(std::get_if<QString>(&config)
                                                                        ? std::get<QString>(config) : QString()));
        const auto values = std::get<Config>(config);
        QCOMPARE(values.vpnUuid, QUuid(QString::fromLatin1(sampleUuid)));
        QCOMPARE(values.border.color, QColor(0x12, 0xCD, 0xEF));
        QCOMPARE(values.border.thickness, 11);
        QCOMPARE(values.border.opacity, 0.25);
    }

    void defaultsAndPreview()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("test.ini"));
        QVERIFY(std::holds_alternative<Config>(loadConfig(path, true, false)));
        QVERIFY(std::holds_alternative<QString>(loadConfig(path, true, true)));
        QVERIFY(std::holds_alternative<QString>(loadConfig(path, false, false)));
        writeConfig(path, profile);
        const auto config = loadConfig(path, false, false);
        QVERIFY(std::holds_alternative<Config>(config));
        const auto defaults = std::get<Config>(config).border;
        QCOMPARE(defaults.color, QColor(0xFF, 0xB7, 0x4D));
        QCOMPARE(defaults.thickness, 3);
        QCOMPARE(defaults.opacity, 1.0);

        writeConfig(path, "[border]\nthickness=64\nopacity=0.004\n");
        const auto preview = loadConfig(path, true, true);
        QVERIFY(std::holds_alternative<Config>(preview));
        QCOMPARE(std::get<Config>(preview).border.thickness, 64);
        QCOMPARE(std::get<Config>(preview).border.opacity, 0.004);

        writeConfig(path, "[vpn]\nuuid=00000000-0000-0000-0000-000000000000\n");
        QVERIFY(std::holds_alternative<Config>(loadConfig(path, true, true)));
    }

    void rejectsInvalidValues_data()
    {
        QTest::addColumn<QByteArray>("contents");
        QTest::addColumn<QString>("errorText");
        QTest::addColumn<bool>("preview");
        QTest::newRow("missing uuid") << QByteArray("[border]\nthickness=3\n") << QStringLiteral("uuid") << false;
        QTest::newRow("bad uuid") << QByteArray("[vpn]\nuuid=corporate-vpn\n") << QStringLiteral("uuid") << false;
        QTest::newRow("nil uuid") << QByteArray("[vpn]\nuuid=00000000-0000-0000-0000-000000000000\n")
                                  << QStringLiteral("uuid") << false;
        QTest::newRow("trailing uuid text") << (QByteArray(profile).trimmed() + "z\n") << QStringLiteral("uuid") << false;
        QTest::newRow("invalid color") << QByteArray("[border]\ncolor=FFB74D\n") << QStringLiteral("color") << true;
        QTest::newRow("color with alpha") << QByteArray("[border]\ncolor=#AAFFB74D\n") << QStringLiteral("color") << true;
        QTest::newRow("zero thickness") << QByteArray("[border]\nthickness=0\n") << QStringLiteral("thickness") << true;
        QTest::newRow("large thickness") << QByteArray("[border]\nthickness=65\n") << QStringLiteral("thickness") << true;
        QTest::newRow("fractional thickness") << QByteArray("[border]\nthickness=3.5\n") << QStringLiteral("thickness") << true;
        QTest::newRow("negative opacity") << QByteArray("[border]\nopacity=-0.1\n") << QStringLiteral("opacity") << true;
        QTest::newRow("zero opacity") << QByteArray("[border]\nopacity=0\n") << QStringLiteral("opacity") << true;
        QTest::newRow("below one alpha step") << QByteArray("[border]\nopacity=0.0001\n") << QStringLiteral("opacity") << true;
        QTest::newRow("high opacity") << QByteArray("[border]\nopacity=1.1\n") << QStringLiteral("opacity") << true;
        QTest::newRow("nonfinite opacity") << QByteArray("[border]\nopacity=nan\n") << QStringLiteral("opacity") << true;
        QTest::newRow("invalid ini") << QByteArray("[border\nthickness=3\n") << QStringLiteral("parse") << true;
    }

    void rejectsInvalidValues()
    {
        QFETCH(QByteArray, contents);
        QFETCH(QString, errorText);
        QFETCH(bool, preview);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath(QStringLiteral("invalid.ini"));
        writeConfig(path, contents);
        const auto config = loadConfig(path, preview, true);
        QVERIFY(std::holds_alternative<QString>(config));
        QVERIFY2(std::get<QString>(config).contains(errorText), qPrintable(std::get<QString>(config)));
    }

    void usesXdgConfigHome()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto original = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(directory.path()));
        const auto actual = defaultConfigPath();
        if (original.isNull())
            qunsetenv("XDG_CONFIG_HOME");
        else
            qputenv("XDG_CONFIG_HOME", original);
        QCOMPARE(actual, directory.filePath(QStringLiteral("vpn-border/config.ini")));
    }
};

QTEST_GUILESS_MAIN(ConfigTest)
#include "config_test.moc"
