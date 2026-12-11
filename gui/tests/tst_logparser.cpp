// SPDX-License-Identifier: AGPL-3.0-or-later
// LogParser（以及同属核心库的 Capability 解析）单元测试。
#include "capability.h"
#include "logparser.h"

#include <QtTest>

using namespace LogParser;

Q_DECLARE_METATYPE(LogParser::EventKind)

namespace {

// 按后端 tracelog.c 的格式拼一行：[%s][%-5s][%-3s]:[msg]
QString backendLine(const char *type, const char *level, const QString &msg)
{
    return QStringLiteral("[2026-12-11 20:01:02][%1][%2]:[%3]")
        .arg(QString::fromLatin1(type).leftJustified(5, QLatin1Char(' ')),
             QString::fromLatin1(level).leftJustified(3, QLatin1Char(' ')), msg);
}

QByteArray le32(quint32 v)
{
    QByteArray b(4, '\0');
    b[0] = char(v & 0xff);
    b[1] = char((v >> 8) & 0xff);
    b[2] = char((v >> 16) & 0xff);
    b[3] = char((v >> 24) & 0xff);
    return b;
}

} // namespace

class TestLogParser : public QObject
{
    Q_OBJECT

private slots:
    void parseFormatted();
    void parseTrailingSpaceType();
    void parseMessageWithBrackets();
    void parseMalformed_data();
    void parseMalformed();
    void parseCrLfAndNoTrailingBracket();
    void classify_data();
    void classify();
    void classifyRawPermission();
    void classifyInfoOnlyInInit();
    void classifyLogFileWarning();
    void translateAuthError_data();
    void translateAuthError();
    void levelNames();
    void capabilityParse();
};

void TestLogParser::parseFormatted()
{
    const LogEntry e = parseLine(QStringLiteral("[2026-12-11 20:01:02][8021X][INF]:[Server: Success.]\n"));
    QVERIFY(e.formatted);
    QCOMPARE(e.time, QStringLiteral("2026-12-11 20:01:02"));
    QCOMPARE(e.category, QStringLiteral("8021X"));
    QCOMPARE(e.level, int(LevelInfo));
    QCOMPARE(e.message, QStringLiteral("Server: Success."));
    QCOMPARE(e.raw, QStringLiteral("[2026-12-11 20:01:02][8021X][INF]:[Server: Success.]"));

    const LogEntry err = parseLine(QStringLiteral("[2026-12-11 20:01:02][DRCOM][ERROR]:[Client: No response to last heartbeat.]"));
    QVERIFY(err.formatted);
    QCOMPARE(err.category, QStringLiteral("DRCOM"));
    QCOMPARE(err.level, int(LevelError));

    const LogEntry dbg = parseLine(backendLine("DRCOM", "DEBUG", QStringLiteral("Preparing Start packet...")));
    QCOMPARE(dbg.level, int(LevelDebug));
    const LogEntry trc = parseLine(backendLine("8021X", "TRACE", QStringLiteral("00000000 01 02 03")));
    QCOMPARE(trc.level, int(LevelTrace));
}

void TestLogParser::parseTrailingSpaceType()
{
    // "INIT" 与 "ALL" 以 %-5s 输出，带尾随空格
    const LogEntry e = parseLine(QStringLiteral("[2026-12-11 20:01:02][INIT ][INF]:[IP: 10.9.0.2]"));
    QVERIFY(e.formatted);
    QCOMPARE(e.category, QStringLiteral("INIT"));
    QCOMPARE(e.message, QStringLiteral("IP: 10.9.0.2"));

    const LogEntry a = parseLine(QStringLiteral("[2026-12-11 20:01:02][ALL  ][ERROR]:[Exit.]"));
    QVERIFY(a.formatted);
    QCOMPARE(a.category, QStringLiteral("ALL"));
    QCOMPARE(a.level, int(LevelError));
    QCOMPARE(a.message, QStringLiteral("Exit."));
}

void TestLogParser::parseMessageWithBrackets()
{
    const LogEntry e = parseLine(backendLine("DRCOM", "INF", QStringLiteral("Server: Server Information: [通知] a]b: c]")));
    QVERIFY(e.formatted);
    QCOMPARE(e.message, QStringLiteral("Server: Server Information: [通知] a]b: c]"));
    const ParsedEvent ev = LogParser::classify(e);
    QCOMPARE(ev.kind, EventKind::ServerMessage);
    QCOMPARE(ev.arg(0), QStringLiteral("[通知] a]b: c]"));

    // 消息为空
    const LogEntry empty = parseLine(QStringLiteral("[2026-12-11 20:01:02][ALL  ][INF]:[]"));
    QVERIFY(empty.formatted);
    QCOMPARE(empty.message, QString());
}

