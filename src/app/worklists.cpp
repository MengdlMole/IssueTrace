#include "worklists.hpp"
#include <QTimeZone>

QVariantMap buildWorklists(const QVariantList& rows, const QDateTime& now) {
    const auto at = now.toMSecsSinceEpoch();
    const auto start = now.date().startOfDay(now.timeZone()).toMSecsSinceEpoch();
    const auto end = now.date().addDays(1).startOfDay(now.timeZone()).toMSecsSinceEpoch();
    const auto today = [=](qint64 t) { return start <= t && t < end; };
    QVariantList due, inactive, daily, waiting, running;
    for (const auto& row : rows) {
        const auto issue = row.toMap();
        if (issue.value("timerRunning").toBool()) running.append(row);
        const auto status = issue.value("status").toString();
        if (status == "completed") continue;
        const auto created = issue.value("createdAtMs").toLongLong();
        const auto reminder = issue.value("remindAtMs");
        if (status == "waiting") waiting.append(row);
        if (today(created) || (reminder.isValid() && today(reminder.toLongLong())))
            daily.append(row);
        // An explicit reminder overrides automatic inactivity thresholds.
        if (reminder.isValid()) {
            if (reminder.toLongLong() <= at) due.append(row);
        } else if ((status == "pending" && at - created >= 30LL * 60000) ||
                   (status == "investigating" && at - issue.value("updatedAtMs").toLongLong() >= 60LL * 60000)) {
            inactive.append(row);
        }
    }
    due.append(inactive);
    return {{"attention", due}, {"today", daily}, {"waiting", waiting}, {"running", running}};
}
