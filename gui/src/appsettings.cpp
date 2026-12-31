// SPDX-License-Identifier: AGPL-3.0-or-later
#include "appsettings.h"

#include <QFile>

#include "interfacemodel.h"
#include "platform.h"

#include <QJSEngine>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSysInfo>

namespace {
// 只接受两种身份；未设置或无法识别时按研究生处理（不按时段断网，与旧版本行为一致）
QString normalizedIdentity(const QString &v)
{
    return v == QLatin1String("undergraduate") ? v : QStringLiteral("graduate");
}
} // namespace

AppSettings::AppSettings(QObject *parent)
    : QObject(parent)
    , m_settings(Platform::settingsFormat(), QSettings::UserScope, QStringLiteral("scutclient"),
                 QStringLiteral("scutclient-gui"))
{
    if (!s_instance)
        s_instance = this;

    auto str = [this](const char *key, const QString &def) {
        return m_settings.value(QLatin1String(key), def).toString();
    };
    auto boolean = [this](const char *key, bool def) {
        return m_settings.value(QLatin1String(key), def).toBool();
    };

    m_username = str("username", QString());
    m_identity = normalizedIdentity(str("identity", QString()));
    m_rememberPassword = boolean("rememberPassword", true);
    m_password = m_rememberPassword ? str("password", QString()) : QString();
    if (!m_password.isEmpty())
        restrictFilePermissions(); // 修正旧版本以 0644 写下的文件
    m_autoIface = boolean("autoIface", true);
    m_autoProfile = boolean("autoProfile", true);
    m_profile = str("profile", QString());
    m_iface = str("iface", QString());
    if (m_iface.isEmpty())
        m_iface = InterfaceModel::defaultInterfaceName();
    m_dns = str("dns", defaultDns());
    m_hostname = str("hostname", defaultHostname());
    m_udpServer = str("udpServer", defaultUdpServer());
    m_clientVersion = str("clientVersion", defaultClientVersion());
    m_hash = str("hash", defaultHash());
    m_netTime = str("netTime", QString());
    m_onlineHook = str("onlineHook", QString());
    m_offlineHook = str("offlineHook", QString());
    m_debugLevel = qBound(0, m_settings.value(QStringLiteral("debugLevel"), DefaultDebugLevel).toInt(), 4);
    m_backendPath = str("backendPath", QString());
    m_autoConnect = boolean("autoConnect", false);
    m_minimizeToTray = boolean("minimizeToTray", true);
    m_theme = str("theme", QStringLiteral("system"));
    m_mockScenario = str("mockScenario", QStringLiteral("success"));
}

AppSettings::~AppSettings()
{
    if (s_instance == this)
        s_instance = nullptr;
}

