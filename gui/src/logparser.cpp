// SPDX-License-Identifier: AGPL-3.0-or-later
#include "logparser.h"

#include <QHash>
#include <QRegularExpression>

namespace LogParser {

namespace {

// [2026-12-11 20:01:02][8021X][INF]:[message]
// TYPE 用 %-5s 左对齐（"INIT "），LVL 用 %-3s（"INF"/"ERROR"）。
// message 可能包含 ']'、':'，因此正文一直取到行尾，再去掉最后一个 ']'。
const QRegularExpression &lineRegex()
{
    static const QRegularExpression re(
        QStringLiteral(R"(^\[([^\[\]]+)\]\[([A-Za-z0-9]+) *\]\[([A-Za-z]+) *\]:\[(.*)$)"));
    return re;
}

QString stripLineEnd(QString s)
{
    while (s.endsWith(QLatin1Char('\n')) || s.endsWith(QLatin1Char('\r')))
        s.chop(1);
    return s;
}

} // namespace

QString levelName(int level)
{
    switch (level) {
    case LevelNone:  return QStringLiteral("NONE");
    case LevelError: return QStringLiteral("ERROR");
    case LevelInfo:  return QStringLiteral("INF");
    case LevelDebug: return QStringLiteral("DEBUG");
    case LevelTrace: return QStringLiteral("TRACE");
    }
    return QStringLiteral("INF");
}

int levelFromName(const QString &name)
{
    const QString n = name.trimmed().toUpper();
    if (n == QLatin1String("NONE"))  return LevelNone;
    if (n == QLatin1String("ERROR")) return LevelError;
    if (n == QLatin1String("INF") || n == QLatin1String("INFO")) return LevelInfo;
    if (n == QLatin1String("DEBUG")) return LevelDebug;
    if (n == QLatin1String("TRACE")) return LevelTrace;
    return -1;
}

LogEntry parseLine(const QString &line, int rawLevel)
{
    LogEntry e;
    e.raw = stripLineEnd(line);

    const QRegularExpressionMatch m = lineRegex().match(e.raw);
    const int lvl = m.hasMatch() ? levelFromName(m.captured(3)) : -1;
    if (lvl < 0) {
        // 非格式化行：perror 输出、TRACE 之外的杂项、或多行消息的续行
        e.formatted = false;
        e.category = QStringLiteral("RAW");
        e.level = rawLevel;
        e.message = e.raw.trimmed();
        return e;
    }

    e.formatted = true;
    e.time = m.captured(1);
    e.category = m.captured(2).toUpper();
    e.level = lvl;
    QString msg = m.captured(4);
    // 后端以 "]\n" 结束一条日志；若消息本身含换行，第一行可能没有结尾 ']'
    if (msg.endsWith(QLatin1Char(']')))
        msg.chop(1);
    e.message = msg;
    return e;
}

QString translateAuthError(const QString &english)
{
    static const QHash<QString, QString> map = {
        { QStringLiteral("Account does not exist."), QStringLiteral("账号不存在") },
        { QStringLiteral("Username or password invalid."), QStringLiteral("用户名或密码错误") },
        { QStringLiteral("This account might be expended."), QStringLiteral("账号可能已欠费/过期") },
        { QStringLiteral("This account is suspended."), QStringLiteral("账号已被停用") },
        { QStringLiteral("You are not allowed to perform a radius authentication."),
          QStringLiteral("不允许进行 RADIUS 认证") },
        { QStringLiteral("You are not allowed to access the internet now."),
          QStringLiteral("当前时段不允许上网") },
        { QStringLiteral("No more time available for this account."), QStringLiteral("账号时长已用完") },
        { QStringLiteral("You are not allowed to login using current IP/MAC address."),
          QStringLiteral("不允许使用当前 IP/MAC 登录") },
        { QStringLiteral("Data usage has reached the limit."), QStringLiteral("流量已达上限") },
        { QStringLiteral("This account is in use."), QStringLiteral("账号已在别处登录") },
    };
    const QString key = english.trimmed();
    return map.value(key, key);
}

ParsedEvent classify(const LogEntry &entry)
{
    ParsedEvent ev;
    const QString &msg = entry.message;

    auto make = [&ev](EventKind k, QStringList args = {}) {
        ev.kind = k;
        ev.args = std::move(args);
        return ev;
    };
    auto after = [&msg](QLatin1StringView prefix) { return msg.mid(prefix.size()); };

    // 权限问题可能出现在任何来源（包括 stderr 的 perror），优先判断
    if (msg.contains(QLatin1String("Operation not permitted")))
        return make(EventKind::PermissionDenied, { msg });

    if (!entry.formatted)
        return ev; // 其余非格式化行没有语义

    static const QRegularExpression linkRe(QStringLiteral(R"(^(\S+) link (up|down)\.)"));
    static const QRegularExpression retryRe(QStringLiteral(R"(^Retry in (\d+) secs?\.)"));
    static const QRegularExpression waitRe(QStringLiteral(R"(^Waiting till (\d{1,2}:\d{2})\.)"));
    static const QRegularExpression reconnRe(QStringLiteral(R"(errtype=(0x[0-9A-Fa-f]+))"));

    // ---- 固定文本 ----
    struct Fixed { const char *text; EventKind kind; };
    static const Fixed fixed[] = {
        { "Client: Multcast Start.", EventKind::EapStart },
        { "Client: Broadcast Start.", EventKind::EapStart },
        { "Received the first request.", EventKind::FirstRequest },
        { "Server: Request Identity.", EventKind::RequestIdentity },
        { "Server: Request MD5-Challenge.", EventKind::RequestMd5 },
        { "Server: Failure.", EventKind::EapFailure },
        { "Server: Success.", EventKind::EapSuccess },
        { "Server: MISC_RESPONSE_FOR_ALIVE. Send MISC_INFO.", EventKind::DrcomAliveResp },
        { "Server: MISC_RESPONSE_INFO. Send MISC_HEART_BEAT_01.", EventKind::DrcomInfoResp },
        { "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.", EventKind::HeartbeatDone },
        { "Client: Send alive heartbeat.", EventKind::HeartbeatSent },
        { "Client: No response to last heartbeat.", EventKind::HeartbeatTimeout },
        { "Error! No Response", EventKind::NoResponse },
        { "Restart authentication.", EventKind::RestartAuth },
        { "Client: Send Logoff.", EventKind::LogoffSent },
        { "Logged off.", EventKind::LoggedOff },
        { "Exiting...", EventKind::Exiting },
        { "Exit.", EventKind::Exit },
    };
    const QString trimmed = msg.trimmed();
    for (const Fixed &f : fixed) {
        if (trimmed == QLatin1String(f.text)) {
            if (f.kind == EventKind::EapStart)
                return make(f.kind, { trimmed.startsWith(QLatin1String("Client: Multcast"))
                                          ? QStringLiteral("Multcast")
                                          : QStringLiteral("Broadcast") });
            return make(f.kind);
        }
    }

    // ---- 带参数的消息 ----
    if (msg.startsWith(QLatin1String("scutclient built at:")))
        return make(EventKind::Banner, { msg.mid(20).trimmed() });

    if (const auto m = linkRe.match(msg); m.hasMatch())
        return make(m.captured(2) == QLatin1String("up") ? EventKind::LinkUp : EventKind::LinkDown,
                    { m.captured(1) });

    static const QLatin1StringView authFailed("Server: Authentication failed: ");
    if (msg.startsWith(authFailed)) {
        const QString reason = after(authFailed).trimmed();
        return make(EventKind::AuthFailed, { reason, translateAuthError(reason) });
    }

    static const QLatin1StringView notification("Server: Notification: ");
    if (msg.startsWith(notification))
        return make(EventKind::Notification, { after(notification).trimmed() });

    static const QLatin1StringView serverInfo("Server: Server Information: ");
    if (msg.startsWith(serverInfo))
        return make(EventKind::ServerMessage, { after(serverInfo).trimmed() });

    if (msg.startsWith(QLatin1String("Reconnection failed."))) {
        const auto m = reconnRe.match(msg);
        return make(EventKind::ReconnectFailed, { m.hasMatch() ? m.captured(1) : QString() });
    }

    if (const auto m = retryRe.match(msg); m.hasMatch())
        return make(EventKind::RetryIn, { m.captured(1) });

    if (const auto m = waitRe.match(msg); m.hasMatch()) {
        QString t = m.captured(1);
        if (t.indexOf(QLatin1Char(':')) == 1)
            t.prepend(QLatin1Char('0'));
        return make(EventKind::WaitingTill, { t });
    }

    // Info 行只在 INIT 类别出现，避免误判 "Server: ..." 之类
    static const char *const infoKeys[] = { "Hostname", "IP", "DNS", "UDP server", "MAC" };
    if (entry.category == QLatin1String("INIT")) {
        for (const char *key : infoKeys) {
            const QString prefix = QLatin1String(key) + QLatin1String(": ");
            if (msg.startsWith(prefix))
                return make(EventKind::Info, { QLatin1String(key), msg.mid(prefix.size()).trimmed() });
        }
    }

    // 后端写不了 /tmp/scutclient.log（如被 root 创建过）时的 perror，只影响文件日志，不影响认证
    if (msg.startsWith(QLatin1String("Unable to open log file")))
        return ev;

    if (entry.level == LevelError)
        return make(EventKind::GenericError, { msg });

    return ev;
}

} // namespace LogParser
