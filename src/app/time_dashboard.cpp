#include "time_dashboard.hpp"
#include "issuetrace/issue_store.hpp"

#include <QDateTime>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <limits>
#include <stdexcept>

QVariantMap buildTimeDashboard(const issuetrace::IssueStore& store, const QString& startDate,
                               const QString& endDate, const QString& dimension, qint64 now) {
    const bool allHistory = startDate == "all";
    const auto end = QDate::fromString(endDate.trimmed(), Qt::ISODate);
    auto start = allHistory ? end : QDate::fromString(startDate.trimmed(), Qt::ISODate);
    if (!start.isValid() || !end.isValid() || end < start) {
        throw std::runtime_error("请选择有效的开始和结束日期");
    }
    static const QSet<QString> dimensions{
        QStringLiteral("issue"), QStringLiteral("group"), QStringLiteral("tag"),
        QStringLiteral("service"), QStringLiteral("assignee")};
    if (!dimensions.contains(dimension)) {
        throw std::runtime_error("统计维度无效");
    }
    const auto rangeEnd = end.addDays(1).startOfDay();
    if (!start.startOfDay().isValid() || !rangeEnd.isValid()) {
        throw std::runtime_error("统计日期在本机时区中无效");
    }

    const auto allIssues = store.listIssues();
    const auto until = rangeEnd.toMSecsSinceEpoch();
    const auto sessions = store.listTimeSessions(
        allHistory ? std::numeric_limits<qint64>::min() : start.startOfDay().toMSecsSinceEpoch(),
        until);
    if (allHistory) {
        // A manually entered session may predate the event's creation.
        auto includeDate = [&start](qint64 timestamp) {
            const auto day = QDateTime::fromMSecsSinceEpoch(timestamp).date();
            if (day.isValid() && day < start) start = day;
        };
        for (const auto& issue : allIssues) {
            includeDate(issue.createdAt);
            if (issue.status == "completed" && issue.resolvedAt) includeDate(*issue.resolvedAt);
        }
        for (const auto& session : sessions) includeDate(session.startedAt);
    }
    const auto rangeStart = start.startOfDay();
    // Split the interval into at most 14 local calendar spans. A timer
    // crossing midnight contributes only the overlap with each span.
    const auto span = (start.daysTo(end) + 14) / 14;
    struct Bucket {
        QDate first, last;
        qint64 begin{}, finish{}, duration{};
        int created{}, closed{};
    };
    std::vector<Bucket> bins;
    for (auto day = start; day <= end; day = day.addDays(span)) {
        const auto last = std::min(day.addDays(span - 1), end);
        bins.push_back({day, last, day.startOfDay().toMSecsSinceEpoch(),
                        last.addDays(1).startOfDay().toMSecsSinceEpoch()});
    }
    QHash<QString, const issuetrace::StoredIssue*> issues;
    // Capture membership while counting so detail views use the same time boundaries.
    QStringList created, closed, openNow, staleNow;
    int cycleCount = 0;
    qint64 cycleTotal = 0;
    for (const auto& issue : allIssues) {
        const auto id = QString::fromStdString(issue.id);
        if (issue.status != "completed") {
            openNow.append(id);
            if (issue.updatedAt <= now - 7LL * 86400000) staleNow.append(id);
        }
        issues.insert(id, &issue);
        for (auto& bin : bins) {
            if (issue.createdAt >= bin.begin && issue.createdAt < bin.finish) {
                created.append(id);
                ++bin.created;
            }
            if (issue.status == "completed" && issue.resolvedAt &&
                *issue.resolvedAt >= bin.begin && *issue.resolvedAt < bin.finish) {
                closed.append(id);
                ++bin.closed;
                if (*issue.resolvedAt >= issue.createdAt) {
                    cycleTotal += *issue.resolvedAt - issue.createdAt;
                    ++cycleCount;
                }
            }
        }
    }
    QVariantMap timedIssues;
    QHash<QString, qint64> totals;
    QHash<QString, QString> labels;
    int sessionCount = 0;
    for (const auto& session : sessions) {
        const auto issueId = QString::fromStdString(session.issueId);
        const auto* issue = issues.value(issueId, nullptr);
        if (!issue) continue;
        const auto clippedStart = std::max<qint64>(
            session.startedAt, rangeStart.toMSecsSinceEpoch());
        const auto clippedEnd = std::min<qint64>(
            session.endedAt.value_or(now), rangeEnd.toMSecsSinceEpoch());
        const auto duration = std::max<qint64>(0, clippedEnd - clippedStart);
        if (duration == 0) continue;
        ++sessionCount;
        timedIssues[issueId] = timedIssues.value(issueId).toLongLong() + duration;
        for (auto& bin : bins) {
            bin.duration += std::max<qint64>(0, std::min(bin.finish, clippedEnd) -
                                               std::max(bin.begin, clippedStart));
        }

        if (dimension == QStringLiteral("issue")) {
            const auto key = QStringLiteral("issue:") + issueId;
            totals[key] += duration;
            labels[key] = QString::fromStdString(issue->title);
        } else if (dimension != "tag") {
            const auto& field = dimension == "group" ? issue->groupName :
                                dimension == "service" ? issue->service : issue->assignee;
            const QString fallback = dimension == "group" ? "默认分组" :
                                     dimension == "service" ? "未填写服务" : "未分配";
            const auto label = field.empty() ? fallback : QString::fromStdString(field);
            const auto key = dimension + ":" + label;
            totals[key] += duration;
            labels[key] = label;
        } else {
            auto tags = QString::fromStdString(issue->tags).split(',', Qt::SkipEmptyParts);
            for (auto& tag : tags) tag = tag.trimmed();
            tags.removeAll(QString{});
            if (tags.isEmpty()) tags.push_back(QStringLiteral("未设置标签"));
            const auto share = duration / tags.size();
            auto remainder = duration % tags.size();
            for (const auto& tag : tags) {
                const auto key = QStringLiteral("tag:") + tag;
                totals[key] += share + (remainder-- > 0 ? 1 : 0);
                labels[key] = tag;
            }
        }
    }

    QVariantList items;
    qint64 total = 0;
    for (auto it = totals.cbegin(); it != totals.cend(); ++it) total += it.value();
    QStringList keys = totals.keys();
    std::sort(keys.begin(), keys.end(), [&totals](const QString& left,
                                                  const QString& right) {
        if (totals.value(left) != totals.value(right)) {
            return totals.value(left) > totals.value(right);
        }
        return left < right;
    });
    for (const auto& key : keys) {
        const auto milliseconds = totals.value(key);
        items.push_back(QVariantMap{
            {QStringLiteral("key"), key},
            {QStringLiteral("label"), labels.value(key)},
            {QStringLiteral("milliseconds"), milliseconds},
            {QStringLiteral("ratio"), total > 0
                ? static_cast<double>(milliseconds) / static_cast<double>(total) : 0.0}});
    }
    QVariantList trend;
    for (const auto& bin : bins) {
        trend.append(QVariantMap{{"start", bin.first.toString(Qt::ISODate)},
                                 {"end", bin.last.toString(Qt::ISODate)},
                                 {"milliseconds", bin.duration}, {"created", bin.created},
                                 {"closed", bin.closed}});
    }
    return QVariantMap{
        {"created", created.size()}, {"closed", closed.size()}, {"timedIssues", timedIssues.size()},
        {"openNow", openNow.size()}, {"staleNow", staleNow.size()}, {"cycleCount", cycleCount},
        {"createdIds", created}, {"closedIds", closed}, {"openNowIds", openNow},
        {"staleNowIds", staleNow}, {"timeByIssue", timedIssues},
        {"averageCycle", cycleCount ? cycleTotal / cycleCount : 0},
        {"trend", trend},
        {QStringLiteral("ok"), true},
        {QStringLiteral("startDate"), start.toString(Qt::ISODate)},
        {QStringLiteral("endDate"), end.toString(Qt::ISODate)},
        {QStringLiteral("dimension"), dimension},
        {QStringLiteral("totalMilliseconds"), total},
        {QStringLiteral("sessionCount"), sessionCount},
        {QStringLiteral("items"), items}};
}
