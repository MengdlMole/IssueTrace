#include "desk_application.hpp"
#include "app_controller.hpp"
#include "relay_inbox.hpp"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTextStream>
#include <QTimer>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <qqml.h>

#include <cstdint>
#include <memory>

#ifdef Q_OS_MACOS
#include <mach-o/dyld.h>

namespace {
QString deployedBundleContents() {
    std::uint32_t size{};
    _NSGetExecutablePath(nullptr, &size);
    if (!size) return {};
    QByteArray buffer(size, Qt::Uninitialized);
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    QDir contents = QFileInfo(QString::fromUtf8(buffer.constData())).dir();
    if (contents.dirName() != QStringLiteral("MacOS") || !contents.cdUp() ||
        !contents.exists(QStringLiteral("Frameworks/QtCore.framework")) ||
        !contents.exists(QStringLiteral("PlugIns/platforms"))) {
        return {};
    }
    return contents.absolutePath();
}
}  // namespace
#endif

int runDesk(int argc, char** argv, DeskEventLoop scenario) {
#ifdef Q_OS_MACOS
    const auto bundleContents = deployedBundleContents();
    if (!bundleContents.isEmpty()) {
        qputenv("QT_PLUGIN_PATH", (bundleContents + QStringLiteral("/PlugIns")).toUtf8());
    }
#endif
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("IssueTrace"));
    QApplication::setApplicationDisplayName(QStringLiteral("IssueTrace Desk"));
    QApplication::setOrganizationName(QStringLiteral("IssueTrace"));
    QApplication::setWindowIcon(
        QIcon(QStringLiteral(":/issuetrace/resources/icons/issuetrace-256.png")));

    AppController controller;
    RelayInbox inbox;
    QObject::connect(&inbox, &RelayInbox::downloaded, &controller, &AppController::importRelayBytes);
    QObject::connect(&controller, &AppController::workspacePathChanged, &inbox, &RelayInbox::logout);
    qmlRegisterSingletonInstance("IssueTrace", 1, 0, "TeamSession", &inbox);
    qmlRegisterSingletonInstance("IssueTrace", 1, 0, "App", &controller);
    QQmlApplicationEngine engine;
#ifdef Q_OS_MACOS
    if (!bundleContents.isEmpty()) {
        engine.addImportPath(bundleContents + QStringLiteral("/Resources/qml"));
        engine.addPluginPath(bundleContents + QStringLiteral("/PlugIns"));
    }
