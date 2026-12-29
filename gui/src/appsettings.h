// SPDX-License-Identifier: AGPL-3.0-or-later
// 持久化设置（QML 单例 AppSettings）。每个属性写入即保存到 QSettings
// （组织 "scutclient"，应用 "scutclient-gui"）。
#pragma once

#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

class AppSettings : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(AppSettings)
    QML_SINGLETON

    Q_PROPERTY(QString username READ username WRITE setUsername NOTIFY usernameChanged)
    // 身份："undergraduate"（本科生，每天 0:00–6:00 断网）或 "graduate"（研究生，全天不断网）
    Q_PROPERTY(QString identity READ identity WRITE setIdentity NOTIFY identityChanged)
    Q_PROPERTY(bool rememberPassword READ rememberPassword WRITE setRememberPassword NOTIFY rememberPasswordChanged)
    // 自动识别网卡；打开时 iface 记录上次成功使用的网卡，仅作为排序依据之一
    Q_PROPERTY(bool autoIface READ autoIface WRITE setAutoIface NOTIFY autoIfaceChanged)
    // 连接时从系统已保存的有线/拨号配置里挑选并启用；profile 记录上次认证成功的配置 UUID
    Q_PROPERTY(bool autoProfile READ autoProfile WRITE setAutoProfile NOTIFY autoProfileChanged)
    Q_PROPERTY(QString iface READ iface WRITE setIface NOTIFY ifaceChanged)
    Q_PROPERTY(QString dns READ dns WRITE setDns NOTIFY dnsChanged)
    Q_PROPERTY(QString hostname READ hostname WRITE setHostname NOTIFY hostnameChanged)
    Q_PROPERTY(QString udpServer READ udpServer WRITE setUdpServer NOTIFY udpServerChanged)
    Q_PROPERTY(QString clientVersion READ clientVersion WRITE setClientVersion NOTIFY clientVersionChanged)
    Q_PROPERTY(QString hash READ hash WRITE setHash NOTIFY hashChanged)
    Q_PROPERTY(QString netTime READ netTime WRITE setNetTime NOTIFY netTimeChanged)
    Q_PROPERTY(QString onlineHook READ onlineHook WRITE setOnlineHook NOTIFY onlineHookChanged)
    Q_PROPERTY(QString offlineHook READ offlineHook WRITE setOfflineHook NOTIFY offlineHookChanged)
    Q_PROPERTY(int debugLevel READ debugLevel WRITE setDebugLevel NOTIFY debugLevelChanged)
    Q_PROPERTY(QString backendPath READ backendPath WRITE setBackendPath NOTIFY backendPathChanged)
    Q_PROPERTY(bool autoConnect READ autoConnect WRITE setAutoConnect NOTIFY autoConnectChanged)
    Q_PROPERTY(bool minimizeToTray READ minimizeToTray WRITE setMinimizeToTray NOTIFY minimizeToTrayChanged)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(QString mockScenario READ mockScenario WRITE setMockScenario NOTIFY mockScenarioChanged)
    Q_PROPERTY(QString password READ password WRITE setPassword NOTIFY passwordChanged)

