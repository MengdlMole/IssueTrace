#include "team_tasks.hpp"
#include "local_materials.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDebug>
#include <QEventLoop>
#include <QTemporaryDir>
#include <sqlite3.h>
#include <cassert>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    assert(dir.isValid());
    issuetrace::IssueStore store(local_materials::nativePath(dir.path()));
    const QString instance(32, 'a');
    issuetrace::IssueDraft issue;
    issue.title = "任务";
    const auto linked = store.importRelay({instance.toStdString(), 7, 2}, issue, "进展", {});
    const auto id = QString::fromStdString(linked.issueId);
    const auto entry = store.listTimelineEntries(linked.issueId).front();
    const auto entryId = QString::fromStdString(entry.id);
    DraftBuffer drafts;
    const auto progress = DraftBuffer::returnKey(id, "progress");
    const auto handoff = DraftBuffer::returnKey(id, "propose");
    store.setWorkspaceValue(progress.toStdString(), "已有内容");
    store.setWorkspaceValue(DraftBuffer::returnKey(id, "complete").toStdString(), "　 ");
    drafts.queue(progress, "");
    drafts.queue(handoff, "私有草稿");
    drafts.queueForm("entry_edit." + entryId, {{"content", "修改正文"}});
    drafts.queueForm("details." + id, {{"title", "新标题"}});
    assert(drafts.entries(store)[entryId].toMap()["content"] == "修改正文");
    const QVariantList rows{QVariantMap{{"id", 7}, {"revision", 2}, {"nextCheckpointAt", 3000}},
                            QVariantMap{{"id", 8}, {"revision", 1}, {"nextCheckpointAt", 2000}}};
    const auto resolved = team_tasks::resolve(store, drafts, instance, rows, "mine");
    assert(resolved.first().toMap()["draft"] == "移交");
    assert(resolved.last().toMap()["localId"].toString().isEmpty());
    assert(team_tasks::resolve(store, drafts, QString(32, 'b'), rows, "mine")
               .first().toMap()["draft"].toString().isEmpty());
    const auto summary = team_tasks::summarize(resolved, 200);
    assert(summary["all"].toInt() == 2 && summary["draft"].toInt() == 1);
    assert(summary["urgent"].toInt() == 1 && summary["materials"].toInt() == 1);
    assert(summary["nextChange"].toLongLong() == 1200);
    assert(summary["items"].toList().first().toMap()["id"] == 8);
    assert(team_tasks::summarize(resolved, 1200)["urgent"].toInt() == 2);

    // Abort on the second write regardless of hash iteration order.
    sqlite3* db = nullptr;
    const auto path = (dir.path() + "/issuetrace.db").toUtf8();
    assert(sqlite3_open(path.constData(), &db) == SQLITE_OK);
    const auto sql = [&](const char* command) {
        assert(sqlite3_exec(db, command, nullptr, nullptr, nullptr) == SQLITE_OK);
    };
    // Isolate the timer retry from the transaction rollback test below.
    DraftBuffer retry;
    QEventLoop loop;
    QObject::connect(&retry.timer, &QTimer::timeout, &loop, [&] {
        retry.flush(&store, issuetrace::IssueStore::DraftWrite::Try);
        loop.quit();
    });
    retry.queueForm("details.retry", {{"title", "输入中"}});
    sql("BEGIN IMMEDIATE");
    QElapsedTimer elapsed;
    elapsed.start();
    retry.flush(&store, issuetrace::IssueStore::DraftWrite::Try);
    qInfo() << "Autosave with concurrent writer:" << elapsed.elapsed() << "ms";
    assert(elapsed.elapsed() < 1000 && retry.timer.isActive());
    assert(retry.read(store, "details.retry").contains("输入中"));
    assert(!store.workspaceValue("details.retry"));
    retry.queueForm("details.retry", {{"title", "最新输入"}});
    sql("ROLLBACK");
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    loop.exec();
    assert(!retry.timer.isActive());
    assert(store.workspaceValue("details.retry") == retry.read(store, "details.retry").toStdString());
    assert(retry.read(store, "details.retry").contains("最新输入"));

    sql("CREATE TABLE draft_probe(n INTEGER); INSERT INTO draft_probe VALUES(0);"
        "CREATE TRIGGER fail_draft BEFORE INSERT ON metadata BEGIN "
        "UPDATE draft_probe SET n=n+1;"
        "SELECT RAISE(ABORT,'retry') WHERE (SELECT n FROM draft_probe)=2; END");
    bool failed = false;
    try { drafts.flush(&store); } catch (const std::runtime_error&) { failed = true; }
    assert(failed && store.entryDrafts().empty());
    assert(!store.workspaceValue(handoff.toStdString()));
    assert(!store.workspaceValue("details." + linked.issueId));
    assert(store.workspaceValue(progress.toStdString()).value() == "已有内容");
    assert(drafts.read(store, handoff) == "私有草稿");
    sql("DROP TRIGGER fail_draft");
    sqlite3_close(db);
    drafts.flush(&store);
    assert(store.entryDrafts().contains(entry.id));
    assert(store.workspaceValue("details." + linked.issueId));
    assert(store.workspaceValue(progress.toStdString()).value().empty());
    assert(store.workspaceValue(handoff.toStdString()).value() == "私有草稿");
    store.softDeleteIssue(linked.issueId);
    const auto deleted = team_tasks::resolve(store, drafts, instance, resolved, "refresh").first().toMap();
    assert(deleted["deleted"].toBool() && deleted["draft"].toString().isEmpty());
}