void TestLogParser::parseMalformed_data()
{
    QTest::addColumn<QString>("line");
    QTest::addColumn<int>("rawLevel");
    QTest::newRow("perror") << QStringLiteral("Unable to open log file: Permission denied") << int(LevelError);
    QTest::newRow("plain") << QStringLiteral("hello world") << int(LevelInfo);
    QTest::newRow("usage") << QStringLiteral("Usage: scutclient --username <username> --password <password> [options...]") << int(LevelInfo);
    QTest::newRow("bad level") << QStringLiteral("[2026-12-11 20:01:02][ALL  ][WARN]:[x]") << int(LevelInfo);
    QTest::newRow("missing colon") << QStringLiteral("[2026-12-11 20:01:02][ALL  ][INF][x]") << int(LevelError);
    QTest::newRow("truncated") << QStringLiteral("[2026-12-11 20:0") << int(LevelInfo);
    QTest::newRow("continuation") << QStringLiteral("second line of a message]") << int(LevelInfo);
}

void TestLogParser::parseMalformed()
{
    QFETCH(QString, line);
    QFETCH(int, rawLevel);
    const LogEntry e = parseLine(line, rawLevel);
    QVERIFY(!e.formatted);
    QCOMPARE(e.category, QStringLiteral("RAW"));
    QCOMPARE(e.level, rawLevel);
    QCOMPARE(e.message, line.trimmed());
    QVERIFY(e.time.isEmpty());
    QCOMPARE(LogParser::classify(e).kind, EventKind::None);
}

void TestLogParser::parseCrLfAndNoTrailingBracket()
{
    const LogEntry e = parseLine(QStringLiteral("[2026-12-11 20:01:02][8021X][INF]:[Logged off.]\r\n"));
    QVERIFY(e.formatted);
    QCOMPARE(e.message, QStringLiteral("Logged off."));

    // 多行消息的第一行没有结尾 ']'
    const LogEntry first = parseLine(QStringLiteral("[2026-12-11 20:01:02][DRCOM][INF]:[Server: Server Information: line1"));
    QVERIFY(first.formatted);
    QCOMPARE(first.message, QStringLiteral("Server: Server Information: line1"));
}