public:
    // 默认值（也用于 resetAdvanced）
    static QString defaultDns() { return QStringLiteral("222.201.130.30"); }
    static QString defaultUdpServer() { return QStringLiteral("202.38.210.131"); }
    static QString defaultClientVersion() { return QStringLiteral("4472434f4d0096022a"); }
    static QString defaultHash() { return QStringLiteral("2ec15ad258aee9604b18f2f8114da38db16efd00"); }
    static QString defaultHostname();
    static constexpr int DefaultDebugLevel = 2;

    // 故意不提供默认实参：可默认构造的 QML_SINGLETON 会被 QML 引擎自行 new 一份，
    // 从而绕过 create() 与 main() 中的实例。
    explicit AppSettings(QObject *parent);
    ~AppSettings() override;

    static AppSettings *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static AppSettings *instance() { return s_instance; }

    QString username() const { return m_username; }
    void setUsername(const QString &v);
    QString identity() const { return m_identity; }
    void setIdentity(const QString &v);
    bool isUndergraduate() const { return m_identity == QLatin1String("undergraduate"); }
    bool rememberPassword() const { return m_rememberPassword; }
    void setRememberPassword(bool v);
    bool autoIface() const { return m_autoIface; }
    void setAutoIface(bool v);
    bool autoProfile() const { return m_autoProfile; }
    void setAutoProfile(bool v);
    QString profile() const { return m_profile; }
    void setProfile(const QString &v);
    QString iface() const { return m_iface; }
    void setIface(const QString &v);
    QString dns() const { return m_dns; }
    void setDns(const QString &v);
    QString hostname() const { return m_hostname; }
    void setHostname(const QString &v);
    QString udpServer() const { return m_udpServer; }
    void setUdpServer(const QString &v);
    QString clientVersion() const { return m_clientVersion; }
    void setClientVersion(const QString &v);
    QString hash() const { return m_hash; }
    void setHash(const QString &v);
    QString netTime() const { return m_netTime; }
    void setNetTime(const QString &v);
    QString onlineHook() const { return m_onlineHook; }
    void setOnlineHook(const QString &v);
    QString offlineHook() const { return m_offlineHook; }
    void setOfflineHook(const QString &v);
    int debugLevel() const { return m_debugLevel; }
    void setDebugLevel(int v);
    QString backendPath() const { return m_backendPath; }
    void setBackendPath(const QString &v);
    bool autoConnect() const { return m_autoConnect; }
    void setAutoConnect(bool v);
    bool minimizeToTray() const { return m_minimizeToTray; }
    void setMinimizeToTray(bool v);
    QString theme() const { return m_theme; }
    void setTheme(const QString &v);
    QString mockScenario() const { return m_mockScenario; }
    void setMockScenario(const QString &v);
    QString password() const { return m_password; }
    void setPassword(const QString &v);

    // dns/hostname/udpServer/clientVersion/hash/netTime/hooks/debugLevel 恢复默认
    Q_INVOKABLE void resetAdvanced();
    // 返回中文问题列表；为空表示可以启动
    Q_INVOKABLE QStringList validate() const;
    // 与 mock 后端支持的场景名一致
    Q_INVOKABLE QStringList mockScenarios() const;

    // 校验辅助（静态，便于测试）
    static bool isValidIPv4(const QString &s);
    static bool isValidNetTime(const QString &s);
    static bool isEvenHex(const QString &s);

signals:
    void usernameChanged();
    void identityChanged();
    void rememberPasswordChanged();
    void autoIfaceChanged();
    void autoProfileChanged();
    void profileChanged();
    void ifaceChanged();
    void dnsChanged();
    void hostnameChanged();
    void udpServerChanged();
    void clientVersionChanged();
    void hashChanged();
    void netTimeChanged();
    void onlineHookChanged();
    void offlineHookChanged();
    void debugLevelChanged();
    void backendPathChanged();
    void autoConnectChanged();
    void minimizeToTrayChanged();
    void themeChanged();
    void mockScenarioChanged();
    void passwordChanged();

private:
    void restrictFilePermissions();
    template<typename T, typename Signal>
    void assign(T &member, const T &value, const char *key, Signal signal);

    QSettings m_settings;
    QString m_username{};
    QString m_identity{};
    bool m_rememberPassword{};
    bool m_autoIface{};
    bool m_autoProfile{};
    QString m_profile{};
    QString m_iface{};
    QString m_dns{};
    QString m_hostname{};
    QString m_udpServer{};
    QString m_clientVersion{};
    QString m_hash{};
    QString m_netTime{};
    QString m_onlineHook{};
    QString m_offlineHook{};
    int m_debugLevel{};
    QString m_backendPath{};
    bool m_autoConnect{};
    bool m_minimizeToTray{};
    QString m_theme{};
    QString m_mockScenario{};
    QString m_password;

    inline static AppSettings *s_instance = nullptr;
};
