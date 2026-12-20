#include "desk_application.hpp"
#include "app_controller.hpp"
#include "local_materials.hpp"

#include <sqlite3.h>
#include <QElapsedTimer>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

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
                QTimer::singleShot(100, &app, [&app, &controller, list, composer, draft,
                                               findCard, rowDraft, timeDraft, code, status] {
                    const auto entry = controller.timeline().value(0).toMap();
                    // Exercise recovery from SQLite after discarding in-memory editor state.
                    list->setProperty("entryDrafts", QVariantMap{});
                    list->setProperty("entryDrafts", controller.loadEntryDrafts());
                    auto* card = findCard();
                    auto* text = card ? card->findChild<QObject*>(QStringLiteral("timelineContentEditor")) : nullptr;
                    auto* at = card ? card->findChild<QObject*>(QStringLiteral("timelineOccurredAtEditor")) : nullptr;
                    auto* kind = card ? card->findChild<QObject*>(QStringLiteral("timelineTypeEditor")) : nullptr;
                    const auto saved = controller.loadEntryDrafts().value(
                        card ? card->property("recordId").toString() : QString{}).toMap();
                    const bool refreshed = saved.value("content").toString() == rowDraft &&
                        saved.value("occurredAt").toString() == timeDraft &&
                        saved.value("type").toString() == "conclusion" &&
                        code == 0 && status == QProcess::NormalExit &&
                        controller.timeline().size() == 2 &&
                        entry.value(QStringLiteral("content")).toString() ==
                            QStringLiteral("外部 CLI 进展") &&
                        composer->property("text").toString() == draft &&
                        card && card->property("editing").toBool() &&
                        text && text->property("text").toString() == rowDraft &&
                        at && at->property("text").toString() == timeDraft &&
                        kind && kind->property("currentValue").toString() == QStringLiteral("conclusion");
                    if (!refreshed) QTextStream(stderr) << "CLI refresh or draft preservation failed\n";
                    if (!refreshed) return app.exit(12);
                    auto* input = qobject_cast<QQuickItem*>(text);
                    if (!input || !list->window()) return app.exit(12);
                    input->forceActiveFocus();
                    QKeyEvent save(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier);
                    QCoreApplication::sendEvent(list->window(), &save);
                    for (const auto& record : controller.timeline())
                        if (record.toMap().value("content") == rowDraft &&
                            record.toMap().value("type") == "conclusion") return app.quit();
                    QTextStream(stderr) << "Timeline editor shortcut failed\n";
                    app.exit(12);
                });
            });
        });
    QObject::connect(cli, &QProcess::errorOccurred, &app, [&app, cli](QProcess::ProcessError error) {
        QTextStream(stderr) << "Workspace CLI error " << int(error) << ": " << cli->errorString() << Qt::endl;
        app.exit(12);
    });
    cli->start(qEnvironmentVariable("ISSUETRACE_TEST_CLI"), {
        QStringLiteral("local"), QStringLiteral("record"), QStringLiteral("--workspace"),
        controller.workspacePath(), QStringLiteral("--event"),
        controller.selectedIssue().value(QStringLiteral("id")).toString(),
        QStringLiteral("--type"), QStringLiteral("progress"),
        QStringLiteral("--text"), QStringLiteral("外部 CLI 进展")});
}