void TestLogParser::classify_data()
{
    QTest::addColumn<QString>("type");
    QTest::addColumn<QString>("level");
    QTest::addColumn<QString>("message");
    QTest::addColumn<EventKind>("kind");
    QTest::addColumn<QStringList>("args");

    auto row = [](const char *name, const char *type, const char *level, const QString &msg,
                  EventKind kind, const QStringList &args = {}) {
        QTest::newRow(name) << QString::fromLatin1(type) << QString::fromLatin1(level) << msg << kind << args;
    };

    row("banner", "ALL", "INF", QStringLiteral("scutclient built at: Dec 11 2026 20:00:00"), EventKind::Banner,
        { QStringLiteral("Dec 11 2026 20:00:00") });
    row("authored", "ALL", "INF", QStringLiteral("Authored by Scutclient Project"), EventKind::None);
    row("link up", "INIT", "INF", QStringLiteral("eth0 link up."), EventKind::LinkUp, { QStringLiteral("eth0") });
    row("link down", "INIT", "ERROR", QStringLiteral("enp3s0 link down. Please check it."), EventKind::LinkDown,
        { QStringLiteral("enp3s0") });
    row("raw socket eperm", "8021X", "ERROR", QStringLiteral("Unable to create raw socket: Operation not permitted"),
        EventKind::PermissionDenied, { QStringLiteral("Unable to create raw socket: Operation not permitted") });
    row("setsockopt eperm", "8021X", "ERROR", QStringLiteral("setsockopt failed: Operation not permitted"),
        EventKind::PermissionDenied, { QStringLiteral("setsockopt failed: Operation not permitted") });
    row("hostname", "INIT", "INF", QStringLiteral("Hostname: my-pc"), EventKind::Info,
        { QStringLiteral("Hostname"), QStringLiteral("my-pc") });
    row("ip", "INIT", "INF", QStringLiteral("IP: 10.9.0.2"), EventKind::Info,
        { QStringLiteral("IP"), QStringLiteral("10.9.0.2") });
    row("dns", "INIT", "INF", QStringLiteral("DNS: 222.201.130.30"), EventKind::Info,
        { QStringLiteral("DNS"), QStringLiteral("222.201.130.30") });
    row("udp server", "INIT", "INF", QStringLiteral("UDP server: 202.38.210.131"), EventKind::Info,
        { QStringLiteral("UDP server"), QStringLiteral("202.38.210.131") });
    row("mac", "INIT", "INF", QStringLiteral("MAC: 3c:7c:3f:12:ab:cd"), EventKind::Info,
        { QStringLiteral("MAC"), QStringLiteral("3c:7c:3f:12:ab:cd") });
    row("multicast", "8021X", "INF", QStringLiteral("Client: Multcast Start."), EventKind::EapStart,
        { QStringLiteral("Multcast") });
    row("broadcast", "8021X", "INF", QStringLiteral("Client: Broadcast Start."), EventKind::EapStart,
        { QStringLiteral("Broadcast") });
    row("first request", "8021X", "INF", QStringLiteral("Received the first request."), EventKind::FirstRequest);
    row("identity", "8021X", "INF", QStringLiteral("Server: Request Identity."), EventKind::RequestIdentity);
    row("response identity", "8021X", "INF", QStringLiteral("Client: Response Identity."), EventKind::None);
    row("md5", "8021X", "INF", QStringLiteral("Server: Request MD5-Challenge."), EventKind::RequestMd5);
    row("notification", "8021X", "INF", QStringLiteral("Server: Notification: userid error3"),
        EventKind::Notification, { QStringLiteral("userid error3") });
    row("auth failed", "8021X", "ERROR", QStringLiteral("Server: Authentication failed: Username or password invalid."),
        EventKind::AuthFailed, { QStringLiteral("Username or password invalid."), QStringLiteral("用户名或密码错误") });
    row("auth failed unknown", "8021X", "ERROR", QStringLiteral("Server: Authentication failed: Something new."),
        EventKind::AuthFailed, { QStringLiteral("Something new."), QStringLiteral("Something new.") });
    row("eap failure", "8021X", "ERROR", QStringLiteral("Server: Failure."), EventKind::EapFailure);
    row("reconnect failed", "8021X", "ERROR", QStringLiteral("Reconnection failed. Server: errtype=0x08"),
        EventKind::ReconnectFailed, { QStringLiteral("0x08") });
    row("success", "8021X", "INF", QStringLiteral("Server: Success."), EventKind::EapSuccess);
    row("alive resp", "DRCOM", "INF", QStringLiteral("Server: MISC_RESPONSE_FOR_ALIVE. Send MISC_INFO."),
        EventKind::DrcomAliveResp);
    row("info resp", "DRCOM", "INF", QStringLiteral("Server: MISC_RESPONSE_INFO. Send MISC_HEART_BEAT_01."),
        EventKind::DrcomInfoResp);
    row("hb02", "DRCOM", "INF", QStringLiteral("Server: MISC_HEART_BEAT_02. Send MISC_HEART_BEAT_03."), EventKind::None);
    row("hb04", "DRCOM", "INF", QStringLiteral("Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle."),
        EventKind::HeartbeatDone);
    row("hb sent", "DRCOM", "INF", QStringLiteral("Client: Send alive heartbeat."), EventKind::HeartbeatSent);
    row("hb timeout", "DRCOM", "ERROR", QStringLiteral("Client: No response to last heartbeat."),
        EventKind::HeartbeatTimeout);
    row("server info", "DRCOM", "INF", QStringLiteral("Server: Server Information: 欢迎使用校园网"),
        EventKind::ServerMessage, { QStringLiteral("欢迎使用校园网") });
    row("no response", "8021X", "ERROR", QStringLiteral("Error! No Response"), EventKind::NoResponse);
    row("retry 1", "ALL", "INF", QStringLiteral("Retry in 1 secs."), EventKind::RetryIn, { QStringLiteral("1") });
    row("retry 256", "ALL", "INF", QStringLiteral("Retry in 256 secs."), EventKind::RetryIn, { QStringLiteral("256") });
    row("restart", "ALL", "INF", QStringLiteral("Restart authentication."), EventKind::RestartAuth);
    row("waiting", "ALL", "INF", QStringLiteral("Waiting till 06:10. Have a good sleep..."), EventKind::WaitingTill,
        { QStringLiteral("06:10") });
    row("waiting short hour", "ALL", "INF", QStringLiteral("Waiting till 6:10. Have a good sleep..."),
        EventKind::WaitingTill, { QStringLiteral("06:10") });
    row("logoff", "8021X", "INF", QStringLiteral("Client: Send Logoff."), EventKind::LogoffSent);
    row("logged off", "8021X", "INF", QStringLiteral("Logged off."), EventKind::LoggedOff);
    row("exiting", "ALL", "INF", QStringLiteral("Exiting..."), EventKind::Exiting);
    row("exit", "ALL", "ERROR", QStringLiteral("Exit."), EventKind::Exit);
    row("exit dot1x", "8021X", "ERROR", QStringLiteral("Exit."), EventKind::Exit);
    row("generic error", "8021X", "ERROR", QStringLiteral("Unable to initialize 802.1x socket."),
        EventKind::GenericError, { QStringLiteral("Unable to initialize 802.1x socket.") });
    row("user/pass missing", "INIT", "ERROR", QStringLiteral("Please specify username and password!"),
        EventKind::GenericError, { QStringLiteral("Please specify username and password!") });
    row("no such device", "INIT", "ERROR", QStringLiteral("ioctl get if_flag error: No such device"),
        EventKind::GenericError, { QStringLiteral("ioctl get if_flag error: No such device") });
    row("debug packet", "8021X", "DEBUG", QStringLiteral("Packet sent: Packet length: 96 bytes."), EventKind::None);
}

