// SPDX-License-Identifier: AGPL-3.0-or-later
// 系统托盘（QML 单例 Tray）：图标随连接状态着色，提供显示/连接/断开/退出菜单，
// 并把 Client.notify 转为托盘气泡通知。
#pragma once

#include <QColor>
#include <QIcon>
#include <QObject>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

class QMenu;
class QAction;
class QQmlEngine;
class QJSEngine;
class QSystemTrayIcon;
class QWindow;
class ClientController;

class TrayIcon : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Tray)
    QML_SINGLETON

    Q_PROPERTY(bool available READ available CONSTANT)

public:
    explicit TrayIcon(ClientController *client, QObject *parent = nullptr);
    ~TrayIcon() override;

    static TrayIcon *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    bool available() const { return m_available; }

    // 关联主窗口（单击托盘切换显隐、菜单“显示主窗口”）
    void setWindow(QWindow *window);
    // 显示托盘图标（available 为 false 时无操作）
    void show();

    // 绘制圆形应用图标（也用作窗口图标）
    static QIcon makeIcon(const QColor &color);
    // 状态 → 托盘颜色
    static QColor colorForState(int state);

public slots:
    void showWindow();
    void toggleWindow();

private:
    void updateState();
    void updateTooltip();

    ClientController *m_client;
    QPointer<QWindow> m_window;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QAction *m_connectAction = nullptr;
    QAction *m_disconnectAction = nullptr;
    bool m_available = false;

    inline static TrayIcon *s_instance = nullptr;
};
