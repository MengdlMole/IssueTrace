// SPDX-License-Identifier: GPL-3.0-or-later
#include "event_store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <utility>

namespace issuetrace::relay {
namespace {

using Json = nlohmann::json;

Timestamp currentTime() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void execute(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
}

class Statement final {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        check(sqlite3_prepare_v2(db, sql, -1, &statement_, nullptr));
    }
    ~Statement() { sqlite3_finalize(statement_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind(int index, std::string_view value) {
        check(sqlite3_bind_text(statement_, index, value.data(),
                                static_cast<int>(value.size()), SQLITE_TRANSIENT));
    }
    void bind(int index, std::int64_t value) { check(sqlite3_bind_int64(statement_, index, value)); }
    void bindBlob(int index, std::string_view value) {
        check(sqlite3_bind_blob64(statement_, index, value.data(), value.size(), SQLITE_TRANSIENT));
    }
    bool next() {
        const auto result = sqlite3_step(statement_);
        if (result == SQLITE_ROW) return true;
        if (result == SQLITE_DONE) return false;
        throw std::runtime_error(sqlite3_errmsg(db_));
    }
    std::int64_t number(int index) const { return sqlite3_column_int64(statement_, index); }
    std::string text(int index) const {
        const auto* value = sqlite3_column_text(statement_, index);
        return value ? std::string(reinterpret_cast<const char*>(value),
                                   sqlite3_column_bytes(statement_, index)) : std::string{};
    }
    std::string blob(int index) const {
        const auto* value = sqlite3_column_blob(statement_, index);
        return value ? std::string(static_cast<const char*>(value), sqlite3_column_bytes(statement_, index))
                     : std::string{};
    }

private:
    void check(int result) const {
        if (result != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db_));
    }
    sqlite3* db_;
    sqlite3_stmt* statement_{};
};

class Transaction final {
public:
    Transaction(sqlite3* db, bool write) : db_(db) {
        execute(db_, write ? "BEGIN IMMEDIATE" : "BEGIN");
    }
    ~Transaction() {
        if (!committed_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void commit() {
        execute(db_, "COMMIT");
        committed_ = true;
    }

private:
    sqlite3* db_;
    bool committed_{};
};

std::string field(const Json& input, const char* name, std::size_t limit, bool required = true) {
    auto value = input.value(name, std::string{});
    if (value.size() > limit || value.find('\0') != std::string::npos ||
        (required && value.find_first_not_of(" \t\n\r") == std::string::npos)) {
        throw std::invalid_argument(std::string("Invalid ") + name);
    }
    return value;
}

std::int64_t integer(const Json& input, const char* name, std::int64_t low, std::int64_t high) {
    const auto& value = input.at(name);
    if (!value.is_number_integer() || (value.is_number_unsigned() && value.get<std::uint64_t>() >
        static_cast<std::uint64_t>(high))) {
        throw std::invalid_argument(std::string("Invalid ") + name);
    }
    const auto number = value.get<std::int64_t>();
    if (number < low || number > high) throw std::invalid_argument(std::string("Invalid ") + name);
    return number;
}

void enact(Workflow& workflow, const std::string& actor, Timestamp at, const Json& input) {
    const auto revision = static_cast<Revision>(integer(input, "revision", 0, INT64_MAX));
    const auto type = field(input, "type", 40);
    const auto checkpoint = [&] { return at + 60 * integer(input, "checkpointMinutes", 1, 43200); };
    if (type == "claim") workflow.claim(revision, actor, at, checkpoint());
    else if (type == "propose") workflow.propose(revision, actor, field(input, "recipient", 80),
        at, at + 60 * integer(input, "offerMinutes", 1, 43200));
    else if (type == "accept") workflow.accept(revision, actor, at, checkpoint());
    else if (type == "cancelOffer") workflow.cancelOffer(revision, actor, at);
    else if (type == "checkpoint") workflow.setCheckpoint(revision, actor, at, checkpoint());
    else if (type == "effort") workflow.setEffort(revision, actor, at,
        static_cast<int>(integer(input, "minutes", 0, 525600)));
    else if (type == "progress") {
        static_cast<void>(field(input, "text", 16384));
        workflow.recordProgress(revision, actor, at);
    } else if (type == "attachment") {
        static_cast<void>(integer(input, "attachmentId", 1, std::numeric_limits<std::int64_t>::max()));
        workflow.recordProgress(revision, actor, at);
    } else if (type == "classify") {
        workflow.classify(revision, field(input, "group", 80), at);
    } else if (type == "return") workflow.returnToQueue(revision, actor, field(input, "queue", 80), at);
    else if (type == "complete") workflow.complete(revision, actor, at, field(input, "text", 16384));
    else throw std::invalid_argument("Unknown action");
}

struct Event {
    std::int64_t id;
    std::string title;
    std::string description;
    std::string reporter;
    Json tags;
    Timestamp createdAt;
    Workflow workflow;
    Json history = Json::array();
    Timestamp lastActionAt{};
    std::string progress;
};

Json withNullableTime(std::optional<Timestamp> value) {
    return value ? Json(*value) : Json(nullptr);
}

Json attachmentMetadata(const Statement& row) {
    return {{"id", row.number(0)}, {"name", row.text(1)}, {"kind", row.text(2)}, {"actor", row.text(3)},
            {"uploadedAt", row.number(4)}, {"size", row.number(5)}};
}

Json present(const Event& event, Timestamp at, bool detail) {
    const auto& workflow = event.workflow;
    const auto status = workflow.status();
    constexpr Timestamp queueLimit = 24 * 60 * 60;
    const auto overdue = workflow.followups(at, queueLimit);
    const auto* offer = workflow.activeOffer(at);
    const bool owned = status == Status::inProgress;
    const auto stageStartedAt = owned ? workflow.stages().back().startedAt : workflow.queuedAt();
    const auto statusName = owned ? "inProgress" : (status == Status::queued ? "queued" : "completed");
    Json result{
        {"id", event.id}, {"title", event.title}, {"reporter", event.reporter},
        {"tags", event.tags}, {"group", workflow.queue()}, {"queue", workflow.queue()}, {"status", statusName},
        {"revision", workflow.revision()}, {"createdAt", event.createdAt},
        {"updatedAt", std::max(event.createdAt, event.lastActionAt)},
        {"completedAt", withNullableTime(workflow.completedAt())},
        {"owner", owned ? Json(workflow.stages().back().owner) : Json(nullptr)},
        {"dwellSeconds", status == Status::completed ? 0 : std::max<Timestamp>(0, at - stageStartedAt)},
        {"progress", event.progress}, {"conclusion", workflow.conclusion()},
        {"followup", {{"queue", overdue.queueOverdue}, {"checkpoint", overdue.checkpointOverdue},
                      {"offer", overdue.offerOverdue}}},
        {"offer", offer ? Json{{"sender", offer->sender}, {"recipient", offer->recipient},
                              {"dueAt", offer->dueAt}} : Json(nullptr)}
    };
    result["nextCheckpointAt"] = owned ? Json(workflow.stages().back().checkpointAt) : Json(nullptr);
    auto reminders = Json::array();
    const auto reminder = [&](const char* reason, Timestamp dueAt) {
        reminders.push_back({{"reason", reason}, {"dueAt", dueAt},
                             {"overdueSeconds", at - dueAt}, {"recipient", result.at("owner")}});
    };
    if (overdue.queueOverdue) reminder("unclaimed", workflow.queuedAt() + queueLimit);
    if (overdue.checkpointOverdue) reminder("checkpoint", workflow.stages().back().checkpointAt);
    if (overdue.offerOverdue) reminder("handoff", offer->dueAt);
    result["followupActions"] = std::move(reminders);
    std::int64_t totalEffort = 0;
    Json stages = Json::array();
    for (const auto& stage : workflow.stages()) {
        totalEffort += stage.effortMinutes;
        if (detail) stages.push_back({
            {"owner", stage.owner}, {"startedAt", stage.startedAt},
            {"checkpointAt", stage.checkpointAt}, {"endedAt", withNullableTime(stage.endedAt)},
            {"effortMinutes", stage.effortMinutes}
        });
    }
    result["effortMinutes"] = totalEffort;
    if (detail) {
        result["description"] = event.description;
        result["stages"] = std::move(stages);
        result["history"] = event.history;
    }
    return result;
}

}  // namespace

struct EventStore::Impl {
    explicit Impl(const std::filesystem::path& database) {
#ifdef _WIN32
        const auto result = sqlite3_open16(database.c_str(), &db);
#else
        const auto result = sqlite3_open_v2(database.c_str(), &db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
#endif
        if (result != SQLITE_OK) {
            const std::string error = db ? sqlite3_errmsg(db) : "Unable to open database";
            sqlite3_close(db);
            throw std::runtime_error(error);
        }
        try {
            sqlite3_busy_timeout(db, 5000);
            execute(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL;");
            Transaction transaction(db, true);
            int version;
            {
                Statement schema(db, "PRAGMA user_version");
                if (!schema.next()) throw std::runtime_error("Cannot read database schema");
                version = static_cast<int>(schema.number(0));
            }
            if (version > 3) throw std::runtime_error("Unsupported Relay database schema");
            if (version == 0) execute(db,
                "CREATE TABLE events(id INTEGER PRIMARY KEY,title TEXT NOT NULL,description TEXT NOT NULL,"
                "reporter TEXT NOT NULL,tags TEXT NOT NULL,created_at INTEGER NOT NULL,initial_queue TEXT NOT NULL);"
                "CREATE TABLE actions(event_id INTEGER NOT NULL REFERENCES events(id),"
                "revision INTEGER NOT NULL,actor TEXT NOT NULL,time INTEGER NOT NULL,payload TEXT NOT NULL,"
                "PRIMARY KEY(event_id,revision));");
            if (version < 2) execute(db,
                "CREATE TABLE team_settings(id INTEGER PRIMARY KEY CHECK(id=1), value TEXT NOT NULL);");
            if (version < 3) execute(db,
                "CREATE TABLE attachments(id INTEGER PRIMARY KEY,event_id INTEGER NOT NULL REFERENCES events(id),"
                "name TEXT NOT NULL,kind TEXT NOT NULL CHECK(kind IN ('attachment','log')),"
                "actor TEXT NOT NULL,time INTEGER NOT NULL,data BLOB NOT NULL);"
                "CREATE INDEX attachments_event ON attachments(event_id,id);"
                "PRAGMA user_version=3;");
            execute(db,
                "CREATE TABLE IF NOT EXISTS api_write_receipts("
                "actor TEXT NOT NULL,key TEXT NOT NULL,fingerprint TEXT NOT NULL,response TEXT NOT NULL,"
                "PRIMARY KEY(actor,key));");
            transaction.commit();
        } catch (...) {
            sqlite3_close(db);
            throw;
        }
    }
    ~Impl() { sqlite3_close(db); }

    Event load(std::int64_t id, bool includeHistory) {
        Statement row(db, "SELECT title,description,reporter,tags,created_at,initial_queue "
                          "FROM events WHERE id=?");
        row.bind(1, id);
        if (!row.next()) throw NotFound("Event not found");
        const auto created = row.number(4);
        Event event{id, row.text(0), row.text(1), row.text(2), Json::parse(row.text(3)),
                    created, Workflow(row.text(5), created), Json::array(), created, {}};
        Statement actions(db, "SELECT actor,time,payload FROM actions WHERE event_id=? ORDER BY revision");
        actions.bind(1, id);
        while (actions.next()) {
            const auto actor = actions.text(0);
            const auto at = actions.number(1);
            auto command = Json::parse(actions.text(2));
            enact(event.workflow, actor, at, command);
            if (command.at("type") == "progress") event.progress = command.at("text").get<std::string>();
            if (includeHistory) {
                command["actor"] = actor;
                command["at"] = at;
                event.history.push_back(std::move(command));
            }
            event.lastActionAt = at;
        }
        return event;
    }

    Json detail(std::int64_t id, Timestamp at) {
        auto result = present(load(id, true), at, true);
        auto files = Json::array();
        Statement rows(db, "SELECT id,name,kind,actor,time,length(data) FROM attachments WHERE event_id=? ORDER BY id");
        rows.bind(1, id);
        while (rows.next()) files.push_back(attachmentMetadata(rows));
        result["attachments"] = std::move(files);
        return result;
    }

    void appendAction(std::int64_t id, const std::string& actor, Timestamp at, Revision revision, const Json& action) {
        Statement insert(db, "INSERT INTO actions(event_id,revision,actor,time,payload) VALUES(?,?,?,?,?)");
        insert.bind(1, id);
        insert.bind(2, static_cast<std::int64_t>(revision));
        insert.bind(3, actor);
        insert.bind(4, at);
        insert.bind(5, action.dump());
        insert.next();
    }

    sqlite3* db{};
    std::mutex mutex;
};

EventStore::EventStore(const std::filesystem::path& database) : impl_(std::make_unique<Impl>(database)) {}
EventStore::~EventStore() = default;

Json EventStore::teamSettings() {
    std::scoped_lock guard(impl_->mutex);
    Statement query(impl_->db, "SELECT value FROM team_settings WHERE id=1");
    return query.next() ? Json::parse(query.text(0)) : Json(nullptr);
}

void EventStore::saveTeamSettings(const Json& settings, const Json* expected) {
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, true);
    if (expected) {
        Statement query(impl_->db, "SELECT value FROM team_settings WHERE id=1");
        const auto current = query.next() ? Json::parse(query.text(0)) : Json(nullptr);
        if (current != *expected) throw Conflict("Team settings changed during startup. Restart Relay.");
    }
    Statement update(impl_->db, "INSERT INTO team_settings(id,value) VALUES(1,?) "
                               "ON CONFLICT(id) DO UPDATE SET value=excluded.value");
    update.bind(1, settings.dump());
    update.next();
    transaction.commit();
}

Json EventStore::submit(const std::string& actor, const std::string& requestKey,
                       const std::string& fingerprint, const std::function<Json()>& prepare) {
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, true);
    if (!requestKey.empty()) {
        Statement receipt(impl_->db, "SELECT fingerprint,response FROM api_write_receipts WHERE actor=? AND key=?");
        receipt.bind(1, actor);
        receipt.bind(2, requestKey);
        if (receipt.next()) {
            if (receipt.text(0) != fingerprint)
                throw Conflict("Idempotency-Key was already used for a different request");
            return Json::parse(receipt.text(1));
        }
    }
    const auto input = prepare();
    const auto title = field(input, "title", 512);
    const auto description = field(input, "description", 16384, false);
    const auto queue = field(input, "queue", 80);
    const auto tags = input.value("tags", Json::array());
    if (!tags.is_array() || tags.size() > 20) throw std::invalid_argument("Invalid tags");
    for (const auto& tag : tags) static_cast<void>(field(Json{{"tag", tag}}, "tag", 80));
    Statement insert(impl_->db, "INSERT INTO events(title,description,reporter,tags,created_at,initial_queue)"
                                "VALUES(?,?,?,?,?,?)");
    const auto at = currentTime();
    insert.bind(1, title);
    insert.bind(2, description);
    insert.bind(3, actor);
    insert.bind(4, tags.dump());
    insert.bind(5, at);
    insert.bind(6, queue);
    insert.next();
    const auto id = sqlite3_last_insert_rowid(impl_->db);
    auto result = impl_->detail(id, at);
    if (!requestKey.empty()) {
        Statement receipt(impl_->db, "INSERT INTO api_write_receipts VALUES(?,?,?,?)");
        receipt.bind(1, actor);
        receipt.bind(2, requestKey);
        receipt.bind(3, fingerprint);
        receipt.bind(4, result.dump());
        receipt.next();
    }
    transaction.commit();
    return result;
}

Json EventStore::list(const EventListQuery& query, bool all) {
    const auto column = [](EventTime field) -> std::string {
        switch (field) {
        case EventTime::created: return "created_at";
        case EventTime::updated: return "updated_at";
        case EventTime::completed: return "completed_at";
        case EventTime::id: return "id";
        }
        throw std::logic_error("Unknown event time field");
    };
    auto key = column(query.sort);
    if (query.sort == EventTime::completed) {
        // Keep unfinished events after finished events in both sort directions.
        const auto missing = query.ascending ? std::numeric_limits<Timestamp>::max() : -1;
        key = "COALESCE(completed_at," + std::to_string(missing) + ")";
    }
    const auto direction = query.ascending ? " ASC" : " DESC";
    const auto range = column(query.range);
    std::string sql =
        "WITH candidates AS ("
        "SELECT e.id,e.created_at,MAX(e.created_at,COALESCE(a.time,e.created_at)) AS updated_at,"
        "(SELECT time FROM actions WHERE event_id=e.id AND json_extract(payload,'$.type')='complete' LIMIT 1) AS completed_at "
        "FROM events e LEFT JOIN actions a ON a.event_id=e.id AND a.revision=("
        "SELECT MAX(revision) FROM actions WHERE event_id=e.id) "
        "WHERE (?1='' OR instr(lower(e.title),lower(?1))>0) "
        "AND (?2='' OR EXISTS (SELECT 1 FROM json_each(e.tags) WHERE value=?2))) "
        "SELECT id," + key + " AS sort_key FROM candidates WHERE 1=1";
    if (query.from) sql += " AND " + range + ">=?3";
    if (query.until) sql += " AND " + range + "<?4";
    if (query.cursor) sql += " AND (" + key + ",id)" + (query.ascending ? ">" : "<") + "(?5,?6)";
    sql += " ORDER BY sort_key" + std::string(direction) + ",id" + direction;

    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, false);
    Statement rows(impl_->db, sql.c_str());
    rows.bind(1, query.title);
    rows.bind(2, query.tag);
    if (query.from) rows.bind(3, *query.from);
    if (query.until) rows.bind(4, *query.until);
    if (query.cursor) {
        rows.bind(5, query.cursor->first);
        rows.bind(6, query.cursor->second);
    }
    Json events = Json::array();
    Json next, nextCursor;
    const auto at = currentTime();
    std::int64_t lastId = 0;
    Timestamp lastKey = 0;
    while (rows.next()) {
        const auto id = rows.number(0);
        auto event = present(impl_->load(id, false), at, false);
        if (!query.status.empty() && event.at("status") != query.status) continue;
        if (!query.group.empty() && event.at("group") != query.group) continue;
        if (!query.owner.empty() && event.at("owner") != query.owner) continue;
        if (query.followup && std::ranges::none_of(event.at("followup"),
                [](const Json& value) { return value == true; })) continue;
        if (!all && events.size() == 100) {
            if (query.sort == EventTime::id && !query.ascending) next = lastId;
            nextCursor = std::to_string(lastKey) + ":" + std::to_string(lastId);
            break;
        }
        lastId = id;
        lastKey = rows.number(1);
        events.push_back(std::move(event));
    }
    return {{"events", std::move(events)}, {"nextBefore", std::move(next)}, {"nextCursor", std::move(nextCursor)}};
}

Json EventStore::show(std::int64_t id) {
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, false);
    return impl_->detail(id, currentTime());
}

Json EventStore::act(std::int64_t id, const std::string& actor, bool automation, const Json& input) {
    if (input.at("type") == "attachment" || input.at("type") == "classify")
        throw std::invalid_argument("Use the dedicated event endpoint");
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, true);
    auto event = impl_->load(id, false);
    if (automation && input.at("type") == "propose" &&
        event.workflow.status() == Status::queued && event.reporter != actor) {
        throw Forbidden("Automation may route only queue items it submitted");
    }
    const auto at = std::max(event.lastActionAt, currentTime());
    enact(event.workflow, actor, at, input);
    impl_->appendAction(id, actor, at, event.workflow.revision(), input);
    auto result = impl_->detail(id, at);
    transaction.commit();
    return result;
}

