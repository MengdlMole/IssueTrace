#include "worklists.hpp"

#include <QTimeZone>
#include <cassert>

int main() {
    const QDateTime now(QDate(2026, 12, 14), QTime(12, 0), QTimeZone::utc());
    const auto at = now.toMSecsSinceEpoch();
    const auto midnight = now.date().startOfDay(now.timeZone()).toMSecsSinceEpoch();
    const auto tomorrow = midnight + 86400000;
    const auto event = [](QString id, QString status, qint64 timestamp, QVariant reminder = {},
                          bool running = false) {
        return QVariantMap{{"id", id}, {"status", status}, {"createdAtMs", timestamp},
                           {"updatedAtMs", timestamp}, {"remindAtMs", reminder}, {"timerRunning", running}};
    };
    const QVariantList events{
        event("pending", "pending", at - 1800000),
        event("new", "pending", at - 1799999),
        event("quiet", "investigating", at - 3600000),
        event("busy", "investigating", at - 3599999, {}, true),
        event("snoozed", "pending", midnight - 1, tomorrow),
        event("due", "waiting", midnight - 1, at),
        event("start", "waiting", midnight),
        event("waiting", "waiting", midnight - 1, at + 1),
        event("done", "completed", midnight, at - 1),
        event("running", "investigating", midnight - 1, tomorrow, true)
    };
    auto lists = buildWorklists(events, now);
    auto ids = [&](const char* name) {
        QStringList result;
        for (const auto& item : lists[name].toList()) result.append(item.toMap()["id"].toString());
        return result.join(",");
    };
    assert(ids("attention") == "due,pending,quiet");
    assert(ids("today") == "pending,new,quiet,busy,due,start,waiting");
    assert(ids("waiting") == "due,start,waiting");
    assert(ids("running") == "busy,running");
    lists = buildWorklists(events, now.addMSecs(1));
    assert(ids("attention") == "due,waiting,pending,new,quiet,busy");
    lists = buildWorklists(events, now.addDays(1));
    assert(ids("today") == "snoozed,running");
    assert(ids("attention").startsWith("snoozed,due,waiting,running,"));
    lists = buildWorklists({}, now);
    assert(ids("attention").isEmpty() && ids("running").isEmpty());
}