void TestLogParser::classify()
{
    QFETCH(QString, type);
    QFETCH(QString, level);
    QFETCH(QString, message);
    QFETCH(EventKind, kind);
    QFETCH(QStringList, args);

    const LogEntry e = parseLine(backendLine(type.toLatin1().constData(), level.toLatin1().constData(), message));
    QVERIFY2(e.formatted, qPrintable(e.raw));
    QCOMPARE(e.message, message);
    QCOMPARE(e.category, type);
    const ParsedEvent ev = LogParser::classify(e);
    QCOMPARE(int(ev.kind), int(kind));
    QCOMPARE(ev.args, args);
}

void TestLogParser::classifyRawPermission()
{
    // stderr 上的 perror 输出也能识别权限问题
    const LogEntry e = parseLine(QStringLiteral("socket: Operation not permitted"), LevelError);
    QVERIFY(!e.formatted);
    QCOMPARE(LogParser::classify(e).kind, EventKind::PermissionDenied);
}

void TestLogParser::classifyLogFileWarning()
{
    // /tmp/scutclient.log 不可写时后端的 perror 不应被当作错误
    const LogEntry e = parseLine(QStringLiteral("Unable to open log file: Permission denied"), LevelError);
    QCOMPARE(LogParser::classify(e).kind, EventKind::None);
}

void TestLogParser::classifyInfoOnlyInInit()
{
    // 非 INIT 类别的 "IP: x" 不当作 Info
    const LogEntry e = parseLine(backendLine("DRCOM", "INF", QStringLiteral("IP: 1.2.3.4")));
    QCOMPARE(LogParser::classify(e).kind, EventKind::None);
}

void TestLogParser::translateAuthError_data()
{
    QTest::addColumn<QString>("english");
    QTest::addColumn<QString>("chinese");
    QTest::newRow("1") << QStringLiteral("Account does not exist.") << QStringLiteral("账号不存在");
    QTest::newRow("2") << QStringLiteral("Username or password invalid.") << QStringLiteral("用户名或密码错误");
    QTest::newRow("3") << QStringLiteral("This account might be expended.") << QStringLiteral("账号可能已欠费/过期");
    QTest::newRow("4") << QStringLiteral("This account is suspended.") << QStringLiteral("账号已被停用");
    QTest::newRow("5") << QStringLiteral("You are not allowed to perform a radius authentication.")
                       << QStringLiteral("不允许进行 RADIUS 认证");
    QTest::newRow("6") << QStringLiteral("You are not allowed to access the internet now.")
                       << QStringLiteral("当前时段不允许上网");
    QTest::newRow("7") << QStringLiteral("No more time available for this account.") << QStringLiteral("账号时长已用完");
    QTest::newRow("8") << QStringLiteral("You are not allowed to login using current IP/MAC address.")
                       << QStringLiteral("不允许使用当前 IP/MAC 登录");
    QTest::newRow("9") << QStringLiteral("Data usage has reached the limit.") << QStringLiteral("流量已达上限");
    QTest::newRow("10") << QStringLiteral("This account is in use.") << QStringLiteral("账号已在别处登录");
    QTest::newRow("whitespace") << QStringLiteral("  This account is in use.  ") << QStringLiteral("账号已在别处登录");
    QTest::newRow("unknown") << QStringLiteral("Mystery error 42") << QStringLiteral("Mystery error 42");
}