Json EventStore::attach(std::int64_t id, const std::string& actor, std::string_view kind,
                        std::string_view name, std::string_view contents) {
    if ((kind != "attachment" && kind != "log") || contents.empty() || contents.size() > maxAttachmentBytes ||
        name.empty() || name.size() > 180 || name == "." || name == ".." ||
        std::ranges::any_of(name, [](unsigned char ch) {
            return ch < 32 || ch == 127 || ch == '/' || ch == '\\';
        }))
        throw std::invalid_argument("Invalid file name, category, or size");
    // Validate UTF-8 before writing metadata into SQLite.
    static_cast<void>(Json(std::string(name)).dump());
    constexpr std::int64_t eventLimit = 60 * 1024 * 1024;
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, true);
    auto event = impl_->load(id, false);
    if (event.workflow.status() != Status::inProgress || event.workflow.stages().back().owner != actor)
        throw Forbidden("Only the current handler can upload materials");
    {
        Statement usage(impl_->db, "SELECT count(*),COALESCE(sum(length(data)),0) FROM attachments WHERE event_id=?");
        usage.bind(1, id);
        if (!usage.next()) throw std::runtime_error("Cannot read attachment usage");
        if (usage.number(0) >= 100 || usage.number(1) + static_cast<std::int64_t>(contents.size()) > eventLimit)
            throw std::invalid_argument("This event has reached its material limit (100 files or 60 MiB)");
    }
    const auto at = std::max(event.lastActionAt, currentTime());
    Statement insert(impl_->db, "INSERT INTO attachments(event_id,name,kind,actor,time,data) VALUES(?,?,?,?,?,?)");
    insert.bind(1, id);
    insert.bind(2, name);
    insert.bind(3, kind);
    insert.bind(4, actor);
    insert.bind(5, at);
    insert.bindBlob(6, contents);
    insert.next();
    const Json action{{"type", "attachment"}, {"revision", event.workflow.revision()},
                      {"attachmentId", sqlite3_last_insert_rowid(impl_->db)}, {"name", name}};
    enact(event.workflow, actor, at, action);
    impl_->appendAction(id, actor, at, event.workflow.revision(), action);
    auto result = impl_->detail(id, at);
    transaction.commit();
    return result;
}

