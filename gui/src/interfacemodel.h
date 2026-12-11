// SPDX-License-Identifier: AGPL-3.0-or-later
// 本机网卡列表（QML 单例 InterfaceModel），排除回环接口。
#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

class InterfaceModel : public QAbstractListModel
{
    Q_OBJECT
    QML_NAMED_ELEMENT(InterfaceModel)
    QML_SINGLETON

    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        MacRole,
        Ipv4Role,
        IsUpRole,
        IsRunningRole,
        IsWirelessRole,
        IsVirtualRole,
        LabelRole,
    };
    Q_ENUM(Roles)

    struct Iface
    {
        QString name;
        QString mac;
        QString ipv4;
        bool isUp = false;
        bool isRunning = false;
        bool isWireless = false;
        bool isVirtual = false;
        QString label;
    };

    // 故意不提供默认实参：可默认构造的 QML_SINGLETON 会被 QML 引擎自行 new 一份，
    // 从而绕过 create() 与 main() 中的实例。
    explicit InterfaceModel(QObject *parent);
    ~InterfaceModel() override;

    static InterfaceModel *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_items.size()); }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE int indexOf(const QString &name) const;

    // 枚举本机网卡（不含 lo）
    static QList<Iface> scan();
    // 默认认证网卡：第一个非回环、非无线、非虚拟的以太网口（优先已连接的），找不到返回 "eth0"
    static QString defaultInterfaceName();

signals:
    void countChanged();

private:
    QList<Iface> m_items;

    inline static InterfaceModel *s_instance = nullptr;
};
