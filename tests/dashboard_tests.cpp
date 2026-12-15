#include "time_dashboard.hpp"
#include "issuetrace/issue_store.hpp"
#include "local_materials.hpp"

#include <QDateTime>
#include <QTemporaryDir>
#include <cassert>

int main() {
    QTemporaryDir workspace;
    assert(workspace.isValid());
    issuetrace::IssueStore store(local_materials::nativePath(workspace.path()));
    const auto day = QDate(2024, 6, 15);
    const auto midnight = day.startOfDay().toMSecsSinceEpoch();
    const auto yesterday = day.addDays(-1).toString(Qt::ISODate);
    const auto today = day.toString(Qt::ISODate);
    const auto empty = buildTimeDashboard(store, "all", today, "issue", midnight);
    assert(empty["startDate"] == today && empty["items"].toList().isEmpty());

    issuetrace::IssueDraft draft;
    draft.title = "夜间排查";
    draft.tags = "网关,支付";
    const auto event = store.createIssue(draft);
    (void)store.createIssueTimeSession(event.id, midnight - 60000, midnight + 60001);
    const auto threshold = store.findIssue(event.id)->updatedAt + 7LL * 86400000;
    const auto before = buildTimeDashboard(store, yesterday, yesterday, "issue", threshold - 1);
    assert(before["totalMilliseconds"].toLongLong() == 60000 && before["staleNow"].toInt() == 0);
    const auto after = buildTimeDashboard(store, today, today, "tag", threshold);
    assert(after["staleNow"].toInt() == 1 && after["openNow"].toInt() == 1);
    const auto id = QString::fromStdString(event.id);
    assert(after["timeByIssue"].toMap()[id].toLongLong() == 60001);
    assert(after["staleNowIds"].toStringList() == QStringList{id});
    assert(before["staleNowIds"].toStringList().isEmpty());
    assert(after["createdIds"].toStringList().isEmpty());
    const auto tags = after["items"].toList();
    assert(tags.size() == 2);
    assert(tags[0].toMap()["milliseconds"].toLongLong() == 30001);
    assert(tags[1].toMap()["milliseconds"].toLongLong() == 30000);
    const auto both = buildTimeDashboard(store, "all", today, "group", threshold);
    assert(both["startDate"] == yesterday && both["trend"].toList().size() == 2);
    assert(both["totalMilliseconds"].toLongLong() == 120001);
    auto done = *store.findIssue(event.id);
    done.status = "completed";
    done.createdAt = midnight - 60000;
    done.resolvedAt = midnight;
    store.updateIssue(done);
    const auto resolved = buildTimeDashboard(store, today, today, "group", threshold);
    assert(resolved["closedIds"].toStringList() == QStringList{id});
    assert(resolved["createdIds"].toStringList().isEmpty());
    assert(resolved["openNowIds"].toStringList().isEmpty());
    const auto submitted = buildTimeDashboard(store, yesterday, yesterday, "issue", threshold);
    assert(submitted["createdIds"].toStringList() == QStringList{id});
    assert(submitted["closedIds"].toStringList().isEmpty());
}