int runScenario(QApplication& app, QQuickWindow* window, AppController& controller) {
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
                    controller.filterTimeline(QStringLiteral("验证日志.LOG"), QStringLiteral("conclusion"));
                    const bool excluded = controller.timelineMatches() == 0;
                    controller.filterTimeline(QStringLiteral("验证日志.LOG"), {});
                    const auto record = controller.timelinePage().value(0).toMap();
                    controller.filterTimeline({}, {});
                    if (!excluded || !error.isEmpty() || record.value(QStringLiteral("content")).toString() != description ||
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
    } else if (arguments.contains(QStringLiteral("--verify-scroll-layout"))) {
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
    } else if (arguments.contains(QStringLiteral("--verify-status-refresh"))) {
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
    } else if (arguments.contains(QStringLiteral("--verify-worklist-sidebar"))) {
        window->resize(900, 600);
        window->setProperty("currentPage", 1);
        controller.createQuickIssue("支付回调超时，等待客户补充生产日志", "");
        controller.setSelectedIssueStatus("waiting");
        const auto waiting = controller.selectedIssue().value("id").toString();
        {
            issuetrace::IssueStore store(local_materials::nativePath(controller.workspacePath()));
            store.setIssueReminder(waiting.toStdString(), QDateTime::currentMSecsSinceEpoch() - 1000);
        }
        controller.createQuickIssue("网关消费延迟", "");
        controller.setSelectedIssueStatus("investigating");
        controller.startSelectedIssueTimer();
        controller.addTimelineEntry("progress", "正在检查线程池");
        auto notifications = std::make_shared<int>(0);
        QObject::connect(&controller, &AppController::reminderDue, &app,
                         [notifications] { ++*notifications; });
        controller.filterEditorIssues("", "updated_desc", "线程池");
        controller.checkReminders();
        const auto filtered = controller.editorIssues().size() == 1 &&
            controller.worklists()["attention"].toList().isEmpty() &&
            controller.worklists()["running"].toList().size() == 1;
        controller.remindSelectedIssueIn(30);
        controller.checkReminders();
        controller.filterEditorIssues("", "updated_desc", "");
        QTimer::singleShot(180, &app, [&app, window, &controller, notifications, filtered] {
            auto* tabs = window->findChild<QObject*>("worklistTabs");
            auto* list = window->findChild<QObject*>("worklistEvents");
            auto* editor = window->findChild<QQuickItem*>("issueEditorList");
            const auto count = [&](int section) {
                tabs->setProperty("currentIndex", section);
                return list->property("count").toInt();
            };
            if (!filtered || *notifications != 1 || !tabs || !list || !editor ||
                tabs->property("count").toInt() != 4 || tabs->property("width").toReal() > editor->width() ||
                count(0) != 1 || count(1) != 2 || count(2) != 1 || count(3) != 1) {
                QTextStream(stderr) << "Worklist filter, layout or reminder isolation failed\n";
                app.exit(13);
                return;
            }
            controller.pauseSelectedIssueTimer();
            app.exit(count(3) == 0 ? 0 : 13);
        });
    } else if (arguments.contains(QStringLiteral("--verify-custom-reminder"))) {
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
    } else if (arguments.contains(QStringLiteral("--verify-team-load"))) {
        sqlite3* db = nullptr;
        const auto path = QDir(controller.workspacePath()).filePath("issuetrace.db").toUtf8();
        if (sqlite3_open(path.constData(), &db) != SQLITE_OK) return 30;
        // Default to minute-spaced entries across several days. A dense import
        // can be measured with ISSUETRACE_TEST_DENSE_TIMELINE=1.
        const auto spacing = qEnvironmentVariableIntValue("ISSUETRACE_TEST_DENSE_TIMELINE") ? 1 : 60000;
        const auto seed = QByteArray(R"SQL(
            BEGIN;
            WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<1000)
            INSERT INTO issues(id,title,created_at,updated_at,status_changed_at)
                SELECT 'local-'||i,'事件 '||i,1700000000000,1700000000000,1700000000000 FROM n;
            INSERT INTO relay_links SELECT 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',rowid,1,id FROM issues;
            INSERT INTO metadata SELECT 'return.progress.'||id,'草稿' FROM issues WHERE rowid%5=1;
            WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<10000)
            INSERT INTO timeline_entries(id,issue_id,type,content_markdown,occurred_at,created_at,updated_at)
                SELECT 'entry-'||i,'local-1','progress','排查记录 '||i,1700000000000+i*STEP,
                       1700000000000+i*STEP,1700000000000+i*STEP FROM n;
            UPDATE timeline_entries SET content_markdown='首次排查' WHERE id='entry-1';
            COMMIT;
        )SQL").replace("STEP", QByteArray::number(spacing));
        const auto seeded = sqlite3_exec(db, seed.constData(), nullptr, nullptr, nullptr);
        if (seeded != SQLITE_OK) QTextStream(stderr) << sqlite3_errmsg(db) << Qt::endl;
        sqlite3_close(db);
        if (seeded != SQLITE_OK) return 31;
        window->setProperty("currentPage", 1);
        QElapsedTimer clock;
        clock.start();
        controller.selectIssue("local-1");
        QApplication::processEvents();
        const auto timelineMs = clock.elapsed();
        auto* list = window->findChild<QObject*>("detailScroll");
        auto* search = window->findChild<QObject*>("timelineSearch");
        if (!list || !search || controller.timelineTotal() != 10000 ||
            controller.timelinePage().size() != 100 || list->property("count").toInt() != 100 ||
            controller.timelinePage().front().toMap()["id"] != "entry-10000") return 32;
        auto* more = window->findChild<QObject*>("loadEarlierRecords");
        if (!more || !QMetaObject::invokeMethod(more, "clicked") ||
            controller.timelinePage().size() != 200 ||
            controller.timelinePage().at(100).toMap()["id"] != "entry-9900") return 37;
        int grouped = 0;
        for (const auto& count : controller.timelineDayCounts()) grouped += count.toInt();
        if (grouped != 200) return 38;
        clock.restart();
        search->setProperty("text", "排查记录");
        QTextStream(stdout) << "search_ms=" << clock.elapsed() << " matches=" << controller.timelineMatches()
                            << " loaded=" << controller.timelinePage().size() << Qt::endl;
        if (controller.timelineMatches() != 9999 || list->property("count").toInt() != 100 ||
            !controller.loadMoreTimeline() || controller.timelinePage().size() != 200) return 51;
        search->setProperty("text", "首次排查");
        if (list->property("count").toInt() != 1) return 39;
        search->setProperty("text", "");
        if (list->property("count").toInt() != 200) return 40;
        const auto complete = controller.timeline();
        if (complete.size() != 10000) return 41;
        for (int index : {0, 999, 9999}) {
            const auto expected = QDateTime::fromMSecsSinceEpoch(1700000000000LL + (10000 - index) * spacing);
            if (complete.at(index).toMap().value("occurredAt") !=
                expected.toString("yyyy-MM-dd HH:mm:ss")) return 42;
        }
        controller.selectIssue("local-2");
        if (!controller.timeline().isEmpty() || controller.timelineTotal()) return 43;
        controller.selectIssue("local-1");
        if (controller.timelinePage().size() != 100) return 44;
        // External writes can shift page boundaries between two load requests.
        sqlite3* editor = nullptr;
        if (sqlite3_open(path.constData(), &editor) != SQLITE_OK) return 47;
        const auto changed = sqlite3_exec(editor,
            "UPDATE timeline_entries SET occurred_at=1800000000000 WHERE id='entry-1'",
            nullptr, nullptr, nullptr);
        sqlite3_close(editor);
        if (changed != SQLITE_OK || !controller.loadMoreTimeline() ||
            controller.timelinePage().size() != 200 || controller.timelinePage().first().toMap()["id"] != "entry-1" ||
            controller.timelinePage().last().toMap()["id"] != "entry-9802") return 48;
        controller.refreshIssues();
        controller.filterIssues({{"scope", "title"}, {"text", "事件 1"}});
        controller.filterIssues({{"scope", "title"}, {"text", "事件 2"}});
        controller.filterIssues({{"scope", "title"}, {"text", "事件 999"}});
        if (!controller.searching()) return 45;
        clock.restart();
        while (controller.searching() && clock.elapsed() < 5000) QApplication::processEvents();
        if (controller.searching() || controller.issues().size() != 1 ||
            controller.issues().front().toMap()["id"] != "local-999" ||
            controller.managementModel()->rowCount() != 1) return 46;
        IssueListModel model;
        const QVariantMap a{{"id","a"}}, b{{"id","b"}}, c{{"id","c"}};
        model.replace({a,b,c});
        QPersistentModelIndex retained(model.index(1));
        auto revised = c;
        revised["title"] = "更新";
        model.replace({revised,a,b});
        if (!retained.isValid() || retained.row() != 2 || retained.data(Qt::UserRole).toMap() != b) return 49;
        model.replace({revised,b});
        model.replace({c,b});
        if (!retained.isValid() || retained.row() != 1 || model.rows().front().toMap() != c) return 50;
        auto* inbox = window->findChild<QObject*>("relayInboxDialog");
        if (!inbox || !QMetaObject::invokeMethod(inbox, "open")) return 33;
        auto* client = inbox->property("client").value<QObject*>();
        clock.restart();
        if (!client || !QMetaObject::invokeMethod(client, "login", Q_ARG(QString, arguments.last()),
                Q_ARG(QString, QString("alice") + QString(40, 'x')), Q_ARG(bool, true), Q_ARG(bool, true))) return 34;
        auto* timer = new QTimer(&app);
        QObject::connect(timer, &QTimer::timeout, &app, [&app, inbox, clock, timelineMs] {
            const auto total = inbox->property("total").toInt();
            if (total < 0) return;
            QTextStream(stdout) << "timeline_ms=" << timelineMs << " inbox_ms=" << clock.elapsed()
                                << " tasks=" << total << Qt::endl;
            app.exit(total == 600 && !inbox->property("incomplete").toBool() ? 0 : 35);
        });
        timer->start(1);
        QTimer::singleShot(30000, &app, [&app] { app.exit(36); });
    } else if (arguments.contains(QStringLiteral("--verify-team-poll"))) {
        auto* inbox = window->findChild<QObject*>("relayInboxDialog");
        if (!inbox || !QMetaObject::invokeMethod(inbox, "open")) return 16;
        auto* client = inbox->property("client").value<QObject*>();
        if (!client || !QMetaObject::invokeMethod(client, "login", Q_ARG(QString, arguments.last()),
                Q_ARG(QString, QString("alice") + QString(40, 'x')), Q_ARG(bool, true), Q_ARG(bool, true))) return 16;
        auto* timer = new QTimer(&app);
        QObject::connect(timer, &QTimer::timeout, &app, [&, inbox, client, stage = 0]() mutable {
            if (inbox->property("total").toInt() < 0 || inbox->property("busy").toBool()) return;
            if (inbox->property("total").toInt() != 3 || inbox->property("incomplete").toBool() != (stage == 3))
                return app.exit(17);
            if (stage++ == 0) {
                if (inbox->property("unread").toInt() != 3 ||
                    !QMetaObject::invokeMethod(inbox, "markRead", Q_ARG(QVariant, inbox->property("displayed"))) ||
                    !QMetaObject::invokeMethod(inbox, "close")) return app.exit(18);
                return;
            }
            if (stage == 2 || stage == 3) {
                if (inbox->property("unread").toInt() != stage - 2 ||
                    !QMetaObject::invokeMethod(inbox, "startPoll") ||
                    !inbox->property("polling").toBool()) return app.exit(19);
                return;
            }
            if (inbox->property("unread").toInt() != 1 || inbox->property("polling").toBool() ||
                !QMetaObject::invokeMethod(client, "logout") || inbox->property("total").toInt() != -1)
                return app.exit(20);
            app.quit();
        });
        timer->start(100);
        QTimer::singleShot(10000, &app, [&app] { app.exit(21); });
    } else if (arguments.contains(QStringLiteral("--verify-team-tasks"))) {
        auto* inbox = window->findChild<QObject*>("relayInboxDialog");
        if (!inbox || !QMetaObject::invokeMethod(inbox, "open")) return 15;
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto page = [&](const QVariantList& rows, bool more) {
            return QMetaObject::invokeMethod(inbox->property("client").value<QObject*>(), "page",
                Q_ARG(QString, QString(32, 'a')), Q_ARG(QString, QString("alice")),
                Q_ARG(QVariantList, rows), Q_ARG(bool, more));
        };
        const auto shown = [&](const QString& key) {
            inbox->setProperty("filter", key);
            const auto displayed = inbox->property("displayed");
            return displayed.metaType() == QMetaType::fromType<QJSValue>()
                ? displayed.value<QJSValue>().toVariant().toList() : displayed.toList();
        };
        const QVariantMap mine{{"id", 1}, {"title", "更新"}, {"revision", 3}, {"nextCheckpointAt", now+1200}};
        const QVariantMap incoming{{"id", 2}, {"revision", 1}, {"title", "移交"}, {"offer", QVariantMap{
            {"sender", "bob"}, {"dueAt", now-60}}}};
        inbox->setProperty("pages", 49);
        if (!page({mine}, true) || inbox->property("coverage").toString().isEmpty()) return 15;
        inbox->setProperty("fetchingIncoming", true);
        if (!page({incoming, incoming}, false)) return 15;
        const auto all = shown("all");
        if (all.size() != 2 || all.first().toMap().value("id").toInt() != 2 ||
            shown("urgent").size() != 2 || shown("materials").size() != 1 ||
            shown("incoming").size() != 1 || !shown("draft").isEmpty()) {
            QTextStream(stderr) << "Team task aggregation failed: " << all.size() << Qt::endl;
            return 15;
        }
        if (inbox->property("unread").toInt() != 2 ||
            !QMetaObject::invokeMethod(inbox, "markRead", Q_ARG(QVariant, QVariant(QVariantList{mine}))) ||
            inbox->property("unread").toInt() != 1) return 15;
        auto synced = all.last().toMap();
        synced["localRevision"] = 3;
        synced["nextCheckpointAt"] = now + 3600;
        synced["draft"] = "进展";
        inbox->setProperty("rows", QVariantList{synced});
        if (shown("draft").size() != 1 || !shown("materials").isEmpty() || !shown("urgent").isEmpty()) return 15;
        auto outgoing = mine;
        outgoing["nextCheckpointAt"] = now + 7200;
        outgoing["offer"] = QVariantMap{{"dueAt", now - 20}, {"recipient", "bob"}};
        if (!page({outgoing}, false)) return 15;
        const auto overdue = shown("urgent");
        if (overdue.size() != 1 || overdue.first().toMap().value("due").toLongLong() != now - 20 ||
            !shown("incoming").isEmpty()) return 15;
        outgoing.remove("offer");
        outgoing["followupActions"] = QVariantList{QVariantMap{{"reason", "handoff"}}};
        if (!page({outgoing}, false) || shown("urgent").size() != 1) return 15;
        inbox->setProperty("rows", QVariantList{synced});
        inbox->setProperty("now", double(now + 1800));
        if (shown("urgent").size() != 1) return 15;
        QTimer::singleShot(150, &app, &QCoreApplication::quit);
    } else if (arguments.contains(QStringLiteral("--verify-return-evidence"))) {
        auto* quick = window->findChild<QObject*>("quickCreateDialog");
        auto* title = quick ? quick->findChild<QQuickItem*>("event-form-title") : nullptr;
        if (!title || !QMetaObject::invokeMethod(quick, "begin")) return 14;
        title->forceActiveFocus();
        title->setProperty("text", "草稿标题");
        QKeyEvent save(QEvent::KeyPress, Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
        QCoreApplication::sendEvent(window, &save);
        if (controller.selectedIssue().value("title") != "草稿标题" ||
            controller.selectedIssue().value("status") != "investigating") {
            QTextStream(stderr) << "Quick create shortcut failed\n";
            return 14;
        }
        const auto add = [&](const QString& type, const QString& body) {
            if (!controller.addTimelineEntry(type, body)) return QString{};
            return controller.timeline().first().toMap().value("id").toString();
        };
        const auto first = add("progress", "首先核查");
        const auto note = add("note", "私人笔记");
        const auto last = add("conclusion", "最终结论");
        auto* ret = window->findChild<QObject*>("relayReturnDialog");
        auto* picker = ret ? ret->findChild<QObject*>("returnEvidenceDialog") : nullptr;
        auto* text = ret ? ret->findChild<QObject*>("relayDraftText") : nullptr;
        const auto toggle = [&](const QString& id) {
            return !id.isEmpty() && QMetaObject::invokeMethod(picker, "toggle", Q_ARG(QVariant, QVariant(id)));
        };
        if (!text || !picker || !QMetaObject::invokeMethod(ret, "begin", Q_ARG(QVariant, QVariant(1))) ||
            !text->setProperty("text", "保留原文") || !QMetaObject::invokeMethod(picker, "begin") ||
            !toggle(note) || !toggle(last) || !toggle(first) || !picker->property("ready").toBool() ||
            !QMetaObject::invokeMethod(picker, "copyPrompt")) {
            QTextStream(stderr) << "Could not select return evidence\n";
            return 14;
        }
        const auto prompt = controller.clipboardText();
        if (!prompt.contains(first) || !prompt.contains(last) || !prompt.contains("handoff") ||
            prompt.contains(note) || prompt.contains("首先核查") || prompt.contains("最终结论") ||
            prompt.contains("私人笔记") || !QMetaObject::invokeMethod(picker, "appendSelection")) {
            QTextStream(stderr) << "Incorrect evidence prompt\n";
            return 14;
        }
        const auto body = text->property("text").toString();
        if (!body.startsWith("保留原文") || body.contains("私人笔记") ||
            !body.contains("首先核查") || body.indexOf("首先核查") >= body.indexOf("最终结论")) return 14;
        if (!QMetaObject::invokeMethod(picker, "begin") || !toggle(first) || !toggle(last)) return 14;
        const auto params = QJsonDocument::fromJson(prompt.mid(prompt.indexOf('{'),
            prompt.indexOf('}') - prompt.indexOf('{') + 1).toUtf8()).object();
        auto result = params;
        result["body"] = "交接草稿";
        result["questions"] = QJsonArray{"内部核对"};
        const auto preview = [&](const QJsonObject& data) {
            QApplication::clipboard()->setText("```json\n" + QString::fromUtf8(QJsonDocument(data).toJson()) + "```");
            return QMetaObject::invokeMethod(picker, "readPreview") &&
                   picker->property("preview").value<QJSValue>().isObject();
        };
        for (const auto& key : {"event_id", "purpose", "expected_updated_at_ms", "record_ids"}) {
            auto wrong = result;
            wrong[key] = "wrong";
            if (QString::fromLatin1(key) == "record_ids") wrong[key] = QJsonArray{first, note};
            if (QString::fromLatin1(key) == "expected_updated_at_ms") wrong[key] = 1;
            if (preview(wrong) || text->property("text") != body) return 14;
        }
        auto large = result;
        const auto budget = controller.returnTextLimit() - controller.returnTextBytes(body) - 2;
        large["body"] = QString(budget - 2, 'a') + "中";
        if (!preview(large) || picker->property("fits").toBool() ||
            !QMetaObject::invokeMethod(picker, "adoptPreview") || text->property("text") != body) return 14;
        large["body"] = QString(budget - 3, 'a') + "中";
        if (!preview(large) || !picker->property("fits").toBool()) return 14;
        if (!preview(result) || text->property("text") != body ||
            !QMetaObject::invokeMethod(picker, "adoptPreview") ||
            text->property("text") != body + "\n\n交接草稿") {
            QTextStream(stderr) << "Draft preview or append failed\n";
            return 14;
        }
        QTimer::singleShot(0, &app, &QCoreApplication::quit);
    } else if (arguments.contains(QStringLiteral("--verify-description-image"))) {
        auto temporary = std::make_shared<QTemporaryDir>();
        const auto imagePath = temporary->filePath(QStringLiteral("描述图片.png"));
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::blue);
        const auto imageSaved = image.save(imagePath);
        const auto staged = imageSaved && controller.addQuickDescriptionImage(
            QUrl::fromLocalFile(imagePath));
        const QVariantMap form{{"title", "事件描述图片验证"}, {"priority", "high"},
                               {"original_problem", "换行\n保留"}, {"assignee", "张三 111"}};
        controller.queueQuickDraft(form);
        controller.queueReturnDraft("a", "progress", "个人排查结果");
        controller.queueReturnDraft("a", "propose", "待接手");
        controller.queueReturnDraft("b", "complete", "结案材料");
        const auto original = controller.workspacePath();
        controller.chooseWorkspace(QUrl::fromLocalFile(temporary->filePath("second")));
        if (controller.workspacePath() == original || !controller.quickDescriptionImages().isEmpty() ||
            controller.loadQuickDraft().contains("title") || !controller.returnDraft("a", "progress").isEmpty())
            return 6;
        controller.chooseWorkspace(QUrl::fromLocalFile(original));
        if (!QFile::remove(imagePath)) return 6;
        {
            AppController reopened;
            if (reopened.loadQuickDraft() != form || reopened.quickDescriptionImages().size() != 1 ||
                reopened.returnDraft("a", "progress") != "个人排查结果" ||
                reopened.returnDraft("a", "propose") != "待接手" ||
                !reopened.returnDraft("a", "complete").isEmpty() ||
                reopened.returnDraft("b", "complete") != "结案材料") return 6;
        }
        auto* quick = window->findChild<QObject*>("quickCreateDialog");
        if (!quick || !QMetaObject::invokeMethod(quick, "begin") ||
            !quick->property("expanded").toBool() || controller.quickDescriptionImages().size() != 1 ||
            !QMetaObject::invokeMethod(quick, "close")) return 6;
        const auto created = controller.createQuickIssue(
            QStringLiteral("事件描述图片验证"), QString{});
        const auto localId = controller.selectedIssue().value("id").toString();
        auto* ret = window->findChild<QObject*>("relayReturnDialog");
        auto* text = ret ? ret->findChild<QObject*>("relayDraftText") : nullptr;
        auto* mode = ret ? ret->findChild<QObject*>("relayDraftMode") : nullptr;
        if (!text || !mode || !QMetaObject::invokeMethod(ret, "begin", Q_ARG(QVariant, QVariant(0))) ||
            !text->setProperty("text", "进展草稿") || !mode->setProperty("currentIndex", 1) ||
            !QMetaObject::invokeMethod(mode, "activated", Q_ARG(int, 1)) ||
            !text->property("text").toString().isEmpty() || !text->setProperty("text", "移交草稿") ||
            !QMetaObject::invokeMethod(ret, "keepDraft") ||
            controller.returnDraft(localId, "progress") != "进展草稿" ||
            controller.returnDraft(localId, "propose") != "移交草稿") {
            QTextStream(stderr) << "Relay mode draft isolation failed\n";
            return 6;
        }
        const auto stagedPersisted = created && image.save(imagePath) &&
            !controller.loadQuickDraft().contains("title") && controller.quickDescriptionImages().isEmpty() &&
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
    } else if (arguments.contains(QStringLiteral("--verify-timeline-edit"))) {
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
            const auto day = updated.value("occurredAt").toString().left(10);
            const auto toggled = list && !day.isEmpty() &&
                QMetaObject::invokeMethod(list, "toggleDay", Q_ARG(QVariant, QVariant(day))) &&
                list->property("collapsedDays").value<QJSValue>().property(day).toBool() &&
                QMetaObject::invokeMethod(list, "toggleDay", Q_ARG(QVariant, QVariant(day)));
            const auto focused = QMetaObject::invokeMethod(window, "writeProgress",
                Q_ARG(QVariant, controller.selectedIssue().value("id")));
            if (!toggled || !focused || !copied || !saved ||
                updated.value(QStringLiteral("type")).toString() != QStringLiteral("conclusion") ||
                updated.value(QStringLiteral("id")) != entry.value(QStringLiteral("id")) ||
                updated.value(QStringLiteral("occurredAtMs")) !=
                    entry.value(QStringLiteral("occurredAtMs")) ||
                updated.value(QStringLiteral("attachments")).toList().size() != 1) {
                QTextStream(stderr) << "IssueTrace timeline edit check failed: card="
                    << (card != nullptr) << ", copyAction=" << (copy != nullptr)
                    << ", dayToggled=" << toggled << ", focused=" << focused
                    << ", copied=" << copied << ", saved=" << saved << '\n';
                app.exit(11);
                return;
            }
            app.exit(0);
        });
    } else if (arguments.contains(QStringLiteral("--verify-tracked-duration-edit"))) {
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
                const auto allHistory = controller.timeDistribution("all", rangeEnd, "issue");
                qint64 trendTotal = 0;
                for (const auto& bucket : issueDistribution.value("trend").toList())
                    trendTotal += bucket.toMap().value("milliseconds").toLongLong();
                const auto distributionsValid =
                    allHistory.value("openNow").toInt() == 1 &&
                    allHistory.value("staleNow").toInt() == 0 &&
                    allHistory.value("cycleCount").toInt() == 0 &&
                    allHistory.value("ok").toBool() &&
                    allHistory.value("startDate").toString() ==
                        QDateTime::fromMSecsSinceEpoch(earliestStart).date().toString(Qt::ISODate) &&
                    allHistory.value("totalMilliseconds") == issueDistribution.value("totalMilliseconds") &&
                    !controller.timeDistribution("", rangeEnd, "issue").value("ok").toBool() &&
                    trendTotal == issueDistribution.value("totalMilliseconds").toLongLong() &&
                    issueDistribution.value("timedIssues").toInt() > 0 &&
                    controller.timeDistribution(rangeStart, rangeEnd, "service").value("ok").toBool() &&
                    controller.timeDistribution(rangeStart, rangeEnd, "assignee").value("ok").toBool() &&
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
                const bool drillDown = dashboardOpened &&
                    QMetaObject::invokeMethod(dashboard, "applyPreset", Q_ARG(QVariant, QVariant("week"))) &&
                    QMetaObject::invokeMethod(dashboard, "inspectRange", Q_ARG(QVariant, QVariant(0))) &&
                    dashboard->property("dimension").toString() == "issue" &&
                    dashboard->property("preset").toString() == "custom" &&
                    QMetaObject::invokeMethod(dashboard, "previousRange") &&
                    dashboard->property("preset").toString() == "week" &&
                    dashboard->property("dimension").toString() == "group";
                auto* details = window->findChild<QObject*>("dashboardEventDetails");
                const auto inspect = [&](const QString& key) {
                    return QMetaObject::invokeMethod(dashboard, "inspectMetric", Q_ARG(QVariant, QVariant(key)),
                                                      Q_ARG(QVariant, QVariant("明细"))) &&
                        details->property("visible").toBool() &&
                        details->property("title").toString().contains("1 件") &&
                        QMetaObject::invokeMethod(details, "close");
                };
                const bool inspected = details && drillDown && inspect("openNow") &&
                    QMetaObject::invokeMethod(dashboard, "applyPreset", Q_ARG(QVariant, QVariant("all"))) &&
                    inspect("timed") && inspect("created");
                QVariant report;
                const auto valid = inspected &&
                    QMetaObject::invokeMethod(dashboard, "summaryText", Q_RETURN_ARG(QVariant, report)) &&
                    report.toString().contains(QStringLiteral("当前未完成 1 件")) && saved && exactDuration && started &&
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
                        << "IssueTrace tracked duration edit check failed: inspected=" << inspected << ", drillDown=" << drillDown << ", saved="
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
    } else if (arguments.contains(QStringLiteral("--verify-management-conclusion"))) {
        if (!controller.createQuickIssue("核对事件结论", "") ||
            !controller.addTimelineEntry("conclusion", "时间线结论")) return 9;
        QTimer::singleShot(150, &app, [&app, window, &controller] {
            auto* filters = window->findChild<QObject*>("managementFilters");
            auto* box = window->findChild<QObject*>("managementConclusionFilter");
            const auto select = [box](int index) {
                return box && box->setProperty("currentIndex", index) &&
                    QMetaObject::invokeMethod(box, "activated", Q_ARG(int, index));
            };
            if (!filters || !select(2) || controller.issues().size() != 1) return app.exit(9);
            auto issue = controller.selectedIssue();
            issue["conclusion"] = "服务恢复\n  已验证";
            if (!controller.saveIssue(issue) || !controller.issues().isEmpty() ||
                !select(1) || controller.issues().size() != 1) return app.exit(9);
            QApplication::processEvents();
            const auto preview = [](auto&& self, QQuickItem* item) -> bool {
                if (item->objectName() == "managementConclusionPreview" && item->isVisible())
                    return item->property("text").toString() == "结论 · 服务恢复 已验证";
                for (auto* child : item->childItems())
                    if (self(self, child)) return true;
                return false;
            };
            if (!preview(preview, window->contentItem())) return app.exit(10);
            auto* exportButton = window->findChild<QObject*>("exportHtmlReportButton");
            if (!exportButton || !exportButton->property("enabled").toBool()) return app.exit(13);
            QTemporaryDir output;
            if (!output.isValid()) return app.exit(13);
            QFile report(output.filePath("events.html"));
            controller.exportHtml(QUrl::fromLocalFile(report.fileName()), true);
            if (!report.open(QIODevice::ReadOnly)) return app.exit(13);
            const auto page = report.readAll();
            if (!page.contains("核对事件结论") || !page.contains("服务恢复") ||
                page.contains("时间线结论") || page.contains("@REPORT_DATA@")) return app.exit(13);
            QVariant snapshot;
            if (!QMetaObject::invokeMethod(filters, "snapshot", Q_RETURN_ARG(QVariant, snapshot)) ||
                !QMetaObject::invokeMethod(filters, "clearAll") || box->property("currentIndex") != 0 ||
                !QMetaObject::invokeMethod(filters, "restore", Q_ARG(QVariant, snapshot)) ||
                box->property("currentIndex") != 1) return app.exit(11);
            issue = controller.selectedIssue();
            issue["conclusion"] = "";
            app.exit(controller.saveIssue(issue) && controller.issues().isEmpty() &&
                     select(2) && controller.issues().size() == 1 ? 0 : 12);
        });
    } else if (arguments.contains(QStringLiteral("--verify-detail-typing"))) {
        controller.createQuickIssue("Typing", "", "");
        for (int i = 0; i < 60; ++i)
            if (!controller.addTimelineEntry("progress", QString::number(i))) return 9;
        auto* details = window->findChild<QObject*>("eventDetailsDialog");
        if (!details || !QMetaObject::invokeMethod(details, "open")) return 9;
        QTimer::singleShot(150, &app, [&app, &controller, details] {
            auto* description = details->findChild<QQuickItem*>("event-form-description");
            auto* conclusion = details->findChild<QQuickItem*>("issueConclusionEditor");
            if (!description || !conclusion) return app.exit(9);
            const auto id = controller.selectedIssue().value("id").toString();
            const auto logs = QStringLiteral("处理日志 request=0123456789abcdef status=200\n").repeated(3000);
            const auto insert = [](QQuickItem* item, int at, const QString& text) {
                return QMetaObject::invokeMethod(item, "insert", Q_ARG(int, at), Q_ARG(QString, text));
            };
            description->forceActiveFocus();
            if (!insert(description, 0, logs)) return app.exit(9);
            QApplication::processEvents();
            conclusion->forceActiveFocus();
            QElapsedTimer timer;
            timer.start();
            for (int i = 0; i < 200; ++i)
                if (!insert(conclusion, i, "字")) return app.exit(9);
            QTextStream(stdout) << "200 edits with long description: " << timer.elapsed() << " ms\n";
            const auto draft = controller.detailsDraft(id);
            if (draft.value("original_problem") != logs || draft.value("conclusion") != QString(200, QChar(u'字')) ||
                !controller.selectedIssue().value("conclusion").toString().isEmpty() ||
                !controller.flushDrafts() || controller.detailsDraft(id) != draft ||
                !QMetaObject::invokeMethod(details, "close") || !QMetaObject::invokeMethod(details, "open") ||
                description->property("text") != logs || conclusion->property("text") != draft.value("conclusion"))
                return app.exit(9);
            description->forceActiveFocus();
            if (!insert(description, static_cast<int>(logs.size()), "补充") ||
                !QMetaObject::invokeMethod(details, "save") ||
                controller.selectedIssue().value("original_problem").toString() != logs + "补充" ||
                controller.selectedIssue().value("conclusion") != draft.value("conclusion") ||
                !controller.detailsDraft(id).isEmpty()) return app.exit(9);
            app.exit(0);
        });
    } else if (arguments.contains(QStringLiteral("--verify-explicit-metadata-save"))) {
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
                const auto editText = [details](const QString& name, const QString& text) {
                    auto* input = details->findChild<QQuickItem*>(name);
                    if (!input) return false;
                    input->forceActiveFocus();
                    return input->setProperty("text", text) && input->property("text") == text;
                };
                const auto longFieldsEdited = editText("event-form-title", longText) &&
                    editText("event-form-description", longText) &&
                    editText("issueConclusionEditor", longText);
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
                const auto editTitle = editText("event-form-title", QStringLiteral("  用户输入 保留  "));
                const auto backendUnchanged =
                    controller.selectedIssue().value(QStringLiteral("reporter")).toString() ==
                        QStringLiteral("旧提出人") &&
                    controller.selectedIssue().value(QStringLiteral("assignee")).toString() ==
                        QStringLiteral("旧处理人");
                controller.selectIssue(targetId);
                const auto draft = controller.detailsDraft(targetId);
                const auto draftPreserved =
                    draft.value(QStringLiteral("reporter")).toString() ==
                        QStringLiteral("张三 111") &&
                    draft.value(QStringLiteral("assignee")).toString() ==
                        QStringLiteral("李四 222") &&
                    draft.value(QStringLiteral("title")).toString() ==
                        QStringLiteral("  用户输入 保留  ");
                QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                QCoreApplication::sendEvent(window, &escape);
                QApplication::processEvents();
                auto* leave = details->findChild<QObject*>("leaveDetailsDialog");
                if (!leave || !leave->property("visible").toBool() ||
                    !QMetaObject::invokeMethod(leave, "close") ||
                    !QMetaObject::invokeMethod(details, "close") || !controller.flushDrafts()) return app.exit(9);
                {
                    AppController reopened;
                    if (reopened.detailsDraft(targetId).value("title") != "  用户输入 保留  " ||
                        !reopened.detailsDraft("other-event").isEmpty()) return app.exit(9);
                }
                if (!QMetaObject::invokeMethod(details, "open") || !details->property("restored").toBool() ||
                    details->property("draftIssue").toMap().value("assignee") != "李四 222") return app.exit(9);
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
                            controller.detailsDraft(saved.value("id").toString()).isEmpty() &&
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
    } else if (arguments.contains(QStringLiteral("--verify-lifecycle-calendar"))) {
        controller.createQuickIssue(QStringLiteral("生命周期验证事件"), QString{});
        const auto issueId = controller.selectedIssue()
                                 .value(QStringLiteral("id")).toString();
        auto edited = controller.selectedIssue();
        auto titleEdit = edited;
        titleEdit.insert(QStringLiteral("title"), QStringLiteral("修改标题"));
        if (!controller.saveIssue(titleEdit) ||
            controller.selectedIssue().value("createdAtMs") != edited.value("createdAtMs") ||
            controller.saveIssue(edited)) {
            QTextStream(stderr) << "Metadata precision or stale draft check failed\n";
            app.exit(1);
            return 1;
        }
        edited = controller.selectedIssue();
        edited.insert(QStringLiteral("title"), QStringLiteral("生命周期验证事件"));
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
        if (!controller.saveIssue(resolutionEdit) ||
            controller.selectedIssue().value("resolvedAtMs") != resolutionEdit.value("resolvedAtMs")) {
            QTextStream(stderr) << "Resolution precision check failed\n";
            return 1;
        }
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
                    correctedOccurred.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                    timeline.front().toMap().value("entryVersion").toLongLong());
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
    } else if (arguments.contains(QStringLiteral("--verify-two-pane-navigation"))) {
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
        controller.filterIssues({{"text", "快捷字段 \"快速记录中的事件描述\""}, {"exactFields", true},
                                 {"reporter", "王五"}, {"assignee", "赵六"}, {"dateField", "created"}, {"days", 1}});
        const auto peopleSearch = !controller.issues().isEmpty();
        controller.filterIssues({{"text", "支付域事件 INC-1"}, {"service", "支付服务"}, {"sort", "updated_desc"},
                                 {"tags", "线上,超时"}, {"group", movedParent}, {"version", "v2.3"},
                                 {"exactFields", true}, {"ticket", "INC-1"}});
        QTimer::singleShot(100, &app,
            [&app, window, &controller, peopleSearch, groupedSaved, targetSaved, peerSaved,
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
                if (!editorList || !peopleSearch || !groupedSaved || !targetSaved || !peerSaved ||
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
                auto* filters = window->findChild<QObject*>("managementFilters");
                const auto save = [&](const QString& name, bool replace) {
                    return QMetaObject::invokeMethod(filters, "saveView", Q_ARG(QVariant, QVariant(name)),
                        Q_ARG(QVariant, QVariant(true)), Q_ARG(QVariant, QVariant(replace)));
                };
                const bool savedViews = filters && filters->setProperty("view", "open") &&
                    save("first", false) && save("second", false) &&
                    filters->setProperty("view", "running") && save("first", true) &&
                    QMetaObject::invokeMethod(filters, "clearAll") &&
                    QMetaObject::invokeMethod(filters, "loadStartupView") &&
                    filters->property("view").toString() == "running" && controller.issues().isEmpty();
                if (filters) QMetaObject::invokeMethod(filters, "persist", Q_ARG(QVariant, QVariant(QVariantList{})));
                if (!savedViews) QTextStream(stderr) << "Default view was not restored after update\n";
                app.exit(savedViews ? 0 : 7);
            });
    } else {
        QTextStream(stderr) << "Unknown UI test scenario\n";
        return 1;
    }
    return app.exec();
}
}  // namespace

int main(int argc, char** argv) {
    QTemporaryDir workspace;
    if (!workspace.isValid() ||
        !qputenv("ISSUETRACE_WORKSPACE", workspace.path().toLocal8Bit())) {
        QTextStream(stderr) << "Cannot create isolated UI test workspace\n";
        return 1;
    }
    return runDesk(argc, argv, runScenario);
}
