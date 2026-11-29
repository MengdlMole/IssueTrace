#include "app_controller.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTextStream>
#include <QTemporaryDir>
#include <QTimer>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <qqml.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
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

namespace {

void verifyTimelineDraftRefresh(QApplication& app, QQuickWindow* window,
                                AppController& controller, const QString& rowId) {
    auto* composer = window->findChild<QObject*>(QStringLiteral("timelineComposerInput"));
    const auto draft = QStringLiteral("CLI 刷新不应清除这条草稿");
    auto* list = window->findChild<QQuickItem*>(QStringLiteral("detailScroll"));
    const auto findCard = [list, rowId]() -> QQuickItem* {
        auto* content = list ? list->property("contentItem").value<QQuickItem*>() : nullptr;
        if (!content) return nullptr;
        for (auto* child : content->childItems()) {
            if (child->objectName() == QStringLiteral("timelineFrame") &&
                child->property("recordId").toString() == rowId) return child;
        }
        return nullptr;
    };
    auto* row = findCard();
    auto* edit = row ? row->findChild<QObject*>(QStringLiteral("timelineEditButton")) : nullptr;
    auto* editor = row ? row->findChild<QObject*>(QStringLiteral("timelineContentEditor")) : nullptr;
    auto* time = row ? row->findChild<QObject*>(QStringLiteral("timelineOccurredAtEditor")) : nullptr;
    auto* type = row ? row->findChild<QObject*>(QStringLiteral("timelineTypeEditor")) : nullptr;
    const auto rowDraft = QStringLiteral("未保存的既有记录修改");
    const auto timeDraft = QStringLiteral("2026-10-23 10:30:00");
    if (!composer || !composer->setProperty("text", draft) ||
        !edit || !editor || !time || !type || !QMetaObject::invokeMethod(edit, "clicked") ||
        !editor->setProperty("text", rowDraft) || !time->setProperty("text", timeDraft) ||
        !type->setProperty("currentIndex", 2)) {
        QTextStream(stderr) << "Unable to prepare timeline editor drafts\n";
        app.exit(12);
        return;
    }
    auto* cli = new QProcess(&app);
    QObject::connect(cli, &QProcess::finished, &app,
        [&app, &controller, list, composer, draft, findCard, rowDraft, timeDraft](
            int code, QProcess::ExitStatus status) {
            QTimer::singleShot(1800, &app, [&app, &controller, list, composer, draft,
                                           findCard, rowDraft, timeDraft, code, status] {
                list->setProperty("currentIndex", 1);
                QTimer::singleShot(100, &app, [&app, &controller, composer, draft,
                                               findCard, rowDraft, timeDraft, code, status] {
                    const auto entry = controller.timeline().value(0).toMap();
                    auto* card = findCard();
                    auto* text = card ? card->findChild<QObject*>(QStringLiteral("timelineContentEditor")) : nullptr;
                    auto* at = card ? card->findChild<QObject*>(QStringLiteral("timelineOccurredAtEditor")) : nullptr;
                    auto* kind = card ? card->findChild<QObject*>(QStringLiteral("timelineTypeEditor")) : nullptr;
                    const bool refreshed = code == 0 && status == QProcess::NormalExit &&
                        controller.timeline().size() == 2 &&
                        entry.value(QStringLiteral("content")).toString() ==
                            QStringLiteral("外部 CLI 进展") &&
                        composer->property("text").toString() == draft &&
                        card && card->property("editing").toBool() &&
                        text && text->property("text").toString() == rowDraft &&
                        at && at->property("text").toString() == timeDraft &&
                        kind && kind->property("currentValue").toString() == QStringLiteral("conclusion");
                    if (!refreshed) QTextStream(stderr) << "CLI refresh or draft preservation failed\n";
                    app.exit(refreshed ? 0 : 12);
                });
            });
        });
    QObject::connect(cli, &QProcess::errorOccurred, &app, [&app] {
        QTextStream(stderr) << "Unable to start workspace CLI for refresh check\n";
        app.exit(12);
    });
    cli->start(qEnvironmentVariable("ISSUETRACE_TEST_CLI"), {
        QStringLiteral("local"), QStringLiteral("record"), QStringLiteral("--workspace"),
        controller.workspacePath(), QStringLiteral("--event"),
        controller.selectedIssue().value(QStringLiteral("id")).toString(),
        QStringLiteral("--type"), QStringLiteral("progress"),
        QStringLiteral("--text"), QStringLiteral("外部 CLI 进展")});
}

}  // namespace

