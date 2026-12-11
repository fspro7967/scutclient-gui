// SPDX-License-Identifier: AGPL-3.0-or-later
#include "logmodel.h"

#include <QFile>
#include <QJSEngine>
#include <QQmlEngine>
#include <QTime>

LogModel::LogModel(QObject *parent)
    : QAbstractListModel(parent)
{
    if (!s_instance)
        s_instance = this;
}

LogModel::~LogModel()
{
    if (s_instance == this)
        s_instance = nullptr;
}

LogModel *LogModel::create(QQmlEngine *, QJSEngine *)
{
    Q_ASSERT_X(s_instance, "LogModel::create", "LogModel must be created in main() first");
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

int LogModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_visible.size());
}

QVariant LogModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return {};
    const Entry &e = m_entries.at(qsizetype(m_visible.at(index.row()) - m_baseSeq));
    switch (role) {
    case TimeRole:      return e.time;
    case CategoryRole:  return e.category;
    case LevelRole:     return e.level;
    case LevelNameRole: return LogParser::levelName(e.level);
    case Qt::DisplayRole:
    case MessageRole:   return e.message;
    }
    return {};
}

QHash<int, QByteArray> LogModel::roleNames() const
{
    return {
        { TimeRole, "time" },
        { CategoryRole, "category" },
        { LevelRole, "level" },
        { LevelNameRole, "levelName" },
        { MessageRole, "message" },
    };
}

bool LogModel::accepts(const Entry &e) const
{
    if (e.level > m_minLevel)
        return false;
    if (m_filterText.isEmpty())
        return true;
    return e.message.contains(m_filterText, Qt::CaseInsensitive)
        || e.category.contains(m_filterText, Qt::CaseInsensitive);
}

void LogModel::rebuildVisible()
{
    const int oldCount = count();
    beginResetModel();
    m_visible.clear();
    for (qsizetype i = 0; i < m_entries.size(); ++i) {
        if (accepts(m_entries.at(i)))
            m_visible.append(m_baseSeq + i);
    }
    endResetModel();
    if (oldCount != count())
        emit countChanged();
}

void LogModel::setMinLevel(int level)
{
    level = qBound(0, level, int(LogParser::LevelTrace));
    if (level == m_minLevel)
        return;
    m_minLevel = level;
    rebuildVisible();
    emit minLevelChanged();
}

void LogModel::setFilterText(const QString &text)
{
    if (text == m_filterText)
        return;
    m_filterText = text;
    rebuildVisible();
    emit filterTextChanged();
}

void LogModel::appendEntry(const LogParser::LogEntry &entry)
{
    Entry e;
    // 后端时间戳 "YYYY-MM-DD HH:MM:SS" → 取 HH:MM:SS
    if (entry.time.size() >= 8)
        e.time = entry.time.right(8);
    e.category = entry.category;
    e.level = entry.level;
    e.message = entry.message;
    append(e);
}

void LogModel::append(const Entry &entryIn)
{
    Entry e = entryIn;
    if (e.time.isEmpty())
        e.time = QTime::currentTime().toString(QStringLiteral("HH:mm:ss"));
    if (e.category.isEmpty())
        e.category = QStringLiteral("RAW");

    const int oldCount = count();
    const int oldTotal = totalCount();

    // 超出上限时丢弃最旧的条目
    if (m_entries.size() >= MaxEntries) {
        if (!m_visible.isEmpty() && m_visible.first() == m_baseSeq) {
            beginRemoveRows(QModelIndex(), 0, 0);
            m_visible.removeFirst();
            m_entries.removeFirst();
            ++m_baseSeq;
            endRemoveRows();
        } else {
            m_entries.removeFirst();
            ++m_baseSeq;
        }
    }

    const qint64 seq = m_baseSeq + m_entries.size();
    if (accepts(e)) {
        const int row = int(m_visible.size());
        beginInsertRows(QModelIndex(), row, row);
        m_entries.append(e);
        m_visible.append(seq);
        endInsertRows();
    } else {
        m_entries.append(e);
    }

    if (oldCount != count())
        emit countChanged();
    if (oldTotal != totalCount())
        emit totalCountChanged();
    emit entryAppended();
}

void LogModel::appendGui(const QString &msg, int level)
{
    Entry e;
    e.category = QStringLiteral("GUI");
    e.level = qBound(0, level, int(LogParser::LevelTrace));
    e.message = msg;
    append(e);
}

void LogModel::clear()
{
    const bool hadVisible = !m_visible.isEmpty();
    const bool hadAny = !m_entries.isEmpty();
    beginResetModel();
    m_baseSeq += m_entries.size();
    m_entries.clear();
    m_visible.clear();
    endResetModel();
    if (hadVisible)
        emit countChanged();
    if (hadAny)
        emit totalCountChanged();
}

QString LogModel::formatEntry(const Entry &e)
{
    return QStringLiteral("[%1][%2][%3] %4")
        .arg(e.time, e.category.leftJustified(5, QLatin1Char(' ')),
             LogParser::levelName(e.level), e.message);
}

QString LogModel::allText() const
{
    QString out;
    for (qint64 seq : m_visible) {
        out += formatEntry(m_entries.at(qsizetype(seq - m_baseSeq)));
        out += QLatin1Char('\n');
    }
    return out;
}

bool LogModel::exportTo(const QUrl &file) const
{
    const QString path = file.isLocalFile() ? file.toLocalFile() : file.toString();
    if (path.isEmpty())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return false;
    const QByteArray bytes = allText().toUtf8();
    return f.write(bytes) == bytes.size();
}

bool LogModel::containsMessage(const QString &text) const
{
    for (const Entry &e : m_entries) {
        if (e.message.contains(text))
            return true;
    }
    return false;
}
