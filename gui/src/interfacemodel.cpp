// SPDX-License-Identifier: AGPL-3.0-or-later
#include "interfacemodel.h"

#include <QJSEngine>
#include <QQmlEngine>

InterfaceModel::InterfaceModel(QObject *parent)
    : QAbstractListModel(parent)
{
    if (!s_instance)
        s_instance = this;
    m_items = scan();
}

InterfaceModel::~InterfaceModel()
{
    if (s_instance == this)
        s_instance = nullptr;
}

InterfaceModel *InterfaceModel::create(QQmlEngine *, QJSEngine *)
{
    Q_ASSERT_X(s_instance, "InterfaceModel::create", "InterfaceModel must be created in main() first");
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

QList<InterfaceModel::Iface> InterfaceModel::scan()
{
    QList<Iface> list = Platform::interfaces();
    for (Iface &it : list) {
        const QString kind = it.isWireless ? QStringLiteral("无线")
                           : it.isVirtual  ? QStringLiteral("虚拟")
                                           : QStringLiteral("有线");
        const QString status = it.isRunning ? QStringLiteral("已连接")
                             : it.isUp      ? QStringLiteral("未插网线")
                                            : QStringLiteral("已禁用");
        it.label = QStringLiteral("%1 · %2 · %3").arg(it.displayName, kind, status);
    }
    return list;
}

QString InterfaceModel::defaultInterfaceName()
{
    const QList<Iface> list = scan();
    const Iface *firstWired = nullptr;
    for (const Iface &it : list) {
        if (it.isWireless || it.isVirtual)
            continue;
        if (it.isRunning)
            return it.name;
        if (!firstWired)
            firstWired = &it;
    }
    return firstWired ? firstWired->name : QStringLiteral("eth0");
}

QList<NicSelector::Nic> InterfaceModel::probe(const QString &udpServer)
{
    QList<NicSelector::Nic> nics;
    for (const Iface &it : Platform::interfaces()) {
        NicSelector::Nic n;
        n.name = it.name;
        n.mac = it.mac;
        n.ipv4 = it.ipv4;
        n.isRunning = it.isRunning;
        n.isWireless = it.isWireless;
        n.isVirtual = it.isVirtual;
        nics << n;
    }
    Platform::probeDetails(nics, udpServer);
    return nics;
}

QString InterfaceModel::displayName(const QString &name) const
{
    for (const Iface &it : m_items) {
        if (it.name == name)
            return it.displayName;
    }
    return name;
}

int InterfaceModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant InterfaceModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
        return {};
    const Iface &it = m_items.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:       return it.name;
    case MacRole:        return it.mac;
    case Ipv4Role:       return it.ipv4;
    case IsUpRole:       return it.isUp;
    case IsRunningRole:  return it.isRunning;
    case IsWirelessRole: return it.isWireless;
    case IsVirtualRole:  return it.isVirtual;
    case LabelRole:      return it.label;
    }
    return {};
}

QHash<int, QByteArray> InterfaceModel::roleNames() const
{
    return {
        { NameRole, "name" },
        { MacRole, "mac" },
        { Ipv4Role, "ipv4" },
        { IsUpRole, "isUp" },
        { IsRunningRole, "isRunning" },
        { IsWirelessRole, "isWireless" },
        { IsVirtualRole, "isVirtual" },
        { LabelRole, "label" },
    };
}

void InterfaceModel::refresh()
{
    const int old = count();
    beginResetModel();
    m_items = scan();
    endResetModel();
    Q_UNUSED(old)
    // 数量不变也要通知：QML 中依赖 count 的绑定（如网卡连接状态）需要在每次扫描后重新求值
    emit countChanged();
}

int InterfaceModel::indexOf(const QString &name) const
{
    for (qsizetype i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).name == name)
            return int(i);
    }
    return -1;
}
