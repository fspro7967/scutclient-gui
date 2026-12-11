// SPDX-License-Identifier: AGPL-3.0-or-later
// 日志列表模型（QML 单例 LogModel）。模型本身就是过滤后的视图：
// 只暴露 level <= minLevel 且匹配 filterText 的条目。
#pragma once

#include "logparser.h"

#include <QAbstractListModel>
#include <QList>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

class LogModel : public QAbstractListModel
{
    Q_OBJECT
    QML_NAMED_ELEMENT(LogModel)
    QML_SINGLETON

    Q_PROPERTY(int minLevel READ minLevel WRITE setMinLevel NOTIFY minLevelChanged)
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterTextChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY totalCountChanged)

public:
    enum Roles {
        TimeRole = Qt::UserRole + 1,
        CategoryRole,
        LevelRole,
        LevelNameRole,
        MessageRole,
    };
    Q_ENUM(Roles)

    static constexpr int MaxEntries = 5000;

    struct Entry
    {
        QString time;     // HH:mm:ss
        QString category; // ALL/INIT/8021X/DRCOM/GUI/RAW
        int level = LogParser::LevelInfo;
        QString message;
    };

    // 故意不提供默认实参：可默认构造的 QML_SINGLETON 会被 QML 引擎自行 new 一份，
    // 从而绕过 create() 与 main() 中的实例。
    explicit LogModel(QObject *parent);
    ~LogModel() override;

    static LogModel *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static LogModel *instance() { return s_instance; }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int minLevel() const { return m_minLevel; }
    void setMinLevel(int level);
    QString filterText() const { return m_filterText; }
    void setFilterText(const QString &text);
    int count() const { return int(m_visible.size()); }
    int totalCount() const { return int(m_entries.size()); }

    // 追加一条后端日志（time 为空时使用当前时间）
    void appendEntry(const LogParser::LogEntry &entry);
    void append(const Entry &entry);

    Q_INVOKABLE void clear();
    // 当前视图（过滤后）的纯文本，每行 "[HH:mm:ss][CAT  ][LVL] message"
    Q_INVOKABLE QString allText() const;
    // 把 allText() 写入本地文件
    Q_INVOKABLE bool exportTo(const QUrl &file) const;
    // 前端自身事件，category=GUI
    Q_INVOKABLE void appendGui(const QString &msg, int level = 2);

    // 便于测试 / 调试：是否有任一条目（不考虑过滤）的消息包含 text
    bool containsMessage(const QString &text) const;
    const QList<Entry> &entries() const { return m_entries; }

signals:
    void minLevelChanged();
    void filterTextChanged();
    void countChanged();
    void totalCountChanged();
    void entryAppended();

private:
    bool accepts(const Entry &e) const;
    void rebuildVisible();
    static QString formatEntry(const Entry &e);

    // m_entries[i] 的全局序号为 m_baseSeq + i；m_visible 保存可见条目的全局序号（递增）
    QList<Entry> m_entries;
    QList<qint64> m_visible;
    qint64 m_baseSeq = 0;
    int m_minLevel = LogParser::LevelTrace;
    QString m_filterText;

    inline static LogModel *s_instance = nullptr;
};
