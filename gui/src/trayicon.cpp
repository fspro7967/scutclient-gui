// SPDX-License-Identifier: AGPL-3.0-or-later
#include "trayicon.h"

#include "clientcontroller.h"

#include <QApplication>
#include <QJSEngine>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QQmlEngine>
#include <QSystemTrayIcon>
#include <QWindow>

TrayIcon::TrayIcon(ClientController *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_available(QSystemTrayIcon::isSystemTrayAvailable())
{
    if (!s_instance)
        s_instance = this;
    if (!m_available)
        return;

    m_tray = new QSystemTrayIcon(this);
    m_menu = new QMenu();

    m_menu->addAction(QStringLiteral("显示主窗口"), this, &TrayIcon::showWindow);
    m_menu->addSeparator();
    m_connectAction = m_menu->addAction(QStringLiteral("连接"), m_client, &ClientController::start);
    m_disconnectAction = m_menu->addAction(QStringLiteral("断开"), m_client, &ClientController::stop);
    m_menu->addSeparator();
    m_menu->addAction(QStringLiteral("退出"), qApp, &QCoreApplication::quit);
    m_tray->setContextMenu(m_menu);

    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger)
            toggleWindow();
    });
    connect(m_client, &ClientController::runningChanged, this, &TrayIcon::updateState);
    connect(m_client, &ClientController::busyChanged, this, &TrayIcon::updateState);
    connect(m_client, &ClientController::detailTextChanged, this, &TrayIcon::updateTooltip);
    connect(m_client, &ClientController::infoChanged, this, &TrayIcon::updateTooltip);
    connect(m_client, &ClientController::reachChanged, this, &TrayIcon::updateTooltip);
    connect(m_client, &ClientController::stateTextChanged, this, &TrayIcon::updateState);
    connect(m_client, &ClientController::notify, this, [this](const QString &title, const QString &body) {
        m_tray->showMessage(title, body, QSystemTrayIcon::Information, 5000);
    });
    updateState();
}

TrayIcon::~TrayIcon()
{
    delete m_menu;
    if (s_instance == this)
        s_instance = nullptr;
}

TrayIcon *TrayIcon::create(QQmlEngine *, QJSEngine *)
{
    Q_ASSERT_X(s_instance, "TrayIcon::create", "TrayIcon must be created in main() first");
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

void TrayIcon::setWindow(QWindow *window)
{
    m_window = window;
}

void TrayIcon::show()
{
    if (m_tray)
        m_tray->show();
}

void TrayIcon::showWindow()
{
    if (!m_window)
        return;
    if (m_window->windowStates() & Qt::WindowMinimized)
        m_window->setWindowStates(m_window->windowStates() & ~Qt::WindowMinimized);
    m_window->show();
    m_window->raise();
    m_window->requestActivate();
}

void TrayIcon::toggleWindow()
{
    if (!m_window)
        return;
    if (m_window->isVisible() && !(m_window->windowStates() & Qt::WindowMinimized))
        m_window->hide();
    else
        showWindow();
}

QColor TrayIcon::colorForState(int state)
{
    switch (state) {
    case ClientController::Online:
    case ClientController::Direct:
        return QColor(0x22, 0xc5, 0x5e); // 绿
    case ClientController::Starting:
    case ClientController::Connecting:
    case ClientController::Authenticating:
    case ClientController::Reconnecting:
    case ClientController::Waiting:
    case ClientController::Stopping:
        return QColor(0xf5, 0x9e, 0x0b); // 琥珀
    case ClientController::Error:
    case ClientController::NoLink:
        return QColor(0xef, 0x44, 0x44); // 红
    default:
        return QColor(0x94, 0xa3, 0xb8); // 灰
    }
}

QIcon TrayIcon::makeIcon(const QColor &color)
{
    QIcon icon;
    for (int size : { 16, 22, 24, 32, 48, 64, 128, 256 }) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal s = size;

        // 圆形底
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QRectF(s * 0.04, s * 0.04, s * 0.92, s * 0.92));

        // 白色 Wi-Fi/信号弧线 + 圆点，表示“网络”
        QPen pen(Qt::white);
        pen.setCapStyle(Qt::RoundCap);
        pen.setWidthF(qMax(1.5, s * 0.085));
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        const QPointF c(s * 0.5, s * 0.68);
        for (int i = 1; i <= 2; ++i) {
            const qreal r = s * (0.13 + 0.14 * i);
            p.drawArc(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), 45 * 16, 90 * 16);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        const qreal dot = qMax(1.5, s * 0.075);
        p.drawEllipse(c, dot, dot);
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

void TrayIcon::updateState()
{
    if (!m_tray)
        return;
    m_tray->setIcon(makeIcon(m_client->degraded() ? QColor(0xf5, 0x9e, 0x0b) : colorForState(m_client->state())));
    const bool running = m_client->running();
    m_connectAction->setEnabled(!running && !m_client->busy());
    m_disconnectAction->setEnabled(running);
    updateTooltip();
}

void TrayIcon::updateTooltip()
{
    if (!m_tray)
        return;
    QString tip = QStringLiteral("scutclient · %1").arg(m_client->stateText());
    if (m_client->state() == ClientController::Online && !m_client->localIp().isEmpty())
        tip += QStringLiteral("\nIP：%1").arg(m_client->localIp());
    const QString detail = m_client->degraded() ? m_client->reachText() : m_client->detailText();
    if (!detail.isEmpty())
        tip += QLatin1Char('\n') + detail;
    m_tray->setToolTip(tip);
}