AppSettings *AppSettings::create(QQmlEngine *, QJSEngine *)
{
    Q_ASSERT_X(s_instance, "AppSettings::create", "AppSettings must be created in main() first");
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

QString AppSettings::defaultHostname()
{
    const QString h = QSysInfo::machineHostName();
    return h.isEmpty() ? QStringLiteral("localhost") : h;
}

// 配置文件里可能有明文密码：只允许本人读写（QSettings 默认按 umask 创建，通常是 0644）
void AppSettings::restrictFilePermissions()
{
    m_settings.sync();
    const QString file = m_settings.fileName();
    if (QFile::exists(file))
        QFile::setPermissions(file, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

template<typename T, typename Signal>
void AppSettings::assign(T &member, const T &value, const char *key, Signal signal)
{
    if (member == value)
        return;
    member = value;
    m_settings.setValue(QLatin1String(key), QVariant::fromValue(value));
    emit (this->*signal)();
}

void AppSettings::setUsername(const QString &v) { assign(m_username, v, "username", &AppSettings::usernameChanged); }
void AppSettings::setIdentity(const QString &v) { assign(m_identity, normalizedIdentity(v), "identity", &AppSettings::identityChanged); }
void AppSettings::setAutoIface(bool v) { assign(m_autoIface, v, "autoIface", &AppSettings::autoIfaceChanged); }
void AppSettings::setAutoProfile(bool v) { assign(m_autoProfile, v, "autoProfile", &AppSettings::autoProfileChanged); }
void AppSettings::setProfile(const QString &v) { assign(m_profile, v, "profile", &AppSettings::profileChanged); }
void AppSettings::setIface(const QString &v) { assign(m_iface, v, "iface", &AppSettings::ifaceChanged); }
void AppSettings::setDns(const QString &v) { assign(m_dns, v, "dns", &AppSettings::dnsChanged); }
void AppSettings::setHostname(const QString &v) { assign(m_hostname, v, "hostname", &AppSettings::hostnameChanged); }
void AppSettings::setUdpServer(const QString &v) { assign(m_udpServer, v, "udpServer", &AppSettings::udpServerChanged); }
void AppSettings::setClientVersion(const QString &v) { assign(m_clientVersion, v, "clientVersion", &AppSettings::clientVersionChanged); }
void AppSettings::setHash(const QString &v) { assign(m_hash, v, "hash", &AppSettings::hashChanged); }
void AppSettings::setNetTime(const QString &v) { assign(m_netTime, v, "netTime", &AppSettings::netTimeChanged); }
void AppSettings::setOnlineHook(const QString &v) { assign(m_onlineHook, v, "onlineHook", &AppSettings::onlineHookChanged); }
void AppSettings::setOfflineHook(const QString &v) { assign(m_offlineHook, v, "offlineHook", &AppSettings::offlineHookChanged); }
void AppSettings::setDebugLevel(int v) { assign(m_debugLevel, v, "debugLevel", &AppSettings::debugLevelChanged); }
void AppSettings::setBackendPath(const QString &v) { assign(m_backendPath, v, "backendPath", &AppSettings::backendPathChanged); }
void AppSettings::setAutoConnect(bool v) { assign(m_autoConnect, v, "autoConnect", &AppSettings::autoConnectChanged); }
void AppSettings::setMinimizeToTray(bool v) { assign(m_minimizeToTray, v, "minimizeToTray", &AppSettings::minimizeToTrayChanged); }
void AppSettings::setTheme(const QString &v) { assign(m_theme, v, "theme", &AppSettings::themeChanged); }
void AppSettings::setMockScenario(const QString &v) { assign(m_mockScenario, v, "mockScenario", &AppSettings::mockScenarioChanged); }

void AppSettings::setRememberPassword(bool v)
{
    if (m_rememberPassword == v)
        return;
    m_rememberPassword = v;
    m_settings.setValue(QStringLiteral("rememberPassword"), v);
    // 关闭“记住密码”时立即从磁盘删除；打开时把当前密码写入
    if (v) {
        m_settings.setValue(QStringLiteral("password"), m_password);
        restrictFilePermissions();
    } else {
        m_settings.remove(QStringLiteral("password"));
    }
    emit rememberPasswordChanged();
}

void AppSettings::setPassword(const QString &v)
{
    if (m_password == v)
        return;
    m_password = v;
    if (m_rememberPassword) {
        m_settings.setValue(QStringLiteral("password"), v);
        restrictFilePermissions();
    }
    emit passwordChanged();
}

void AppSettings::resetAdvanced()
{
    setDns(defaultDns());
    setHostname(defaultHostname());
    setUdpServer(defaultUdpServer());
    setClientVersion(defaultClientVersion());
    setHash(defaultHash());
    setNetTime(QString());
    setOnlineHook(QString());
    setOfflineHook(QString());
    setDebugLevel(DefaultDebugLevel);
}

bool AppSettings::isValidIPv4(const QString &s)
{
    static const QRegularExpression re(QStringLiteral(R"(^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$)"));
    const auto m = re.match(s.trimmed());
    if (!m.hasMatch())
        return false;
    for (int i = 1; i <= 4; ++i) {
        if (m.captured(i).toInt() > 255)
            return false;
    }
    return true;
}

bool AppSettings::isValidNetTime(const QString &s)
{
    // 与后端 sscanf("%hhu:%hhu") 一致：H:MM，小时 < 24，分钟 < 60
    static const QRegularExpression re(QStringLiteral(R"(^(\d{1,2}):(\d{1,2})$)"));
    const auto m = re.match(s.trimmed());
    return m.hasMatch() && m.captured(1).toInt() < 24 && m.captured(2).toInt() < 60;
}

bool AppSettings::isEvenHex(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("^([0-9A-Fa-f]{2})+$"));
    return re.match(s.trimmed()).hasMatch();
}

QStringList AppSettings::validate() const
{
    QStringList problems;
    if (m_username.trimmed().isEmpty())
        problems << QStringLiteral("用户名不能为空");
    if (m_password.isEmpty())
        problems << QStringLiteral("密码不能为空");
    if (!m_autoIface && m_iface.trimmed().isEmpty())
        problems << QStringLiteral("请选择用于认证的网卡");
    if (!m_dns.isEmpty() && !isValidIPv4(m_dns))
        problems << QStringLiteral("DNS 不是有效的 IPv4 地址");
    if (!m_udpServer.isEmpty() && !isValidIPv4(m_udpServer))
        problems << QStringLiteral("认证服务器不是有效的 IPv4 地址");
    if (!m_clientVersion.isEmpty()) {
        if (!isEvenHex(m_clientVersion))
            problems << QStringLiteral("客户端版本必须是偶数长度的十六进制字符串");
        else if (m_clientVersion.trimmed().size() > 128)
            problems << QStringLiteral("客户端版本过长（最多 64 字节）");
    }
    if (!m_hash.isEmpty() && !QRegularExpression(QStringLiteral("^[0-9A-Fa-f]+$")).match(m_hash.trimmed()).hasMatch())
        problems << QStringLiteral("Hash 必须是十六进制字符串");
    // 以下上限来自后端的定长缓冲区，按 UTF-8 字节数计算（超出会导致后端越界）
    if (m_hash.trimmed().toUtf8().size() > 64)
        problems << QStringLiteral("Hash 过长（最多 64 个字符）");
    if (m_hostname.trimmed().toUtf8().size() > 31)
        problems << QStringLiteral("主机名过长（最多 31 字节，一个汉字占 3 字节）");
    if (m_username.trimmed().toUtf8().size() > 31)
        problems << QStringLiteral("用户名过长（最多 31 字节）");
    if (!m_netTime.isEmpty() && !isValidNetTime(m_netTime))
        problems << QStringLiteral("允许上网时间格式应为 H:MM，例如 6:10");
    return problems;
}

QStringList AppSettings::mockScenarios() const
{
    return {
        QStringLiteral("success"),
        QStringLiteral("bad_password"),
        QStringLiteral("no_response"),
        QStringLiteral("link_down"),
        QStringLiteral("no_permission"),
        QStringLiteral("flaky"),
        QStringLiteral("net_time"),
        QStringLiteral("in_use"),
    };
}