int main(int argc, char* argv[]) {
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
    const auto arguments = QCoreApplication::arguments();
    if (arguments.contains(QStringLiteral("--verify-material-import"))) {
        window->setWidth(900);
        window->setProperty("currentPage", 1);
        const auto created = controller.createQuickIssue(QStringLiteral("材料导入验证"), QString{});
        QTimer::singleShot(12000, &app, [&app] {
            QTextStream(stderr) << "Material import verification timed out\n";
            app.exit(12);
        });
        QTimer::singleShot(100, &app, [&app, window, &controller, created] {
            auto* open = window->findChild<QObject*>(QStringLiteral("openMaterialImportButton"));
            auto* dialog = window->findChild<QObject*>(QStringLiteral("materialImportDialog"));
            auto* body = window->findChild<QObject*>(QStringLiteral("materialImportBody"));
            auto files = std::make_shared<QTemporaryDir>();
            QFile log(files->filePath(QStringLiteral("验证日志.log")));
            const auto prepared = files->isValid() && log.open(QIODevice::WriteOnly) &&
                log.write("sample diagnostic log") > 0;
            log.close();
            const auto invokeFiles = [dialog](const QUrl& url) {
                return dialog && QMetaObject::invokeMethod(dialog, "addFiles",
                    Q_ARG(QVariant, QVariant(QVariantList{url})));
            };
            const auto opened = created && open && dialog && body && prepared &&
                QMetaObject::invokeMethod(open, "clicked") && dialog->property("visible").toBool();
            const auto description = QStringLiteral("保留待提交的材料说明");
            if (!opened || !body->setProperty("text", description) ||
                !invokeFiles(QUrl::fromLocalFile(files->filePath(QStringLiteral("缺失.log"))))) {
                app.exit(12);
                return;
            }
            QObject::connect(&controller, &AppController::materialJobFinished, &app,
                [&app, window, &controller, open, dialog, body, description, invokeFiles,
                 files, logPath = log.fileName(), retried = false](bool importing, const QString& error) mutable {
                if (!importing) return;
                if (!retried) {
                    retried = true;
                    QTimer::singleShot(0, &app, [&app, &controller, open, dialog, body,
                                               description, invokeFiles, files, logPath, error] {
                        const auto preserved = !error.isEmpty() && dialog->property("visible").toBool() &&
                            !dialog->property("errorText").toString().isEmpty() &&
                            body->property("text").toString() == description && controller.timeline().isEmpty();
                        if (!preserved || !QMetaObject::invokeMethod(dialog, "close") ||
                            !QMetaObject::invokeMethod(open, "clicked") ||
                            !body->setProperty("text", description) ||
                            !invokeFiles(QUrl::fromLocalFile(logPath)) ||
                            !QMetaObject::invokeMethod(dialog, "submit") || !controller.materialJobActive()) {
                            QTextStream(stderr) << "Failed import did not preserve its draft\n";
                            app.exit(12);
                        }
                    });
                    return;
                }
                QTimer::singleShot(100, &app, [&app, window, &controller, description, error] {
            const auto record = controller.timeline().value(0).toMap();
                    if (!error.isEmpty() || record.value(QStringLiteral("content")).toString() != description ||
                        record.value(QStringLiteral("attachments")).toList().size() != 1) {
                        QTextStream(stderr) << "Material import check failed: " << error << '\n';
                        app.exit(12);
                        return;
                    }
                    verifyTimelineDraftRefresh(app, window, controller,
                        record.value(QStringLiteral("id")).toString());
                });
            });
            if (!QMetaObject::invokeMethod(dialog, "submit") || !controller.materialJobActive()) {
                QTextStream(stderr) << "Material import did not start in background\n";
                app.exit(12);
            }
        });
    }
    if (arguments.contains(QStringLiteral("--verify-scroll-layout"))) {
        window->setWidth(900);
        window->setProperty("currentPage", 1);
        controller.createQuickIssue(QStringLiteral("界面滚动范围验证"), QString{});
        for (int index = 1; index <= 30; ++index) {
            controller.addTimelineEntry(
                QStringLiteral("note"),
                QStringLiteral("滚动验证记录 %1：用于确认较长的事件处理过程仍可上下滚动。")
                    .arg(index));
        }
        QTimer::singleShot(100, &app, [&app, window] {
            const auto* scroll = window->findChild<QObject*>(
                QStringLiteral("detailScroll"));
            const auto contentHeight = scroll
                ? scroll->property("contentHeight").toReal() : 0.0;
            const auto viewportHeight = scroll
                ? scroll->property("height").toReal() : 0.0;
            if (!scroll || contentHeight <= viewportHeight + 1.0) {
                QTextStream(stderr)
                    << "IssueTrace scroll layout check failed: contentHeight="
                    << contentHeight << ", viewportHeight=" << viewportHeight << '\n';
                app.exit(3);
                return;
            }
            app.exit(0);
        });
    }
    if (arguments.contains(QStringLiteral("--verify-status-refresh"))) {
        controller.createQuickIssue(QStringLiteral("状态刷新验证"), QString{});
        QTimer::singleShot(100, &app, [&app, window, &controller] {
            auto* investigating = window->findChild<QObject*>(
                QStringLiteral("statusInvestigatingButton"));
            const auto invoked = investigating &&
                QMetaObject::invokeMethod(investigating, "clicked");
            QTimer::singleShot(150, &app, [&app, window, &controller, invoked] {
                auto* pending = window->findChild<QObject*>(
                    QStringLiteral("statusPendingButton"));
                auto* active = window->findChild<QObject*>(
                    QStringLiteral("statusInvestigatingButton"));
                auto* inbox = window->findChild<QObject*>(QStringLiteral("issueInbox"));
                const auto selectedStatus = controller.selectedIssueStatus();
                QString listedStatus;
                const auto selectedId = controller.selectedIssue()
                                            .value(QStringLiteral("id")).toString();
                for (const auto& item : controller.issues()) {
                    const auto issue = item.toMap();
                    if (issue.value(QStringLiteral("id")).toString() == selectedId) {
                        listedStatus = issue.value(QStringLiteral("status")).toString();
                        break;
                    }
                }
                if (!invoked || !pending || !active || !inbox ||
                    pending->property("highlighted").toBool() ||
                    !active->property("highlighted").toBool() ||
                    inbox->property("selectedIssueStatusText").toString() !=
                        QStringLiteral("处理中") ||
                    selectedStatus != QStringLiteral("investigating") ||
                    listedStatus != QStringLiteral("investigating")) {
                    QTextStream(stderr)
                        << "IssueTrace status refresh check failed: invoked=" << invoked
                        << ", selected=" << selectedStatus
                        << ", listed=" << listedStatus
                        << ", pending="
                        << (pending ? pending->property("highlighted").toBool() : false)
                        << ", investigating="
                        << (active ? active->property("highlighted").toBool() : false)
                        << ", inbox="
                        << (inbox ? inbox->property("selectedIssueStatusText").toString()
                                  : QString{})
                        << '\n';
                    app.exit(4);
                    return;
                }
                app.exit(0);
            });
        });
    }
    if (arguments.contains(QStringLiteral("--verify-custom-reminder"))) {
        controller.createQuickIssue(QStringLiteral("自定义提醒验证"), QString{});
        const auto reminder = QDateTime::currentDateTime().addDays(2)
                                  .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        const auto saved = controller.remindSelectedIssueAt(reminder);
        const auto projected = controller.selectedIssue()
                                   .value(QStringLiteral("remindAt")).toString();
        const auto invalidAccepted = controller.remindSelectedIssueAt(
            QStringLiteral("不是时间"));
        if (!saved || invalidAccepted || projected != reminder) {
            QTextStream(stderr)
                << "IssueTrace custom reminder check failed: saved=" << saved
                << ", invalidAccepted=" << invalidAccepted
                << ", expected=" << reminder << ", projected=" << projected << '\n';
            return 5;
        }
        QTimer::singleShot(0, &app, &QCoreApplication::quit);
    }
    if (arguments.contains(QStringLiteral("--verify-description-image"))) {
        auto temporary = std::make_shared<QTemporaryDir>();
        const auto imagePath = temporary->filePath(QStringLiteral("描述图片.png"));
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        const auto imageSaved = image.save(imagePath);
        const auto staged = imageSaved && controller.addQuickDescriptionImage(
            QUrl::fromLocalFile(imagePath));
        const auto created = controller.createQuickIssue(
            QStringLiteral("事件描述图片验证"), QString{});
        const auto stagedPersisted = created &&
            controller.quickDescriptionImages().isEmpty() &&
            controller.descriptionAttachments().size() == 1;
        auto* details = window->findChild<QObject*>(QStringLiteral("eventDetailsDialog"));
        const auto opened = details && QMetaObject::invokeMethod(details, "open");
        QTimer::singleShot(150, &app,
            [&app, window, &controller, opened, imageSaved, staged,
             stagedPersisted, imagePath, temporary] {
                const auto* chooseButton = window->findChild<QObject*>(
                    QStringLiteral("descriptionChooseImageButton"));
                const auto* quickChooseButton = window->findChild<QObject*>(
                    QStringLiteral("quickDescriptionChooseImageButton"));
                const auto added = imageSaved && controller.addDescriptionImage(
                    QUrl::fromLocalFile(imagePath));
                const auto projected = controller.descriptionAttachments();
                const auto attachment = projected.value(0).toMap();
                const auto attachmentUrl = attachment.value(QStringLiteral("url")).toUrl();
                const auto pathCopied = controller.copyAttachmentAbsolutePath(
                    attachment.value(QStringLiteral("id")).toString());
                const auto expectedPath = QDir::toNativeSeparators(
                    QFileInfo(attachmentUrl.toLocalFile()).absoluteFilePath());
                const auto clipboardPath = QGuiApplication::clipboard()->text(
                    QClipboard::Clipboard);
                if (!opened || !chooseButton || !chooseButton->property("visible").toBool() ||
                    !quickChooseButton || !staged || !stagedPersisted ||
                    !added || projected.size() != 2 || !pathCopied ||
                    expectedPath.isEmpty() || clipboardPath != expectedPath) {
                    QTextStream(stderr)
                        << "IssueTrace description image check failed: opened=" << opened
                        << ", button=" << (chooseButton != nullptr)
                        << ", quickButton=" << (quickChooseButton != nullptr)
                        << ", imageSaved=" << imageSaved << ", staged=" << staged
                        << ", stagedPersisted=" << stagedPersisted
                        << ", added=" << added
                        << ", projected=" << projected.size()
                        << ", pathCopied=" << pathCopied
                        << ", clipboardMatches=" << (clipboardPath == expectedPath)
                        << '\n';
                    app.exit(6);
                    return;
                }
                app.exit(0);
            });
    }
    if (arguments.contains(QStringLiteral("--verify-timeline-edit"))) {
        window->setProperty("currentPage", 1);
        const auto created = controller.createQuickIssue(
            QStringLiteral("时间线编辑验证"), QString{});
        const auto added = created && controller.addTimelineEntry(
            QStringLiteral("progress"), QStringLiteral("现场数据已确认"));
        const auto entry = controller.timeline().value(0).toMap();
        const auto attached = added && controller.attachText(
            entry.value(QStringLiteral("id")).toString(),
            QStringLiteral("排查 日志.txt"), QStringLiteral("timeline smoke"));
        QTimer::singleShot(100, &app, [&app, window, &controller, entry, attached] {
            auto* list = window->findChild<QQuickItem*>(QStringLiteral("detailScroll"));
            auto* content = list ? list->property("contentItem").value<QQuickItem*>() : nullptr;
            QQuickItem* card = nullptr;
            if (content) {
                for (auto* child : content->childItems()) {
                    if (child->objectName() == QStringLiteral("timelineFrame")) {
                        card = child;
                        break;
                    }
                }
            }
            // Repeater delegates are visual children but need not share their
            // visual parent's QObject ownership tree.
            const auto findCopyAction = [](auto&& self, QQuickItem* item) -> QObject* {
                if (!item) return nullptr;
                if (auto* action = item->findChild<QObject*>(
                        QStringLiteral("copyTimelineAttachmentPath"))) return action;
                for (auto* child : item->childItems()) {
                    if (auto* action = self(self, child)) return action;
                }
                return nullptr;
            };
            auto* copy = findCopyAction(findCopyAction, card);
            const auto attachment = controller.timeline().value(0).toMap()
                .value(QStringLiteral("attachments")).toList().value(0).toMap();
            const auto path = attachment.value(QStringLiteral("url")).toUrl().toLocalFile();
            const auto copied = attached && copy &&
                QMetaObject::invokeMethod(copy, "triggered") &&
                QFileInfo(path).isFile() && controller.clipboardText() ==
                    QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
            auto* edit = card ? card->findChild<QObject*>(
                QStringLiteral("timelineEditButton")) : nullptr;
            auto* type = card ? card->findChild<QObject*>(
                QStringLiteral("timelineTypeEditor")) : nullptr;
            auto* save = card ? card->findChild<QObject*>(
                QStringLiteral("timelineSaveButton")) : nullptr;
            const auto saved = edit && type && save &&
                QMetaObject::invokeMethod(edit, "clicked") &&
                type->property("count").toInt() == 3 &&
                type->property("currentValue").toString() == QStringLiteral("progress") &&
                type->setProperty("currentIndex", 2) &&
                QMetaObject::invokeMethod(save, "clicked");
            const auto updated = controller.timeline().value(0).toMap();
            if (!copied || !saved ||
                updated.value(QStringLiteral("type")).toString() != QStringLiteral("conclusion") ||
                updated.value(QStringLiteral("id")) != entry.value(QStringLiteral("id")) ||
                updated.value(QStringLiteral("occurredAtMs")) !=
                    entry.value(QStringLiteral("occurredAtMs")) ||
                updated.value(QStringLiteral("attachments")).toList().size() != 1) {
                QTextStream(stderr) << "IssueTrace timeline edit check failed: card="
                    << (card != nullptr) << ", copyAction=" << (copy != nullptr)
                    << ", copied=" << copied << ", saved=" << saved << '\n';
                app.exit(11);
                return;
            }
            app.exit(0);
        });
    }
    if (arguments.contains(QStringLiteral("--verify-tracked-duration-edit"))) {
        controller.createQuickIssue(QStringLiteral("计时修正验证"), QString{});
        const auto saved = controller.setSelectedIssueTrackedDuration(2, 15);
        const auto exactDuration = controller.selectedIssue()
                                       .value(QStringLiteral("trackedMilliseconds"))
                                       .toLongLong() == 8'100'000;
        const auto started = controller.startSelectedIssueTimer();
        const auto runningEditRejected =
            !controller.setSelectedIssueTrackedDuration(3, 0);
        QTimer::singleShot(30, &app,
            [&app, window, &controller, saved, exactDuration, started,
             runningEditRejected] {
                const auto paused = controller.pauseSelectedIssueTimer();
                const auto accumulatedFromEditedBase = controller.selectedIssue()
                    .value(QStringLiteral("trackedMilliseconds")).toLongLong() >
                    8'100'000;
                qint64 earliestStart = std::numeric_limits<qint64>::max();
                for (const auto& value : controller.selectedTimeSessions()) {
                    earliestStart = std::min(
                        earliestStart,
                        value.toMap().value(QStringLiteral("startedAtMs")).toLongLong());
                }
                const auto manualEndMs = (earliestStart / 1000) * 1000 - 60'000;
                const auto manualStartMs = manualEndMs - 60'000;
                const auto timestamp = [](const qint64 value) {
                    return QDateTime::fromMSecsSinceEpoch(value).toString(
                        QStringLiteral("yyyy-MM-dd HH:mm:ss"));
                };
                const auto manualStart = timestamp(manualStartMs);
                const auto manualEnd = timestamp(manualEndMs);
                const auto manualAdded = controller.addSelectedIssueTimeSession(
                    manualStart, manualEnd);
                QString manualSessionId;
                for (const auto& value : controller.selectedTimeSessions()) {
                    const auto item = value.toMap();
                    if (item.value(QStringLiteral("startedAt")).toString() == manualStart) {
                        manualSessionId = item.value(QStringLiteral("id")).toString();
                        break;
                    }
                }
                const auto manualEdited = !manualSessionId.isEmpty() &&
                    controller.saveSelectedIssueTimeSession(
                        manualSessionId, timestamp(manualStartMs - 60'000), manualEnd);
                const auto zeroDeleted = manualEdited &&
                    controller.saveSelectedIssueTimeSession(
                        manualSessionId, manualStart, manualStart);
                const auto manualAddedAgain = controller.addSelectedIssueTimeSession(
                    manualStart, manualEnd);
                QString disposableSessionId;
                for (const auto& value : controller.selectedTimeSessions()) {
                    const auto item = value.toMap();
                    if (item.value(QStringLiteral("startedAt")).toString() == manualStart) {
                        disposableSessionId = item.value(QStringLiteral("id")).toString();
                        break;
                    }
                }
                const auto manuallyDeleted = manualAddedAgain &&
                    !disposableSessionId.isEmpty() &&
                    controller.deleteSelectedIssueTimeSession(disposableSessionId);
                const auto manualCrudValid = manualAdded && manualEdited && zeroDeleted &&
                    manuallyDeleted && controller.selectedTimeSessions().size() == 2;
                qint64 sessionTotal = 0;
                for (const auto& value : controller.selectedTimeSessions()) {
                    sessionTotal += value.toMap()
                        .value(QStringLiteral("durationMilliseconds")).toLongLong();
                }
                const auto sessionsMatchTotal =
                    controller.selectedTimeSessions().size() == 2 &&
                    sessionTotal == controller.selectedIssue()
                        .value(QStringLiteral("trackedMilliseconds")).toLongLong();
                const auto rangeStart = QDate::currentDate().addDays(-1)
                    .toString(Qt::ISODate);
                const auto rangeEnd = QDate::currentDate().toString(Qt::ISODate);
                const auto issueDistribution = controller.timeDistribution(
                    rangeStart, rangeEnd, QStringLiteral("issue"));
                const auto groupDistribution = controller.timeDistribution(
                    rangeStart, rangeEnd, QStringLiteral("group"));
                const auto tagDistribution = controller.timeDistribution(
                    rangeStart, rangeEnd, QStringLiteral("tag"));
                const auto distributionsValid =
                    issueDistribution.value(QStringLiteral("ok")).toBool() &&
                    groupDistribution.value(QStringLiteral("ok")).toBool() &&
                    tagDistribution.value(QStringLiteral("ok")).toBool() &&
                    !issueDistribution.value(QStringLiteral("items")).toList().isEmpty() &&
                    issueDistribution.value(QStringLiteral("totalMilliseconds")).toLongLong() >=
                        sessionTotal;
                auto* details = window->findChild<QObject*>(
                    QStringLiteral("eventDetailsDialog"));
                const auto opened = details && QMetaObject::invokeMethod(details, "open");
                QTimer::singleShot(150, &app,
                    [&app, window, saved, exactDuration, started,
                     runningEditRejected, paused, accumulatedFromEditedBase,
                     manualCrudValid, sessionsMatchTotal, distributionsValid, opened] {
                const auto* heading = window->findChild<QObject*>(
                    QStringLiteral("managementEventHeading"));
                const auto* hours = window->findChild<QObject*>(
                    QStringLiteral("trackedHoursEditor"));
                const auto* minutes = window->findChild<QObject*>(
                    QStringLiteral("trackedMinutesEditor"));
                const auto* saveButton = window->findChild<QObject*>(
                    QStringLiteral("saveTrackedDurationButton"));
                auto* timeSessionsButton = window->findChild<QObject*>(
                    QStringLiteral("openTimeSessionsButton"));
                auto* timeSessionsDialog = window->findChild<QObject*>(
                    QStringLiteral("timeSessionsDialog"));
                const auto timeSessionsOpened = timeSessionsButton && timeSessionsDialog &&
                    QMetaObject::invokeMethod(timeSessionsButton, "clicked") &&
                    timeSessionsDialog->property("visible").toBool();
                const auto* sessionList = window->findChild<QObject*>(
                    QStringLiteral("editableTimeSessionList"));
                const auto* addSessionButton = window->findChild<QObject*>(
                    QStringLiteral("addTimeSessionButton"));
                if (timeSessionsDialog) QMetaObject::invokeMethod(timeSessionsDialog, "close");
                auto* dashboardButton = window->findChild<QObject*>(
                    QStringLiteral("openTimeDashboardButton"));
                auto* dashboard = window->findChild<QObject*>(
                    QStringLiteral("timeDashboardDialog"));
                const auto dashboardOpened = dashboardButton && dashboard &&
                    QMetaObject::invokeMethod(dashboardButton, "clicked") &&
                    dashboard->property("visible").toBool();
                const auto valid = saved && exactDuration && started &&
                    runningEditRejected && paused && accumulatedFromEditedBase &&
                    manualCrudValid && sessionsMatchTotal && distributionsValid && opened &&
                    heading && hours && minutes && saveButton && timeSessionsOpened &&
                    sessionList && addSessionButton &&
                    dashboardOpened &&
                    heading->property("text").toString() == QStringLiteral("事件") &&
                    hours->property("value").toInt() == 2 &&
                    minutes->property("value").toInt() == 15 &&
                    saveButton->property("enabled").toBool();
                if (!valid) {
                    QTextStream(stderr)
                        << "IssueTrace tracked duration edit check failed: saved="
                        << saved << ", exact=" << exactDuration
                        << ", started=" << started
                        << ", runningRejected=" << runningEditRejected
                        << ", paused=" << paused
                        << ", accumulated=" << accumulatedFromEditedBase
                        << ", manualCrudValid=" << manualCrudValid
                        << ", sessionsMatchTotal=" << sessionsMatchTotal
                        << ", distributionsValid=" << distributionsValid
                        << ", opened=" << opened
                        << ", heading=" << (heading != nullptr)
                        << ", hours=" << (hours ? hours->property("value").toInt() : -1)
                        << ", minutes="
                        << (minutes ? minutes->property("value").toInt() : -1)
                        << ", button=" << (saveButton != nullptr)
                        << ", sessionList=" << (sessionList != nullptr)
                        << ", timeSessionsOpened=" << timeSessionsOpened
                        << ", dashboardOpened=" << dashboardOpened << '\n';
                    app.exit(8);
                    return;
                }
                app.exit(0);
                    });
            });
    }
    if (arguments.contains(QStringLiteral("--verify-explicit-metadata-save"))) {
        controller.createQuickIssue(QStringLiteral("历史人员样本"),
                                    QStringLiteral("张三 111"),
                                    QStringLiteral("李四 222"));
        controller.createQuickIssue(QStringLiteral("待编辑事件"),
                                    QStringLiteral("旧提出人"),
                                    QStringLiteral("旧处理人"));
        const auto targetId = controller.selectedIssue()
                                  .value(QStringLiteral("id")).toString();
        auto* details = window->findChild<QObject*>(
            QStringLiteral("eventDetailsDialog"));
        const auto opened = details && QMetaObject::invokeMethod(details, "open");
        QTimer::singleShot(150, &app,
            [&app, window, &controller, details, opened, targetId] {
                auto* reporter = details->findChild<QObject*>(
                    QStringLiteral("metadata-reporter"));
                auto* assignee = details->findChild<QObject*>(
                    QStringLiteral("metadata-assignee"));
                auto* priority = details->findChild<QObject*>(
                    QStringLiteral("metadata-priority"));
                auto* createdAt = details->findChild<QObject*>(
                    QStringLiteral("issueCreatedAtEditor"));
                auto* resolvedAt = details->findChild<QObject*>(
                    QStringLiteral("issueResolvedAtEditor"));
                auto* save = window->findChild<QObject*>(
                    QStringLiteral("saveIssueDetailsButton"));
                const auto reporterIndex = controller.reporterOptions().indexOf(
                    QStringLiteral("张三 111"));
                const auto assigneeIndex = controller.assigneeOptions().indexOf(
                    QStringLiteral("李四 222"));
                const auto selectReporter = reporter && reporterIndex >= 0 &&
                    reporter->setProperty("currentIndex", reporterIndex) &&
                    QMetaObject::invokeMethod(reporter, "activated",
                                              Q_ARG(int, reporterIndex));
                const auto selectAssignee = assignee && assigneeIndex >= 0 &&
                    assignee->setProperty("currentIndex", assigneeIndex) &&
                    QMetaObject::invokeMethod(assignee, "activated",
                                              Q_ARG(int, assigneeIndex));
                const auto* titleEditor = details->findChild<QObject*>(
                    QStringLiteral("event-form-title"));
                const auto* descriptionEditor = details->findChild<QObject*>(
                    QStringLiteral("event-form-description-container"));
                const auto* conclusionEditor = details->findChild<QObject*>(
                    QStringLiteral("issueConclusionEditor"));
                const auto widthOf = [](const QObject* editor) {
                    return editor ? editor->property("width").toDouble() : 0.0;
                };
                const auto initialTitleWidth = widthOf(titleEditor);
                const auto initialDescriptionWidth = widthOf(descriptionEditor);
                const auto initialConclusionWidth = widthOf(conclusionEditor);
                const auto longText = QString(4096, QLatin1Char('W'));
                const auto longFieldsEdited = details &&
                    QMetaObject::invokeMethod(
                        details, "setDraftField",
                        Q_ARG(QVariant, QVariant(QStringLiteral("title"))),
                        Q_ARG(QVariant, QVariant(longText))) &&
                    QMetaObject::invokeMethod(
                        details, "setDraftField",
                        Q_ARG(QVariant, QVariant(QStringLiteral("original_problem"))),
                        Q_ARG(QVariant, QVariant(longText))) &&
                    QMetaObject::invokeMethod(
                        details, "setDraftField",
                        Q_ARG(QVariant, QVariant(QStringLiteral("conclusion"))),
                        Q_ARG(QVariant, QVariant(longText)));
                QApplication::processEvents();
                const auto dialogWidth = details
                    ? details->property("width").toDouble() : 0.0;
                const auto widthIsStable = [dialogWidth, &widthOf](
                        const QObject* editor, double initialWidth) {
                    const auto width = widthOf(editor);
                    return initialWidth > 0.0 && width > 0.0 &&
                        width <= dialogWidth &&
                        std::abs(width - initialWidth) < 0.5;
                };
                const auto longTextLayoutBounded = longFieldsEdited &&
                    widthIsStable(titleEditor, initialTitleWidth) &&
                    widthIsStable(descriptionEditor, initialDescriptionWidth) &&
                    widthIsStable(conclusionEditor, initialConclusionWidth) &&
                    initialTitleWidth >= dialogWidth * 0.75 &&
                    initialDescriptionWidth >= dialogWidth * 0.75 &&
                    initialConclusionWidth >= dialogWidth * 0.35;
                const auto finalTitleWidth = widthOf(titleEditor);
                const auto finalDescriptionWidth = widthOf(descriptionEditor);
                const auto finalConclusionWidth = widthOf(conclusionEditor);
                const auto fieldsAreAligned = [](QObject* left, QObject* right) {
                    const auto* leftItem = qobject_cast<QQuickItem*>(left);
                    const auto* rightItem = qobject_cast<QQuickItem*>(right);
                    if (!leftItem || !rightItem) return false;
                    const auto leftPosition = leftItem->mapToScene(QPointF{});
                    const auto rightPosition = rightItem->mapToScene(QPointF{});
                    return std::abs(leftPosition.y() - rightPosition.y()) < 0.5 &&
                        std::abs(leftItem->width() - rightItem->width()) < 0.5 &&
                        std::abs(leftItem->height() - rightItem->height()) < 0.5;
                };
                const auto twoColumnFieldsAligned =
                    fieldsAreAligned(reporter, priority) &&
                    fieldsAreAligned(createdAt, resolvedAt);
                const auto editTitle = details && QMetaObject::invokeMethod(
                    details, "setDraftField",
                    Q_ARG(QVariant, QVariant(QStringLiteral("title"))),
                    Q_ARG(QVariant, QVariant(QStringLiteral("  用户输入 保留  "))));
                const auto backendUnchanged =
                    controller.selectedIssue().value(QStringLiteral("reporter")).toString() ==
                        QStringLiteral("旧提出人") &&
                    controller.selectedIssue().value(QStringLiteral("assignee")).toString() ==
                        QStringLiteral("旧处理人");
                controller.selectIssue(targetId);
                const auto draft = details
                    ? details->property("draftIssue").toMap() : QVariantMap{};
                const auto draftPreserved =
                    draft.value(QStringLiteral("reporter")).toString() ==
                        QStringLiteral("张三 111") &&
                    draft.value(QStringLiteral("assignee")).toString() ==
                        QStringLiteral("李四 222") &&
                    draft.value(QStringLiteral("title")).toString() ==
                        QStringLiteral("  用户输入 保留  ");
                const auto saveInvoked = save && save->property("enabled").toBool() &&
                    QMetaObject::invokeMethod(save, "clicked");
                QTimer::singleShot(100, &app,
                    [&app, &controller, opened, reporter, assignee, save,
                     selectReporter, selectAssignee, editTitle, backendUnchanged,
                     draftPreserved, saveInvoked, longTextLayoutBounded,
                     twoColumnFieldsAligned,
                     initialTitleWidth, initialDescriptionWidth,
                     initialConclusionWidth, finalTitleWidth,
                     finalDescriptionWidth, finalConclusionWidth] {
                        const auto saved = controller.selectedIssue();
                        const auto valid = opened && reporter && assignee && save &&
                            selectReporter && selectAssignee && editTitle &&
                            backendUnchanged && draftPreserved && saveInvoked &&
                            longTextLayoutBounded && twoColumnFieldsAligned &&
                            saved.value(QStringLiteral("reporter")).toString() ==
                                QStringLiteral("张三 111") &&
                            saved.value(QStringLiteral("assignee")).toString() ==
                                QStringLiteral("李四 222") &&
                            saved.value(QStringLiteral("title")).toString() ==
                                QStringLiteral("  用户输入 保留  ");
                        if (!valid) {
                            QTextStream(stderr)
                                << "IssueTrace explicit metadata save check failed: opened="
                                << opened << ", selectReporter=" << selectReporter
                                << ", selectAssignee=" << selectAssignee
                                << ", editTitle=" << editTitle
                                << ", longTextLayoutBounded=" << longTextLayoutBounded
                                << ", twoColumnFieldsAligned=" << twoColumnFieldsAligned
                                << ", titleWidth=" << initialTitleWidth << "->"
                                << finalTitleWidth
                                << ", descriptionWidth=" << initialDescriptionWidth << "->"
                                << finalDescriptionWidth
                                << ", conclusionWidth=" << initialConclusionWidth << "->"
                                << finalConclusionWidth
                                << ", backendUnchanged=" << backendUnchanged
                                << ", draftPreserved=" << draftPreserved
                                << ", saveInvoked=" << saveInvoked
                                << ", savedReporter="
                                << saved.value(QStringLiteral("reporter")).toString()
                                << ", savedAssignee="
                                << saved.value(QStringLiteral("assignee")).toString()
                                << ", savedTitle='"
                                << saved.value(QStringLiteral("title")).toString()
                                << "'\n";
                            app.exit(9);
                            return;
                        }
                        app.exit(0);
                    });
            });
    }
    if (arguments.contains(QStringLiteral("--verify-lifecycle-calendar"))) {
        controller.createQuickIssue(QStringLiteral("生命周期验证事件"), QString{});
        const auto issueId = controller.selectedIssue()
                                 .value(QStringLiteral("id")).toString();
        auto edited = controller.selectedIssue();
        const auto correctedCreated = QDateTime::currentDateTime().addDays(-2);
        edited.insert(QStringLiteral("created_at"), correctedCreated.toString(
            QStringLiteral("yyyy-MM-dd HH:mm")));
        const auto creationSaved = controller.saveIssue(edited);
        const auto progressAdded = controller.addTimelineEntry(
            QStringLiteral("progress"), QStringLiteral("已完成第一步定位")) &&
            controller.addTimelineEntry(
                QStringLiteral("progress"), QStringLiteral("已完成第二步验证"));
        const auto progressFresh = controller.selectedIssue()
            .value(QStringLiteral("progress")).toString() ==
            QStringLiteral("已完成第二步验证");
        const auto completed = controller.setSelectedIssueStatus(
            QStringLiteral("completed"));
        auto resolutionEdit = controller.selectedIssue();
        const auto correctedResolved = QDateTime::currentDateTime().addDays(-1)
            .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        resolutionEdit.insert(QStringLiteral("resolved_at"), correctedResolved);
        const auto resolutionEdited = controller.saveIssue(resolutionEdit);
        const auto editedResolutionMs = controller.selectedIssue()
            .value(QStringLiteral("resolvedAtMs")).toLongLong();
        const auto repeatedComplete = controller.setSelectedIssueStatus(
            QStringLiteral("completed"));
        const auto repeatedCompletePreserved = repeatedComplete &&
            controller.selectedIssue().value(QStringLiteral("resolvedAtMs")).toLongLong() ==
                editedResolutionMs;
        const auto reopened = controller.setSelectedIssueStatus(
            QStringLiteral("waiting"));
        const auto reopenedClearedResolution = reopened &&
            controller.selectedIssue().value(QStringLiteral("resolved_at")).toString().isEmpty();
        const auto completedAgain = controller.setSelectedIssueStatus(
            QStringLiteral("completed"));
        const auto transitionedCompletionRefreshed = completedAgain &&
            controller.selectedIssue().value(QStringLiteral("resolvedAtMs")).toLongLong() >
                editedResolutionMs;
        auto* details = window->findChild<QObject*>(
            QStringLiteral("eventDetailsDialog"));
        const auto detailsOpened = details &&
            QMetaObject::invokeMethod(details, "open");
        QTimer::singleShot(150, &app,
            [&app, window, &controller, issueId, creationSaved, progressAdded,
             progressFresh, completed, resolutionEdited, repeatedCompletePreserved,
             reopenedClearedResolution, transitionedCompletionRefreshed,
             details, detailsOpened, correctedCreated] {
                const auto draft = details
                    ? details->property("draftIssue").toMap() : QVariantMap{};
                const auto detailsFresh =
                    draft.value(QStringLiteral("progress")).toString() ==
                        QStringLiteral("已完成第二步验证") &&
                    draft.value(QStringLiteral("created_at")).toString() ==
                        correctedCreated.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
                const auto* progressHistory = details
                    ? details->findChild<QObject*>(QStringLiteral("issueProgressHistory"))
                    : nullptr;
                const auto progressHistoryComplete = progressHistory &&
                    progressHistory->property("count").toInt() == 2;
                if (details) {
                    QMetaObject::invokeMethod(details, "discard");
                    QMetaObject::invokeMethod(details, "close");
                }

                const auto issueConfirmRequested = QMetaObject::invokeMethod(
                    window, "requestIssueDeletion",
                    Q_ARG(QVariant, QVariant(issueId)),
                    Q_ARG(QVariant, QVariant(QStringLiteral("生命周期验证事件"))));
                auto* issueConfirm = window->findChild<QObject*>(
                    QStringLiteral("deleteIssueConfirmDialog"));
                const auto issueProtected = issueConfirmRequested && issueConfirm &&
                    issueConfirm->property("visible").toBool() &&
                    controller.selectedIssue().value(QStringLiteral("id")).toString() == issueId;
                if (issueConfirm) QMetaObject::invokeMethod(issueConfirm, "reject");

                const auto timeline = controller.timeline();
                const auto entryId = timeline.isEmpty() ? QString{} :
                    timeline.front().toMap().value(QStringLiteral("id")).toString();
                const auto timelineConfirmRequested = QMetaObject::invokeMethod(
                    window, "requestTimelineDeletion",
                    Q_ARG(QVariant, QVariant(entryId)),
                    Q_ARG(QVariant, QVariant(QStringLiteral("已完成第二步验证"))));
                auto* timelineConfirm = window->findChild<QObject*>(
                    QStringLiteral("deleteTimelineConfirmDialog"));
                const auto timelineProtected = timelineConfirmRequested && timelineConfirm &&
                    timelineConfirm->property("visible").toBool() &&
                    controller.timeline().size() == 2;
                if (timelineConfirm) QMetaObject::invokeMethod(timelineConfirm, "reject");

                const auto correctedOccurred = QDateTime::currentDateTime().addSecs(-3600);
                const auto timelineTimeSaved = controller.saveTimelineEntry(
                    entryId, QStringLiteral("progress"),
                    QStringLiteral("已完成第二步验证"),
                    correctedOccurred.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
                controller.deleteTimelineEntry(entryId);
                bool deletedEntryFound = false;
                for (const auto& value : controller.trashTimelineEntries()) {
                    if (value.toMap().value(QStringLiteral("id")).toString() == entryId) {
                        deletedEntryFound = true;
                        break;
                    }
                }
                const auto timelineInTrash = controller.timeline().size() == 1 &&
                    deletedEntryFound;
                const auto restoredEntry = controller.restoreTimelineEntry(entryId);
                bool restoredEntryTimeMatches = false;
                for (const auto& value : controller.timeline()) {
                    const auto item = value.toMap();
                    if (item.value(QStringLiteral("id")).toString() == entryId &&
                        item.value(QStringLiteral("occurredAt")).toString() ==
                            correctedOccurred.toString(
                                QStringLiteral("yyyy-MM-dd HH:mm:ss"))) {
                        restoredEntryTimeMatches = true;
                        break;
                    }
                }
                const auto timelineRestored = restoredEntry &&
                    controller.timeline().size() == 2 && restoredEntryTimeMatches;

                auto* calendar = window->findChild<QObject*>(
                    QStringLiteral("issueCalendar"));
                const auto rangeDate = QDateTime::currentDateTime().addDays(-1);
                const auto calendarConfigured = calendar &&
                    calendar->setProperty("displayMode", QStringLiteral("active_range")) &&
                    calendar->setProperty("selectedDate", rangeDate);
                QTimer::singleShot(100, &app,
                    [&app, window, &controller, issueId, creationSaved,
                     progressAdded, progressFresh, detailsOpened, detailsFresh,
                     progressHistoryComplete, issueProtected, timelineProtected, timelineTimeSaved,
                     timelineInTrash, timelineRestored, calendarConfigured,
                     completed, resolutionEdited, repeatedCompletePreserved,
                     reopenedClearedResolution, transitionedCompletionRefreshed] {
                        const auto* dayList = window->findChild<QObject*>(
                            QStringLiteral("calendarDayEventList"));
                        const auto rangeVisible = calendarConfigured && dayList &&
                            dayList->property("count").toInt() >= 1;
                        const auto deleted = controller.deleteIssue(issueId);
                        const auto trashContainsIssue = [&controller, &issueId] {
                            for (const auto& value : controller.trashIssues()) {
                                if (value.toMap().value(QStringLiteral("id")).toString() ==
                                    issueId) return true;
                            }
                            return false;
                        };
                        const auto issueInTrash = trashContainsIssue();
                        bool stillListed = false;
                        for (const auto& value : controller.calendarIssues()) {
                            if (value.toMap().value(QStringLiteral("id")).toString() == issueId) {
                                stillListed = true;
                                break;
                            }
                        }
                        auto* trash = window->findChild<QObject*>(
                            QStringLiteral("trashDialog"));
                        const auto trashOpened = trash &&
                            QMetaObject::invokeMethod(trash, "open") &&
                            trash->property("visible").toBool();
                        if (trash) QMetaObject::invokeMethod(trash, "close");
                        const auto restored = controller.restoreIssue(issueId);
                        const auto restoredVisible = restored &&
                            !trashContainsIssue();
                        const auto deletedAgain = controller.deleteIssue(issueId);
                        const auto permanentProtected = QMetaObject::invokeMethod(
                            window, "requestPermanentDeletion",
                            Q_ARG(QVariant, QVariant(QStringLiteral("issue"))),
                            Q_ARG(QVariant, QVariant(issueId)),
                            Q_ARG(QVariant, QVariant(QStringLiteral("生命周期验证事件"))));
                        auto* permanentConfirm = window->findChild<QObject*>(
                            QStringLiteral("permanentDeleteConfirmDialog"));
                        const auto permanentDialogVisible = permanentProtected &&
                            permanentConfirm &&
                            permanentConfirm->property("visible").toBool() &&
                            trashContainsIssue();
                        if (permanentConfirm)
                            QMetaObject::invokeMethod(permanentConfirm, "reject");
                        const auto purged = controller.permanentlyDeleteIssue(issueId);
                        const auto trashEmpty = !trashContainsIssue();
                        const auto valid = creationSaved && progressAdded && progressFresh &&
                            completed && resolutionEdited && repeatedCompletePreserved &&
                            reopenedClearedResolution && transitionedCompletionRefreshed &&
                            detailsOpened && detailsFresh && progressHistoryComplete && issueProtected &&
                            timelineProtected && timelineTimeSaved && timelineInTrash &&
                            timelineRestored && rangeVisible && deleted && issueInTrash &&
                            !stillListed && trashOpened && restoredVisible && deletedAgain &&
                            permanentDialogVisible && purged && trashEmpty &&
                            controller.selectedIssue().isEmpty();
                        if (!valid) {
                            QTextStream(stderr)
                                << "IssueTrace lifecycle/calendar check failed: creation="
                                << creationSaved << ", progressAdded=" << progressAdded
                                << ", progressFresh=" << progressFresh
                                << ", completed=" << completed
                                << ", resolutionEdited=" << resolutionEdited
                                << ", repeatedCompletePreserved=" << repeatedCompletePreserved
                                << ", reopenedClearedResolution=" << reopenedClearedResolution
                                << ", transitionedCompletionRefreshed="
                                << transitionedCompletionRefreshed
                                << ", detailsOpened=" << detailsOpened
                                << ", detailsFresh=" << detailsFresh
                                << ", progressHistoryComplete=" << progressHistoryComplete
                                << ", issueProtected=" << issueProtected
                                << ", timelineProtected=" << timelineProtected
                                << ", timelineTimeSaved=" << timelineTimeSaved
                                << ", timelineInTrash=" << timelineInTrash
                                << ", timelineRestored=" << timelineRestored
                                << ", rangeVisible=" << rangeVisible
                                << ", deleted=" << deleted
                                << ", issueInTrash=" << issueInTrash
                                << ", stillListed=" << stillListed
                                << ", trashOpened=" << trashOpened
                                << ", restoredVisible=" << restoredVisible
                                << ", deletedAgain=" << deletedAgain
                                << ", permanentDialogVisible=" << permanentDialogVisible
                                << ", purged=" << purged
                                << ", trashEmpty=" << trashEmpty << '\n';
                            app.exit(10);
                            return;
                        }
                        app.exit(0);
                    });
            });
    }
    if (arguments.contains(QStringLiteral("--verify-two-pane-navigation"))) {
        const auto token = QString::number(QCoreApplication::applicationPid());
        const auto sourceParent = QStringLiteral("支付域-") + token;
        const auto targetGroup = QStringLiteral("目标域-") + token;
        const auto movedParent = targetGroup + QStringLiteral("/") + sourceParent;
        controller.createQuickIssue(QStringLiteral("支付域事件"), QString{});
        auto grouped = controller.selectedIssue();
        grouped.insert(QStringLiteral("group_name"), sourceParent + QStringLiteral("/回调"));
        grouped.insert(QStringLiteral("tags"), QStringLiteral("线上,超时"));
        grouped.insert(QStringLiteral("service"), QStringLiteral("支付服务"));
        grouped.insert(QStringLiteral("version"), QStringLiteral("v2.3"));
        grouped.insert(QStringLiteral("ticket"), QStringLiteral("INC-100"));
        const auto groupedSaved = controller.saveIssue(grouped);
        controller.createQuickIssue(QStringLiteral("目标域事件"), QString{});
        auto target = controller.selectedIssue();
        target.insert(QStringLiteral("group_name"), targetGroup);
        const auto targetSaved = controller.saveIssue(target);
        const auto sortPeer = QStringLiteral("排序参照-") + token;
        controller.createQuickIssue(QStringLiteral("排序参照事件"), QString{});
        auto peer = controller.selectedIssue();
        peer.insert(QStringLiteral("group_name"), sortPeer);
        const auto peerSaved = controller.saveIssue(peer);
        const auto defaultCreated = controller.createQuickIssue(
            QStringLiteral("默认分组事件"), QString{});
        const auto quickMetadataCreated = controller.createQuickIssue(
            QStringLiteral("快捷字段事件"), QStringLiteral("王五"),
            QStringLiteral("赵六"), sourceParent, QStringLiteral("回归,快捷"),
            QStringLiteral("v9.0"), QStringLiteral("快捷服务"),
            QStringLiteral("high"), QStringLiteral("快速记录中的事件描述"),
            QStringLiteral("INC-QUICK"));
        const auto quickFormSaved =
            controller.selectedIssue().value(QStringLiteral("original_problem")).toString() ==
                QStringLiteral("快速记录中的事件描述") &&
            controller.selectedIssue().value(QStringLiteral("ticket")).toString() ==
                QStringLiteral("INC-QUICK");
        const auto groupMoved = controller.moveIssueGroup(
            sourceParent, targetGroup, QStringLiteral("child"));
        const auto groupSortedAfter = controller.moveIssueGroup(
            targetGroup, sortPeer, QStringLiteral("after"));
        bool afterPlacementWorked = false;
        {
            int targetIndex = -1;
            int peerIndex = -1;
            int index = 0;
            for (const auto& value : controller.issueGroups()) {
                const auto path = value.toMap().value(QStringLiteral("path")).toString();
                if (path == targetGroup) targetIndex = index;
                if (path == sortPeer) peerIndex = index;
                ++index;
            }
            afterPlacementWorked = targetIndex > peerIndex && peerIndex >= 0;
        }
        const auto groupSortedBefore = controller.moveIssueGroup(
            targetGroup, sortPeer, QStringLiteral("before"));
        controller.filterIssues(QStringLiteral("支付域事件"), QString{},
                                QStringLiteral("支付服务"), QString{},
                                QStringLiteral("updated_desc"), 0, QString{},
                                QStringLiteral("线上,超时"), QString{}, 0, 0, movedParent,
                                QStringLiteral("2.3"), QStringLiteral("INC-1"));
        QTimer::singleShot(100, &app,
            [&app, window, &controller, groupedSaved, targetSaved, peerSaved,
             defaultCreated, quickMetadataCreated, quickFormSaved, groupMoved, groupSortedAfter,
             groupSortedBefore,
             movedParent, targetGroup, sortPeer, afterPlacementWorked] {
                const auto* editorList = window->findChild<QObject*>(
                    QStringLiteral("issueEditorList"));
                const auto* inbox = window->findChild<QObject*>(
                    QStringLiteral("issueInbox"));
                auto* managementTab = window->findChild<QObject*>(
                    QStringLiteral("managementTab"));
                auto* recordTab = window->findChild<QObject*>(
                    QStringLiteral("recordTab"));
                auto* calendarTab = window->findChild<QObject*>(
                    QStringLiteral("calendarTab"));
                auto* navigationTabs = window->findChild<QObject*>(
                    QStringLiteral("mainNavigationTabs"));
                const auto* calendar = window->findChild<QObject*>(
                    QStringLiteral("issueCalendar"));
                const auto* managementSearch = window->findChild<QObject*>(
                    QStringLiteral("managementSearchInput"));
                auto* advancedFilters = window->findChild<QObject*>(
                    QStringLiteral("advancedFiltersButton"));
                const auto* advancedPanel = window->findChild<QObject*>(
                    QStringLiteral("advancedFiltersPanel"));
                const auto openedAdvancedFilters = advancedFilters &&
                    QMetaObject::invokeMethod(advancedFilters, "activate");
                const auto advancedFilterLayoutReady = openedAdvancedFilters &&
                    managementSearch && advancedPanel &&
                    advancedPanel->property("visible").toBool();
                bool hasParentGroup = false;
                bool hasChildGroup = false;
                bool hasDefaultGroup = false;
                int targetGroupIndex = -1;
                int sortPeerIndex = -1;
                int groupIndex = 0;
                for (const auto& value : controller.issueGroups()) {
                    const auto group = value.toMap();
                    const auto path = group.value(QStringLiteral("path")).toString();
                    hasParentGroup = hasParentGroup || path == movedParent;
                    hasChildGroup = hasChildGroup ||
                        path == movedParent + QStringLiteral("/回调");
                    hasDefaultGroup = hasDefaultGroup ||
                        (path == QStringLiteral("__default__") &&
                         group.value(QStringLiteral("count")).toInt() >= 1);
                    if (path == targetGroup) targetGroupIndex = groupIndex;
                    if (path == sortPeer) sortPeerIndex = groupIndex;
                    ++groupIndex;
                }
                const auto beforePlacementWorked = targetGroupIndex >= 0 &&
                    targetGroupIndex < sortPeerIndex;
                const auto hasMovableDragProxy = inbox &&
                    inbox->property("groupDragUsesMovableProxy").toBool();
                const auto openedRecord = recordTab &&
                    QMetaObject::invokeMethod(recordTab, "activate");
                const auto recordExclusive = openedRecord && managementTab &&
                    !managementTab->property("checked").toBool() &&
                    recordTab->property("checked").toBool() && calendarTab &&
                    !calendarTab->property("checked").toBool();
                const auto openedCalendar = calendarTab &&
                    QMetaObject::invokeMethod(calendarTab, "activate");
                const auto calendarExclusive = openedCalendar && managementTab &&
                    recordTab && !managementTab->property("checked").toBool() &&
                    !recordTab->property("checked").toBool() &&
                    calendarTab->property("checked").toBool() &&
                    navigationTabs->property("currentIndex").toInt() == 2;
                const auto openedManagement = managementTab &&
                    QMetaObject::invokeMethod(managementTab, "activate");
                const auto managementExclusive = openedManagement && navigationTabs &&
                    managementTab->property("checked").toBool() &&
                    !recordTab->property("checked").toBool() &&
                    !calendarTab->property("checked").toBool() &&
                    navigationTabs->property("currentIndex").toInt() == 0;
                const auto historyOptionsReady =
                    controller.reporterOptions().contains(QStringLiteral("王五")) &&
                    controller.assigneeOptions().contains(QStringLiteral("赵六")) &&
                    controller.groupOptions().contains(movedParent) &&
                    controller.versionOptions().contains(QStringLiteral("v9.0")) &&
                    controller.serviceOptions().contains(QStringLiteral("快捷服务"));
                if (!editorList || !groupedSaved || !targetSaved || !peerSaved ||
                    !calendar || !advancedFilterLayoutReady || !defaultCreated ||
                    !quickMetadataCreated || !quickFormSaved ||
                    !groupMoved || !groupSortedAfter ||
                    !groupSortedBefore || !afterPlacementWorked ||
                    controller.editorIssues().size() < 5 ||
                    controller.calendarIssues().size() < 5 ||
                    controller.issues().isEmpty() || !hasParentGroup ||
                    !hasChildGroup || !hasDefaultGroup || !hasMovableDragProxy ||
                    !beforePlacementWorked || !historyOptionsReady || !recordExclusive ||
                    !calendarExclusive || !managementExclusive) {
                    QTextStream(stderr)
                        << "IssueTrace two-pane navigation check failed: editor="
                        << (editorList != nullptr)
                        << ", editorIssues=" << controller.editorIssues().size()
                        << ", groupedIssues=" << controller.issues().size()
                        << ", parent=" << hasParentGroup
                        << ", child=" << hasChildGroup
                        << ", default=" << hasDefaultGroup
                        << ", movableDragProxy=" << hasMovableDragProxy
                        << ", afterPlacement=" << afterPlacementWorked
                        << ", beforePlacement=" << beforePlacementWorked
                        << ", historyOptions=" << historyOptionsReady
                        << ", advancedFilters=" << advancedFilterLayoutReady
                        << ", reporters=" << controller.reporterOptions().join(',')
                        << ", assignees=" << controller.assigneeOptions().join(',')
                        << ", groups=" << controller.groupOptions().join(',')
                        << ", versions=" << controller.versionOptions().join(',')
                        << ", services=" << controller.serviceOptions().join(',')
                        << ", recordExclusive=" << recordExclusive
                        << ", calendarExclusive=" << calendarExclusive
                        << ", managementExclusive=" << managementExclusive << '\n';
                    app.exit(7);
                    return;
                }
                app.exit(0);
            });
    }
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
