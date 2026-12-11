// SPDX-License-Identifier: AGPL-3.0-or-later
// 纯逻辑：把 scutclient 后端的 stdout/stderr 行解析成结构化条目和语义事件。
// 不依赖 QObject / 事件循环，便于单元测试。
#pragma once

#include <QString>
#include <QStringList>

namespace LogParser {

// 与后端 tracelog.h 中的 LOGLEVEL 数值一致
enum Level {
    LevelNone = 0,
    LevelError = 1,
    LevelInfo = 2,
    LevelDebug = 3,
    LevelTrace = 4,
};

struct LogEntry
{
    QString time;     // 后端时间戳 "YYYY-MM-DD HH:MM:SS"；非格式化行为空
    QString category; // ALL / INIT / 8021X / DRCOM；非格式化行为 "RAW"
    int level = LevelInfo;
    QString message;  // 方括号内的正文（已去掉结尾的 ']'）；非格式化行为整行文本
    QString raw;      // 原始行（已去掉行尾 \r\n）
    bool formatted = false; // 是否符合 `[time][TYPE ][LVL]:[msg]` 格式
};

enum class EventKind {
    None,             // 无语义（普通信息行）
    Banner,           // scutclient built at: ...
    LinkUp,           // args: iface
    LinkDown,         // args: iface
    PermissionDenied, // args: message
    Info,             // args: key, value   (key ∈ Hostname / IP / DNS / UDP server / MAC)
    EapStart,         // args: "Multcast" | "Broadcast"
    FirstRequest,
    RequestIdentity,
    RequestMd5,
    Notification,     // args: text
    AuthFailed,       // args: english, 中文
    EapFailure,
    ReconnectFailed,  // args: errtype (如 "0x08")
    EapSuccess,
    DrcomAliveResp,
    DrcomInfoResp,
    HeartbeatDone,
    HeartbeatSent,
    HeartbeatTimeout,
    ServerMessage,    // args: text
    NoResponse,
    RetryIn,          // args: 秒数字符串
    RestartAuth,
    WaitingTill,      // args: "HH:MM"
    LogoffSent,
    LoggedOff,
    Exiting,
    Exit,
    GenericError,     // args: message
};

struct ParsedEvent
{
    EventKind kind = EventKind::None;
    QStringList args;

    QString arg(int i) const { return i < args.size() ? args.at(i) : QString(); }
};

// 解析一行。rawLevel 是非格式化行（如 stderr 的 perror 输出）使用的级别。
LogEntry parseLine(const QString &line, int rawLevel = LevelInfo);

// 把条目归类为语义事件。
ParsedEvent classify(const LogEntry &entry);

// 认证失败原因（英文）→ 中文；未知原因原样返回。
QString translateAuthError(const QString &english);

// 级别数值 → 名称（"NONE"/"ERROR"/"INF"/"DEBUG"/"TRACE"）
QString levelName(int level);

// 名称 → 级别数值；未知返回 -1
int levelFromName(const QString &name);

} // namespace LogParser