void TestLogParser::translateAuthError()
{
    QFETCH(QString, english);
    QFETCH(QString, chinese);
    QCOMPARE(LogParser::translateAuthError(english), chinese);
}

void TestLogParser::levelNames()
{
    QCOMPARE(levelName(LevelError), QStringLiteral("ERROR"));
    QCOMPARE(levelName(LevelInfo), QStringLiteral("INF"));
    QCOMPARE(levelName(LevelDebug), QStringLiteral("DEBUG"));
    QCOMPARE(levelName(LevelTrace), QStringLiteral("TRACE"));
    QCOMPARE(levelFromName(QStringLiteral("INF ")), int(LevelInfo));
    QCOMPARE(levelFromName(QStringLiteral("bogus")), -1);
}

void TestLogParser::capabilityParse()
{
    using namespace Capability;
    const quint32 netRawAdmin = (1u << CapNetRaw) | (1u << CapNetAdmin);

    // v2，cap_net_raw,cap_net_admin=ep
    QByteArray v2 = le32(0x02000000u | 0x1u) + le32(netRawAdmin) + le32(0) + le32(0) + le32(0);
    FileCaps c = parseVfsCapData(v2);
    QVERIFY(c.valid);
    QCOMPARE(c.revision, 2);
    QVERIFY(c.effective);
    QVERIFY(c.hasPermitted(CapNetRaw));
    QVERIFY(c.grants(CapNetRaw));
    QVERIFY(c.grants(CapNetAdmin));

    // v2，只有 p 没有 e
    QByteArray v2p = le32(0x02000000u) + le32(netRawAdmin) + le32(0) + le32(0) + le32(0);
    c = parseVfsCapData(v2p);
    QVERIFY(c.valid);
    QVERIFY(!c.effective);
    QVERIFY(!c.grants(CapNetRaw));

    // v2，effective 但只有 cap_net_admin
    QByteArray v2a = le32(0x02000000u | 0x1u) + le32(1u << CapNetAdmin) + le32(0) + le32(0) + le32(0);
    QVERIFY(!parseVfsCapData(v2a).grants(CapNetRaw));

    // v3，rootid=0
    QByteArray v3 = le32(0x03000000u | 0x1u) + le32(1u << CapNetRaw) + le32(0) + le32(0) + le32(0) + le32(0);
    c = parseVfsCapData(v3);
    QVERIFY(c.valid);
    QCOMPARE(c.revision, 3);
    QVERIFY(c.grants(CapNetRaw));

    // v3，rootid≠0（属于其它用户命名空间）
    QByteArray v3ns = le32(0x03000000u | 0x1u) + le32(1u << CapNetRaw) + le32(0) + le32(0) + le32(0) + le32(100000);
    c = parseVfsCapData(v3ns);
    QVERIFY(c.valid);
    QCOMPARE(c.rootId, 100000u);
    QVERIFY(!c.grants(CapNetRaw));

    // v1
    QByteArray v1 = le32(0x01000000u | 0x1u) + le32(1u << CapNetRaw) + le32(0);
    QVERIFY(parseVfsCapData(v1).grants(CapNetRaw));

    // 非法：长度不匹配、未知版本、过短
    QVERIFY(!parseVfsCapData(v2.left(16)).valid);
    QVERIFY(!parseVfsCapData(le32(0x05000000u) + le32(0) + le32(0)).valid);
    QVERIFY(!parseVfsCapData(QByteArray("ab")).valid);

    // 不存在的文件
    QVERIFY(!readFileCaps(QStringLiteral("/nonexistent/scutclient")).valid);
}

QTEST_GUILESS_MAIN(TestLogParser)
#include "tst_logparser.moc"