#endif
    QQmlComponent component(&engine);
    component.loadFromModule("IssueTrace", "Main");
    std::unique_ptr<QObject> rootObject(component.create(engine.rootContext()));
    if (!rootObject) {
        QTextStream errorStream(stderr);
        errorStream << "IssueTrace failed to load its interface:\n";
        for (const auto& error : component.errors()) {
            errorStream << error.toString() << '\n';
        }
        return 1;
    }

    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    if (!window) return 1;
    window->show();
    std::unique_ptr<QMenu> trayMenu;
    std::unique_ptr<QSystemTrayIcon> tray;
    const bool trayAvailable = QSystemTrayIcon::isSystemTrayAvailable();
    QApplication::setQuitOnLastWindowClosed(!trayAvailable);
    if (trayAvailable) {
        QPixmap pixmap(64, 64);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(QStringLiteral("#3b82f6")));
        painter.setPen(Qt::NoPen);
        painter.drawRoundedRect(QRectF(4, 4, 56, 56), 14, 14);
        painter.setPen(QPen(Qt::white, 6, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(18, 23), QPointF(46, 23));
        painter.drawLine(QPointF(18, 34), QPointF(40, 34));
        painter.drawLine(QPointF(18, 45), QPointF(34, 45));
        painter.end();
        tray = std::make_unique<QSystemTrayIcon>(QIcon(pixmap));
        trayMenu = std::make_unique<QMenu>();
        auto* menu = trayMenu.get();
        const auto displayName = QApplication::applicationDisplayName();
        menu->addAction(QStringLiteral("显示 %1").arg(displayName), window, [window] {
            window->show();
            window->raise();
            window->requestActivate();
        });
        menu->addSeparator();
        menu->addAction(QStringLiteral("退出"), &app, &QCoreApplication::quit);
        tray->setContextMenu(menu);
        tray->setToolTip(QStringLiteral("%1 事件提醒").arg(displayName));
        QObject::connect(tray.get(), &QSystemTrayIcon::activated, window,
            [window](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger ||
                    reason == QSystemTrayIcon::DoubleClick) {
                    window->show();
                    window->raise();
                    window->requestActivate();
                }
            });
        QObject::connect(&controller, &AppController::reminderDue, tray.get(),
            [icon = tray.get(), window](const QString&, const QString& title,
                                        const QString& message) {
                icon->showMessage(title, message, QSystemTrayIcon::Information, 15000);
                if (!window->isVisible()) icon->setToolTip(title + QStringLiteral(" · 待处理"));
            });
        tray->show();
    }
    QTimer reminderTimer;
    reminderTimer.setInterval(30000);
    QObject::connect(&reminderTimer, &QTimer::timeout,
                     &controller, &AppController::checkReminders);
    reminderTimer.start();
    QTimer workspaceRefreshTimer;
    workspaceRefreshTimer.setInterval(1500);
    QObject::connect(&workspaceRefreshTimer, &QTimer::timeout,
                     &controller, &AppController::refreshExternalChanges);
    workspaceRefreshTimer.start();
    QTimer::singleShot(0, &controller, &AppController::checkReminders);
    if (scenario) return scenario(app, window, controller);
    const auto arguments = QCoreApplication::arguments();
    const auto markerOption = arguments.indexOf(QStringLiteral("--update-health-marker"));
    if (markerOption >= 0 && markerOption + 1 < arguments.size()) {
        const QFileInfo markerInfo(arguments.at(markerOption + 1));
        if (markerInfo.fileName().startsWith(QStringLiteral(".issuetrace-health-")) &&
            markerInfo.dir().exists()) {
            QSaveFile marker(markerInfo.absoluteFilePath());
            if (marker.open(QIODevice::WriteOnly)) {
                marker.write("IssueTrace " ISSUETRACE_APP_VERSION " started\n");
                marker.commit();
            }
        }
    }
    const auto updatedFromOption = arguments.indexOf(QStringLiteral("--updated-from"));
    const auto recoveredOption = arguments.indexOf(QStringLiteral("--update-recovered"));
    if (updatedFromOption >= 0 && updatedFromOption + 1 < arguments.size()) {
        const auto previousVersion = arguments.at(updatedFromOption + 1);
        QTimer::singleShot(250, &app, [previousVersion] {
            QMessageBox::information(
                nullptr, QStringLiteral("IssueTrace 更新完成"),
                QStringLiteral("已从 %1 更新到 %2。\n\n"
                               "旧版程序保留在当前目录旁的 .previous 目录中。")
                    .arg(previousVersion, QStringLiteral(ISSUETRACE_APP_VERSION)));
        });
    } else if (recoveredOption >= 0 && recoveredOption + 1 < arguments.size()) {
        const auto logPath = QDir::toNativeSeparators(arguments.at(recoveredOption + 1));
        QTimer::singleShot(250, &app, [logPath] {
            QMessageBox::warning(
                nullptr, QStringLiteral("IssueTrace 更新未完成"),
                QStringLiteral("新版本未能安装或启动，IssueTrace 已恢复并重新打开旧版。\n\n"
                               "详细日志：%1")
                    .arg(logPath));
        });
    }
    if (qEnvironmentVariableIsSet("ISSUETRACE_EXIT_AFTER_HEALTH")) {
        QTimer::singleShot(0, &app, &QCoreApplication::quit);
    }
    return app.exec();
}