AttachmentFile EventStore::attachment(std::int64_t eventId, std::int64_t attachmentId) {
    std::scoped_lock guard(impl_->mutex);
    Statement row(impl_->db, "SELECT id,name,kind,actor,time,length(data),data FROM attachments WHERE event_id=? AND id=?");
    row.bind(1, eventId);
    row.bind(2, attachmentId);
    if (!row.next()) throw NotFound("Material not found");
    return {attachmentMetadata(row), row.blob(6)};
}

EventMaterial EventStore::material(std::int64_t id, const std::string& actor) {
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, false);
    auto event = impl_->detail(id, currentTime());
    const auto& stages = event.at("stages");
    const bool finalHandler = event.at("status") == "completed" && !stages.empty() &&
        stages.back().at("owner") == actor;
    if (event.at("owner") != actor && !finalHandler)
        throw Forbidden("Only the current or final handler can export this event");
    std::vector<AttachmentFile> attachments;
    Statement rows(impl_->db, "SELECT id,name,kind,actor,time,length(data),data FROM attachments WHERE event_id=? ORDER BY id");
    rows.bind(1, id);
    while (rows.next()) attachments.push_back({attachmentMetadata(rows), rows.blob(6)});
    return {std::move(event), std::move(attachments)};
}

Json EventStore::classify(std::int64_t id, const std::string& actor, const Json& input, bool activeGroup) {
    const auto group = field(input, "group", 80);
    const auto& tags = input.at("tags");
    if (!tags.is_array() || tags.size() > 20) throw std::invalid_argument("Invalid tags");
    for (const auto& tag : tags) static_cast<void>(field(Json{{"tag", tag}}, "tag", 80));
    std::scoped_lock guard(impl_->mutex);
    Transaction transaction(impl_->db, true);
    auto event = impl_->load(id, false);
    if (!activeGroup && group != event.workflow.queue()) throw std::invalid_argument("Group is archived");
    const auto at = std::max(event.lastActionAt, currentTime());
    const Json action{{"type", "classify"}, {"revision", input.at("revision")},
                      {"previousGroup", event.workflow.queue()}, {"previousTags", event.tags},
                      {"group", group}, {"tags", tags}};
    enact(event.workflow, actor, at, action);
    Statement update(impl_->db, "UPDATE events SET tags=? WHERE id=?");
    update.bind(1, tags.dump());
    update.bind(2, id);
    update.next();
    impl_->appendAction(id, actor, at, event.workflow.revision(), action);
    auto result = impl_->detail(id, at);
    transaction.commit();
    return result;
}

bool EventStore::usesGroup(std::string_view id) {
    std::scoped_lock guard(impl_->mutex);
    Statement rows(impl_->db,
        "SELECT 1 FROM events e WHERE COALESCE((SELECT CASE json_extract(payload,'$.type') "
        "WHEN 'classify' THEN json_extract(payload,'$.group') ELSE json_extract(payload,'$.queue') END "
        "FROM actions WHERE event_id=e.id AND json_extract(payload,'$.type') IN ('classify','return') "
        "ORDER BY revision DESC LIMIT 1), e.initial_queue)=? LIMIT 1");
    rows.bind(1, id);
    return rows.next();
}
}  // namespace issuetrace::relay
