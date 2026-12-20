#include "issuetrace/issue_store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace issuetrace {
namespace {

constexpr int kSchemaVersion = 10;
constexpr int kBusyTimeoutMs = 3000;
constexpr auto restoreRollbackPrefix = ".restore-rollback-";

std::string pathUtf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return std::string(value.begin(), value.end());
}

class WorkspaceLease final {
public:
    WorkspaceLease(const std::filesystem::path& root, bool exclusive) {
        const auto path = root / ".issuetrace-workspace.lock";
#ifdef _WIN32
        handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            throw std::system_error(GetLastError(), std::system_category(),
                                    "无法打开工作区锁");
        }
        OVERLAPPED lock{};
        const DWORD flags = LOCKFILE_FAIL_IMMEDIATELY |
                            (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0);
        if (LockFileEx(handle_, flags, 0, 1, 0, &lock)) return;
        const auto error = GetLastError();
        CloseHandle(handle_);
        if (error != ERROR_LOCK_VIOLATION && error != ERROR_IO_PENDING) {
            throw std::system_error(error, std::system_category(), "无法锁定工作区");
        }
#else
        fd_ = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd_ == -1) {
            throw std::system_error(errno, std::generic_category(), "无法打开工作区锁");
        }
        int result;
        do {
            result = flock(fd_, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB);
        } while (result == -1 && errno == EINTR);
        if (result == 0) return;
        const auto error = errno;
        close(fd_);
        if (error != EWOULDBLOCK && error != EAGAIN) {
            throw std::system_error(error, std::generic_category(), "无法锁定工作区");
        }
#endif
        throw std::runtime_error(exclusive
            ? "工作区仍在使用，请关闭其他 IssueTrace 窗口或等待 CLI 退出后重试"
            : "工作区正在恢复，请稍后重试");
    }
    ~WorkspaceLease() {
#ifdef _WIN32
        OVERLAPPED lock{};
        UnlockFileEx(handle_, 0, 1, 0, &lock);
        CloseHandle(handle_);
#else
        close(fd_);
#endif
    }
    WorkspaceLease(const WorkspaceLease&) = delete;
    WorkspaceLease& operator=(const WorkspaceLease&) = delete;

private:
#ifdef _WIN32
    HANDLE handle_{INVALID_HANDLE_VALUE};
#else
    int fd_{-1};
#endif
};

void requireNoInterruptedRestore(const std::filesystem::path& root) {
    const auto backups = root / "backups";
    if (!std::filesystem::exists(backups)) return;
    for (const auto& entry : std::filesystem::directory_iterator(backups)) {
        if (pathUtf8(entry.path().filename()).starts_with(restoreRollbackPrefix)) {
            throw std::runtime_error("工作区恢复未完成，恢复文件保存在 " +
                                     pathUtf8(entry.path()));
        }
    }
}

class Statement final {
public:
    Statement(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &statement_, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db));
        }
    }
    ~Statement() { sqlite3_finalize(statement_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    [[nodiscard]] sqlite3_stmt* get() const { return statement_; }

private:
    sqlite3_stmt* statement_{};
};

void execute(sqlite3* db, const char* sql) {
    char* error = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        const std::string message = error ? error : "SQLite operation failed";
        sqlite3_free(error);
        throw std::runtime_error(message);
    }
}

bool columnExists(sqlite3* db, const char* table, const char* column) {
    const std::string sql = "SELECT 1 FROM pragma_table_info(?) WHERE name=?";
    Statement statement(db, sql.c_str());
    sqlite3_bind_text(statement.get(), 1, table, -1, SQLITE_STATIC);
    sqlite3_bind_text(statement.get(), 2, column, -1, SQLITE_STATIC);
    return sqlite3_step(statement.get()) == SQLITE_ROW;
}

std::int64_t nowMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string createUuid() {
    std::array<unsigned char, 16> bytes{};
    std::random_device source;
    for (auto& byte : bytes) byte = static_cast<unsigned char>(source());
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0fU) | 0x40U);
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3fU) | 0x80U);
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) result.push_back('-');
        result.push_back(hex[bytes[i] >> 4U]);
        result.push_back(hex[bytes[i] & 0x0fU]);
    }
    return result;
}

std::string columnText(sqlite3_stmt* statement, const int column) {
    const auto* value = sqlite3_column_text(statement, column);
    return value ? reinterpret_cast<const char*>(value) : std::string{};
}

std::string safeExtension(const std::string& originalName) {
    const auto dot = originalName.find_last_of('.');
    if (dot == std::string::npos || dot + 1 == originalName.size()) return {};
    std::string extension;
    for (std::size_t i = dot + 1; i < originalName.size() && extension.size() < 12;
         ++i) {
        const auto value = static_cast<unsigned char>(originalName[i]);
        if ((value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
            (value >= '0' && value <= '9')) {
            extension.push_back(static_cast<char>(value));
        } else {
            return {};
        }
    }
    return extension.empty() ? std::string{} : "." + extension;
}

StoredIssue readIssue(sqlite3_stmt* statement) {
    StoredIssue issue;
    issue.id = columnText(statement, 0);
    issue.title = columnText(statement, 1);
    issue.originalProblem = columnText(statement, 2);
    issue.reporter = columnText(statement, 3);
    issue.assignee = columnText(statement, 4);
    issue.service = columnText(statement, 5);
    issue.version = columnText(statement, 6);
    issue.ticket = columnText(statement, 7);
    issue.status = columnText(statement, 8);
    issue.priority = columnText(statement, 9);
    issue.conclusion = columnText(statement, 10);
    if (sqlite3_column_type(statement, 11) != SQLITE_NULL) {
        issue.resolvedAt = sqlite3_column_int64(statement, 11);
    }
    issue.createdAt = sqlite3_column_int64(statement, 12);
    issue.updatedAt = sqlite3_column_int64(statement, 13);
    issue.statusChangedAt = sqlite3_column_int64(statement, 14);
    if (sqlite3_column_type(statement, 15) != SQLITE_NULL) {
        issue.remindAt = sqlite3_column_int64(statement, 15);
    }
    issue.groupName = columnText(statement, 16);
    issue.tags = columnText(statement, 17);
    issue.trackedMilliseconds = sqlite3_column_int64(statement, 18);
    if (sqlite3_column_type(statement, 19) != SQLITE_NULL) {
        issue.timerStartedAt = sqlite3_column_int64(statement, 19);
    }
    if (sqlite3_column_type(statement, 20) != SQLITE_NULL) {
        issue.deletedAt = sqlite3_column_int64(statement, 20);
    }
    return issue;
}

Attachment readAttachment(sqlite3_stmt* row, int offset = 0) {
    Attachment file;
    file.id = columnText(row, offset);
    file.timelineEntryId = columnText(row, offset + 1);
    file.relativePath = columnText(row, offset + 2);
    file.originalName = columnText(row, offset + 3);
    file.mimeType = columnText(row, offset + 4);
    file.byteSize = sqlite3_column_int64(row, offset + 5);
    file.sha256 = columnText(row, offset + 6);
    file.createdAt = sqlite3_column_int64(row, offset + 7);
    return file;
}

TimelineEntry readTimelineEntry(sqlite3_stmt* statement) {
    TimelineEntry entry;
    entry.id = columnText(statement, 0);
    entry.issueId = columnText(statement, 1);
    entry.type = columnText(statement, 2);
    entry.contentMarkdown = columnText(statement, 3);
    entry.occurredAt = sqlite3_column_int64(statement, 4);
    entry.createdAt = sqlite3_column_int64(statement, 5);
    entry.updatedAt = sqlite3_column_int64(statement, 6);
    if (sqlite3_column_type(statement, 7) != SQLITE_NULL) {
        entry.deletedAt = sqlite3_column_int64(statement, 7);
    }
    return entry;
}

IssueTimeSession readTimeSession(sqlite3_stmt* statement) {
    IssueTimeSession session;
    session.id = columnText(statement, 0);
    session.issueId = columnText(statement, 1);
    session.startedAt = sqlite3_column_int64(statement, 2);
    if (sqlite3_column_type(statement, 3) != SQLITE_NULL) {
        session.endedAt = sqlite3_column_int64(statement, 3);
    }
    session.createdAt = sqlite3_column_int64(statement, 4);
    session.updatedAt = sqlite3_column_int64(statement, 5);
    return session;
}

constexpr const char* issueColumns =
    "id,title,original_problem,reporter,assignee,service,version,ticket,status,"
    "priority,conclusion,resolved_at,created_at,updated_at,"
    "status_changed_at,remind_at,group_name,tags,tracked_milliseconds,timer_started_at,"
    "deleted_at";

void bindText(sqlite3_stmt* statement, const int index,
              const std::string& value) {
    if (sqlite3_bind_text(statement, index, value.c_str(),
                          static_cast<int>(value.size()), SQLITE_TRANSIENT) !=
        SQLITE_OK) {
        throw std::runtime_error("Cannot bind SQLite text value");
    }
}

void ensureClosedTimeRange(const std::int64_t startedAt,
                           const std::int64_t endedAt,
                           const bool allowZero) {
    if (startedAt <= 0 || endedAt < startedAt || (!allowZero && endedAt == startedAt)) {
        throw std::invalid_argument("计时段的暂停时间必须晚于开始时间");
    }
    if (endedAt > nowMilliseconds()) {
        throw std::invalid_argument("计时段不能晚于当前时间");
    }
}

void ensureTimeRangeDoesNotOverlap(sqlite3* db, const std::string& issueId,
                                   const std::string& excludedSessionId,
                                   const std::int64_t startedAt,
                                   const std::int64_t endedAt) {
    Statement overlap(db,
        "SELECT 1 FROM issue_time_sessions WHERE issue_id=? AND id<>? "
        "AND started_at<? AND COALESCE(ended_at,?)>? LIMIT 1");
    bindText(overlap.get(), 1, issueId);
    bindText(overlap.get(), 2, excludedSessionId);
    sqlite3_bind_int64(overlap.get(), 3, endedAt);
    sqlite3_bind_int64(overlap.get(), 4, nowMilliseconds());
    sqlite3_bind_int64(overlap.get(), 5, startedAt);
    if (sqlite3_step(overlap.get()) == SQLITE_ROW) {
        throw std::invalid_argument("计时段不能与同一事件的其他计时段重叠");
    }
}

void refreshTrackedMilliseconds(sqlite3* db, const std::string& issueId) {
    Statement update(db,
        "UPDATE issues SET tracked_milliseconds=(SELECT COALESCE("
        "SUM(ended_at-started_at),0) FROM issue_time_sessions "
        "WHERE issue_id=? AND ended_at IS NOT NULL) "
        "WHERE id=? AND deleted_at IS NULL AND timer_started_at IS NULL");
    bindText(update.get(), 1, issueId);
    bindText(update.get(), 2, issueId);
    if (sqlite3_step(update.get()) != SQLITE_DONE || sqlite3_changes(db) != 1) {
        throw std::runtime_error("事件不存在或计时仍在运行");
    }
}

// Caller owns the write transaction so a failed completion also restores the timer.
void closeTimer(sqlite3* db, const std::string& id, std::int64_t now) {
    Statement open(db,
        "SELECT id,started_at FROM issue_time_sessions "
        "WHERE issue_id=? AND ended_at IS NULL");
    bindText(open.get(), 1, id);
    if (sqlite3_step(open.get()) != SQLITE_ROW) {
        throw std::runtime_error("事件当前没有运行中的计时");
    }
    const auto sessionId = columnText(open.get(), 0);
    const auto startedAt = sqlite3_column_int64(open.get(), 1);
    Statement close(db,
        "UPDATE issue_time_sessions SET ended_at=?,updated_at=? WHERE id=?");
    sqlite3_bind_int64(close.get(), 1, now);
    sqlite3_bind_int64(close.get(), 2, now);
    bindText(close.get(), 3, sessionId);
    if (sqlite3_step(close.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
    Statement update(db,
        "UPDATE issues SET tracked_milliseconds=tracked_milliseconds+MAX(0,?-timer_started_at),"
        "timer_started_at=NULL WHERE id=? AND deleted_at IS NULL AND timer_started_at IS NOT NULL");
    sqlite3_bind_int64(update.get(), 1, now);
    bindText(update.get(), 2, id);
    if (sqlite3_step(update.get()) != SQLITE_DONE || sqlite3_changes(db) != 1) {
        throw std::runtime_error("暂停计时失败");
    }
    if (now < startedAt) throw std::runtime_error("计时开始时间无效");
}

void refreshSearchDocument(sqlite3* db, const std::string& issueId) {
    Statement remove(db, "DELETE FROM issue_search WHERE issue_id=?");
    bindText(remove.get(), 1, issueId);
    if (sqlite3_step(remove.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
    Statement insert(db,
        "INSERT INTO issue_search(issue_id,content) "
        "SELECT i.id,i.title||' '||i.original_problem||' '||i.reporter||' '||"
        "i.assignee||' '||i.service||' '||i.version||' '||i.ticket||' '||"
        "i.group_name||' '||i.tags||' '||"
        "i.conclusion||' '||COALESCE((SELECT group_concat(t.content_markdown,' ') "
        "FROM timeline_entries t WHERE t.issue_id=i.id AND t.deleted_at IS NULL),'')||"
        "' '||COALESCE((SELECT group_concat(a.original_name,' ') FROM attachments a "
        "JOIN timeline_entries t ON t.id=a.timeline_entry_id WHERE t.issue_id=i.id "
        "AND t.deleted_at IS NULL AND a.deleted_at IS NULL),'') "
        "||' '||COALESCE((SELECT s.content_markdown FROM summary_drafts s "
        "WHERE s.issue_id=i.id),'') "
        "FROM issues i WHERE i.id=? AND i.deleted_at IS NULL");
    bindText(insert.get(), 1, issueId);
    if (sqlite3_step(insert.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
}

std::string quoteFtsQuery(const std::string& text) {
    std::string result{"\""};
    for (const char value : text) {
        if (value == '"') result += "\"\"";
        else result.push_back(value);
    }
    result.push_back('"');
    return result;
}

std::size_t utf8CharacterCount(const std::string& text) {
    std::size_t result = 0;
    for (const unsigned char value : text) {
        if ((value & 0xc0U) != 0x80U) ++result;
    }
    return result;
}

std::string issueIdForTimelineEntry(sqlite3* db, const std::string& entryId) {
    Statement statement(db, "SELECT issue_id FROM timeline_entries WHERE id=?");
    bindText(statement.get(), 1, entryId);
    if (sqlite3_step(statement.get()) != SQLITE_ROW) {
        throw std::runtime_error("Timeline entry does not exist");
    }
    return columnText(statement.get(), 0);
}

sqlite3* openDatabase(const std::filesystem::path& path, const int flags) {
    sqlite3* database = nullptr;
#ifdef _WIN32
    const auto native = path.wstring();
    const auto result = sqlite3_open16(native.c_str(), &database);
    if (result == SQLITE_OK && flags == SQLITE_OPEN_READONLY) {
        sqlite3_exec(database, "PRAGMA query_only=ON", nullptr, nullptr, nullptr);
    }
#else
    const auto result = sqlite3_open_v2(path.string().c_str(), &database, flags, nullptr);
#endif
    if (result != SQLITE_OK) {
        const std::string message = database ? sqlite3_errmsg(database)
                                             : "Cannot open SQLite database";
        if (database) sqlite3_close(database);
        throw std::runtime_error(message + ": " + path.generic_string());
    }
    return database;
}

std::int64_t scalarCount(sqlite3* database, const char* sql) {
    Statement statement(database, sql);
    if (sqlite3_step(statement.get()) != SQLITE_ROW) {
        throw std::runtime_error(sqlite3_errmsg(database));
    }
    return sqlite3_column_int64(statement.get(), 0);
}

bool tableExists(sqlite3* database, const char* name) {
    Statement statement(database,
        "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?");
    bindText(statement.get(), 1, name);
    return sqlite3_step(statement.get()) == SQLITE_ROW;
}

std::optional<int> existingSchemaVersion(sqlite3* database) {
    if (!tableExists(database, "metadata")) return std::nullopt;
    Statement statement(database,
        "SELECT value FROM metadata WHERE key='schema_version'");
    if (sqlite3_step(statement.get()) != SQLITE_ROW) return 0;
    const auto value = columnText(statement.get(), 0);
    std::size_t consumed = 0;
    try {
        const auto version = std::stoi(value, &consumed);
        if (consumed != value.size() || version < 0) return 0;
        return version;
    } catch (...) {
        return 0;
    }
}

bool safeAttachmentPath(const std::filesystem::path& relative) {
    if (relative.empty() || relative.is_absolute()) return false;
    const auto normalized = relative.lexically_normal();
    if (normalized.empty() || *normalized.begin() != "attachments") return false;
    for (const auto& part : normalized) {
        if (part == "..") return false;
    }
    return true;
}

bool safeStorageId(const std::string& value) {
    if (value.empty()) return false;
    for (const unsigned char character : value) {
        if (!((character >= 'a' && character <= 'z') ||
              (character >= 'A' && character <= 'Z') ||
              (character >= '0' && character <= '9') || character == '-')) {
            return false;
        }
    }
    return true;
}

bool pathIsWithin(const std::filesystem::path& candidate,
                  const std::filesystem::path& parent) {
    const auto normalizedCandidate = std::filesystem::absolute(candidate).lexically_normal();
    const auto normalizedParent = std::filesystem::absolute(parent).lexically_normal();
    auto candidatePart = normalizedCandidate.begin();
    for (auto parentPart = normalizedParent.begin(); parentPart != normalizedParent.end();
         ++parentPart, ++candidatePart) {
        if (candidatePart == normalizedCandidate.end() || *candidatePart != *parentPart) {
            return false;
        }
    }
    return true;
}

// File deletion cannot roll back with SQLite. Commit the cleanup intent with
// the rows, then delete only unreferenced, application-managed files.
bool managedAttachment(const std::filesystem::path& root, const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    return path.parent_path().parent_path() == "attachments" &&
           safeStorageId(path.parent_path().filename().string()) &&
           safeStorageId(path.stem().string()) && !fs::is_symlink(root / "attachments") &&
           !fs::is_symlink(root / path.parent_path()) && !fs::is_symlink(root / path) &&
           (!fs::exists(root / path) || fs::is_regular_file(root / path));
}

void queuePurge(sqlite3* db, const std::filesystem::path& root, const char* query,
                const std::string& id) {
    Statement paths(db, query);
    bindText(paths.get(), 1, id);
    int rc;
    while ((rc = sqlite3_step(paths.get())) == SQLITE_ROW) {
        const auto path = columnText(paths.get(), 0);
        if (!managedAttachment(root, path))
            throw std::runtime_error("附件路径异常，已停止永久删除");
        Statement insert(db, "INSERT OR IGNORE INTO pending_attachment_deletes VALUES(?)");
        bindText(insert.get(), 1, path);
        if (sqlite3_step(insert.get()) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
    }
    if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
}

bool finishPurges(sqlite3* db, const std::filesystem::path& root) noexcept try {
    namespace fs = std::filesystem;
    std::vector<std::string> pending;
    {
        Statement rows(db, "SELECT relative_path FROM pending_attachment_deletes");
        int rc;
        while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW) pending.push_back(columnText(rows.get(), 0));
        if (rc != SQLITE_DONE) return false;
    }
    if (pending.empty()) return true;
    bool clean = true;
    execute(db, "BEGIN IMMEDIATE");
    try {
        for (const auto& name : pending) {
            Statement check(db, "SELECT 1 FROM pending_attachment_deletes WHERE relative_path=?1 "
                                "AND NOT EXISTS (SELECT 1 FROM attachments WHERE relative_path=?1)");
            bindText(check.get(), 1, name);
            if (sqlite3_step(check.get()) != SQLITE_ROW) { clean = false; continue; }
            try {
                if (!managedAttachment(root, name)) { clean = false; continue; }
                fs::remove(root / name); // Missing is also success after an interrupted cleanup.
                std::error_code ignored;
                fs::remove((root / name).parent_path(), ignored);
            } catch (const fs::filesystem_error&) {
                clean = false;
                continue; // e.g. open file on Windows. Retry at next workspace open.
            }
            Statement done(db, "DELETE FROM pending_attachment_deletes WHERE relative_path=?");
            bindText(done.get(), 1, name);
            if (sqlite3_step(done.get()) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        }
        execute(db, "COMMIT");
    } catch (...) {
        sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
    return clean;
} catch (const std::exception&) {
    return false;
}

Attachment insertAttachment(sqlite3* db, const std::filesystem::path& root,
    const std::string& issueId, const std::string& entryId, const AttachmentInput& input,
    const std::int64_t now, std::vector<std::filesystem::path>& written) {
    if (!safeStorageId(issueId) || input.name.empty() || input.bytes.empty()) {
        throw std::invalid_argument("附件名称、内容或归属无效");
    }
    const auto id = createUuid();
    const auto relative = std::filesystem::path("attachments") / issueId /
        (id + safeExtension(input.name));
    const auto destination = root / relative;
    const auto temporary = root / "attachments" / ".tmp" / (id + ".tmp");
    for (const auto& directory : {root / "attachments", destination.parent_path(),
                                  temporary.parent_path()}) {
        if (std::filesystem::is_symlink(directory)) {
            throw std::runtime_error("附件目录不能使用符号链接");
        }
    }
    std::filesystem::create_directories(destination.parent_path());
    std::filesystem::create_directories(temporary.parent_path());
    const auto canonicalRoot = std::filesystem::canonical(root);
    for (const auto& directory : {destination.parent_path(), temporary.parent_path()}) {
        if (!pathIsWithin(std::filesystem::canonical(directory), canonicalRoot)) {
            throw std::runtime_error("附件目录超出工作区");
        }
    }
    written.push_back(temporary);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(input.bytes.data()),
                     static_cast<std::streamsize>(input.bytes.size()));
        output.close();
        if (!output) throw std::runtime_error("附件写入失败");
    }
    written.push_back(destination);
    std::filesystem::rename(temporary, destination);
    Attachment attachment{id, entryId, relative.generic_string(), input.name,
                          input.mimeType, static_cast<std::int64_t>(input.bytes.size()),
                          input.sha256, now};
    Statement insert(db,
        "INSERT INTO attachments(id,timeline_entry_id,relative_path,original_name,"
        "mime_type,byte_size,sha256,created_at) VALUES(?,?,?,?,?,?,?,?)");
    bindText(insert.get(), 1, attachment.id);
    bindText(insert.get(), 2, attachment.timelineEntryId);
    bindText(insert.get(), 3, attachment.relativePath);
    bindText(insert.get(), 4, attachment.originalName);
    bindText(insert.get(), 5, attachment.mimeType);
    sqlite3_bind_int64(insert.get(), 6, attachment.byteSize);
    bindText(insert.get(), 7, attachment.sha256);
    sqlite3_bind_int64(insert.get(), 8, now);
    if (sqlite3_step(insert.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db));
    }
    return attachment;
}

void insertTimelineRow(sqlite3* db, const TimelineEntry& entry) {
    Statement insert(db,
        "INSERT INTO timeline_entries(id,issue_id,type,content_markdown,"
        "occurred_at,created_at,updated_at) VALUES(?,?,?,?,?,?,?)");
    bindText(insert.get(), 1, entry.id);
    bindText(insert.get(), 2, entry.issueId);
    bindText(insert.get(), 3, entry.type);
    bindText(insert.get(), 4, entry.contentMarkdown);
    sqlite3_bind_int64(insert.get(), 5, entry.occurredAt);
    sqlite3_bind_int64(insert.get(), 6, entry.createdAt);
    sqlite3_bind_int64(insert.get(), 7, entry.updatedAt);
    if (sqlite3_step(insert.get()) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
}

void removeUncommittedFiles(const std::vector<std::filesystem::path>& written) noexcept {
    for (const auto& path : written) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
}

WorkspaceVerification verifyWorkspaceFiles(const std::filesystem::path& root) {
    WorkspaceVerification result;
    const auto databasePath = root / "issuetrace.db";
    if (!std::filesystem::is_regular_file(databasePath)) {
        result.errors.push_back("缺少 issuetrace.db");
        return result;
    }
    sqlite3* database = nullptr;
    try {
        // The source database uses WAL mode. A standalone backup may need to
        // create transient -shm/-wal files while SQLite opens it, so validate
        // with read/write access but without SQLITE_OPEN_CREATE.
        database = openDatabase(databasePath, SQLITE_OPEN_READWRITE);
        // Finalize every prepared statement before closing the database. On
        // Windows an outstanding statement keeps the database file locked;
        // createBackup() then cannot rename its verified temporary directory.
        {
            Statement integrity(database, "PRAGMA integrity_check");
            if (sqlite3_step(integrity.get()) != SQLITE_ROW ||
                columnText(integrity.get(), 0) != "ok") {
                result.errors.push_back("SQLite 完整性检查失败");
            }
            const auto version = existingSchemaVersion(database);
            if (!version || *version != kSchemaVersion) {
                result.errors.push_back("不支持的工作区数据库版本");
            }
            result.issueCount = scalarCount(
                database, "SELECT count(*) FROM issues WHERE deleted_at IS NULL");
            result.timelineCount = scalarCount(
                database, "SELECT count(*) FROM timeline_entries WHERE deleted_at IS NULL");
            result.attachmentCount = scalarCount(
                database, "SELECT count(*) FROM attachments WHERE deleted_at IS NULL");
            if (scalarCount(database,
                    "SELECT count(*) FROM issues i WHERE i.tracked_milliseconds!=("
                    "SELECT COALESCE(SUM(s.ended_at-s.started_at),0) "
                    "FROM issue_time_sessions s WHERE s.issue_id=i.id "
                    "AND s.ended_at IS NOT NULL)") != 0) {
                result.errors.push_back("累计处理时间与计时明细不一致");
            }
            if (scalarCount(database,
                    "SELECT count(*) FROM issues i WHERE "
                    "(i.timer_started_at IS NULL AND EXISTS(SELECT 1 FROM "
                    "issue_time_sessions s WHERE s.issue_id=i.id AND s.ended_at IS NULL)) "
                    "OR (i.timer_started_at IS NOT NULL AND NOT EXISTS(SELECT 1 FROM "
                    "issue_time_sessions s WHERE s.issue_id=i.id AND s.ended_at IS NULL "
                    "AND s.started_at=i.timer_started_at))") != 0) {
                result.errors.push_back("运行中计时状态与计时明细不一致");
            }

            Statement attachments(database,
                "SELECT relative_path,byte_size FROM attachments WHERE deleted_at IS NULL");
            int step = SQLITE_ROW;
            while ((step = sqlite3_step(attachments.get())) == SQLITE_ROW) {
                const auto relative = std::filesystem::path(columnText(attachments.get(), 0));
                if (!safeAttachmentPath(relative)) {
                    result.errors.push_back("附件路径不安全：" + relative.generic_string());
                    continue;
                }
                const auto file = root / relative;
                std::error_code error;
                const auto size = std::filesystem::file_size(file, error);
                if (error) {
                    result.errors.push_back("附件缺失：" + relative.generic_string());
                } else if (size != static_cast<std::uintmax_t>(
                                       sqlite3_column_int64(attachments.get(), 1))) {
                    result.errors.push_back("附件大小不匹配：" + relative.generic_string());
                }
            }
            if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(database));
        }
        const auto closeResult = sqlite3_close(database);
        if (closeResult != SQLITE_OK) {
            sqlite3_close_v2(database);
            database = nullptr;
            throw std::runtime_error("SQLite 验证连接无法关闭");
        }
        database = nullptr;
    } catch (const std::exception& error) {
        if (database) sqlite3_close_v2(database);
        result.errors.push_back(std::string("无法验证数据库：") + error.what());
    }
    if (!std::filesystem::is_regular_file(root / "workspace.json")) {
        result.errors.push_back("缺少 workspace.json");
    }
    result.ok = result.errors.empty();
    return result;
}

void copyTree(const std::filesystem::path& source,
              const std::filesystem::path& destination) {
    std::filesystem::create_directories(destination);
    if (!std::filesystem::exists(source)) return;
    for (auto iterator = std::filesystem::recursive_directory_iterator(source);
         iterator != std::filesystem::recursive_directory_iterator(); ++iterator) {
        const auto& item = *iterator;
        if (item.is_symlink()) throw std::runtime_error("工作区附件不能包含符号链接");
        const auto relative = std::filesystem::relative(item.path(), source);
        if (!relative.empty() && *relative.begin() == ".tmp") {
            if (item.is_directory()) iterator.disable_recursion_pending();
            continue;
        }
        const auto target = destination / relative;
        if (item.is_directory()) std::filesystem::create_directories(target);
        else if (item.is_regular_file()) {
            std::filesystem::create_directories(target.parent_path());
            std::filesystem::copy_file(item.path(), target,
                                       std::filesystem::copy_options::overwrite_existing);
        }
    }
}

std::string backupTimestamp() {
    const auto time = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &time);
#else
    localtime_r(&time, &local);
#endif
    std::ostringstream result;
    result << std::put_time(&local, "%Y%m%d-%H%M%S");
    return result.str();
}

void backupDatabase(sqlite3* source, const std::filesystem::path& destination) {
    sqlite3* target = openDatabase(destination,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    auto* backup = sqlite3_backup_init(target, "main", source, "main");
    if (!backup) {
        const std::string message = sqlite3_errmsg(target);
        sqlite3_close(target);
        throw std::runtime_error(message);
    }
    const auto step = sqlite3_backup_step(backup, -1);
    const auto finish = sqlite3_backup_finish(backup);
    const std::string message = sqlite3_errmsg(target);
    sqlite3_close(target);
    if (step != SQLITE_DONE || finish != SQLITE_OK) {
        throw std::runtime_error("SQLite 备份失败：" + message);
    }
}

}  // namespace

class IssueStore::Impl final {
public:
    explicit Impl(std::filesystem::path root, bool alreadyLocked = false)
        : root_(std::move(root)) {
        if (root_.empty()) throw std::invalid_argument("Workspace path is empty");
        std::filesystem::create_directories(root_);
        if (!alreadyLocked) lease_.emplace(root_, false);
        requireNoInterruptedRestore(root_);
        std::filesystem::create_directories(root_ / "attachments");
        std::filesystem::create_directories(root_ / "backups");
        std::filesystem::create_directories(root_ / "exports");
        const auto databasePath = root_ / "issuetrace.db";
#ifdef _WIN32
        const auto nativeDatabasePath = databasePath.wstring();
        const auto openResult = sqlite3_open16(nativeDatabasePath.c_str(), &db_);
#else
        const auto openResult = sqlite3_open_v2(
            databasePath.string().c_str(), &db_,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
#endif
        if (openResult != SQLITE_OK) {
            const std::string message = db_ ? sqlite3_errmsg(db_) :
                                              "Cannot open SQLite database";
            if (db_) sqlite3_close(db_);
            db_ = nullptr;
            throw std::runtime_error(message);
        }
        std::optional<std::filesystem::path> preMigrationBackup;
        try {
            sqlite3_busy_timeout(db_, kBusyTimeoutMs);
            execute(db_, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; "
                         "PRAGMA synchronous=NORMAL; PRAGMA secure_delete=ON;");
            const auto existingVersion = existingSchemaVersion(db_);
            if (existingVersion && *existingVersion > kSchemaVersion) {
                throw std::runtime_error(
                    "工作区由更新版本的 IssueTrace 创建，当前版本不能安全打开");
            }
            if ((existingVersion && *existingVersion < kSchemaVersion) ||
                (!existingVersion && tableExists(db_, "issues"))) {
                const auto label = existingVersion ? std::to_string(*existingVersion)
                                                   : std::string("unknown");
                preMigrationBackup = root_ / "backups" /
                    ("PreMigration-v" + label + "-" + backupTimestamp() + "-" +
                     createUuid().substr(0, 8) + ".db");
                backupDatabase(db_, *preMigrationBackup);
            }
            execute(db_,
                    "CREATE TABLE IF NOT EXISTS metadata("
                    "key TEXT PRIMARY KEY,value TEXT NOT NULL);"
                    "INSERT OR IGNORE INTO metadata VALUES('schema_version','1');"
                    "CREATE TABLE IF NOT EXISTS pending_attachment_deletes(relative_path TEXT PRIMARY KEY);"
                    "CREATE TABLE IF NOT EXISTS quick_draft_images("
                    "id TEXT PRIMARY KEY,name TEXT NOT NULL,mime TEXT NOT NULL,data BLOB NOT NULL);"
                    "CREATE TABLE IF NOT EXISTS api_write_receipts("
                    "key TEXT PRIMARY KEY,fingerprint TEXT NOT NULL,event_id TEXT NOT NULL,"
                    "record_id TEXT NOT NULL,response TEXT NOT NULL);"
                    "CREATE TABLE IF NOT EXISTS issues("
                    "id TEXT PRIMARY KEY,title TEXT NOT NULL CHECK(length(trim(title))>0),"
                    "original_problem TEXT NOT NULL DEFAULT '',reporter TEXT NOT NULL DEFAULT '',"
                    "assignee TEXT NOT NULL DEFAULT '',service TEXT NOT NULL DEFAULT '',"
                    "version TEXT NOT NULL DEFAULT '',ticket TEXT NOT NULL DEFAULT '',"
                    "status TEXT NOT NULL DEFAULT 'pending',priority TEXT NOT NULL DEFAULT 'normal',"
                    "conclusion TEXT NOT NULL DEFAULT '',resolved_at INTEGER,"
                    "created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,"
                    "status_changed_at INTEGER NOT NULL,remind_at INTEGER,"
                    "group_name TEXT NOT NULL DEFAULT '',tags TEXT NOT NULL DEFAULT '',"
                    "tracked_milliseconds INTEGER NOT NULL DEFAULT 0,timer_started_at INTEGER,"
                    "deleted_at INTEGER);"
                    "CREATE INDEX IF NOT EXISTS issues_active_updated "
                    "ON issues(deleted_at,updated_at DESC);"
                    "CREATE TABLE IF NOT EXISTS relay_links("
                    "instance_id TEXT NOT NULL,event_id INTEGER NOT NULL,revision INTEGER NOT NULL,"
                    "issue_id TEXT NOT NULL UNIQUE REFERENCES issues(id) ON DELETE CASCADE,"
                    "PRIMARY KEY(instance_id,event_id));"
                    "CREATE TABLE IF NOT EXISTS timeline_entries("
                    "id TEXT PRIMARY KEY,issue_id TEXT NOT NULL REFERENCES issues(id),"
                    "type TEXT NOT NULL,content_markdown TEXT NOT NULL,"
                    "occurred_at INTEGER NOT NULL,created_at INTEGER NOT NULL,"
                    "updated_at INTEGER NOT NULL,deleted_at INTEGER);"
                    "CREATE INDEX IF NOT EXISTS timeline_issue_occurred "
                    "ON timeline_entries(issue_id,deleted_at,occurred_at DESC);"
                    "CREATE INDEX IF NOT EXISTS timeline_active_progress "
                    "ON timeline_entries(issue_id,occurred_at) WHERE type='progress' AND deleted_at IS NULL;"
                    "CREATE TABLE IF NOT EXISTS issue_time_sessions("
                    "id TEXT PRIMARY KEY,issue_id TEXT NOT NULL REFERENCES issues(id),"
                    "started_at INTEGER NOT NULL,ended_at INTEGER,"
                    "created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,"
                    "CHECK(ended_at IS NULL OR ended_at>=started_at));"
                    "CREATE INDEX IF NOT EXISTS time_session_issue_started "
                    "ON issue_time_sessions(issue_id,started_at DESC);"
                    "CREATE UNIQUE INDEX IF NOT EXISTS one_open_time_session "
                    "ON issue_time_sessions(issue_id) WHERE ended_at IS NULL;"
                    "CREATE TABLE IF NOT EXISTS attachments("
                    "id TEXT PRIMARY KEY,timeline_entry_id TEXT NOT NULL "
                    "REFERENCES timeline_entries(id),relative_path TEXT NOT NULL UNIQUE,"
                    "original_name TEXT NOT NULL,mime_type TEXT NOT NULL,"
                    "byte_size INTEGER NOT NULL,sha256 TEXT NOT NULL,"
                    "created_at INTEGER NOT NULL,deleted_at INTEGER);"
                    "CREATE INDEX IF NOT EXISTS attachment_entry_active "
                    "ON attachments(timeline_entry_id,deleted_at,created_at);"
                    "CREATE TABLE IF NOT EXISTS form_template_versions("
                    "template_id TEXT NOT NULL,version INTEGER NOT NULL,"
                    "content_json TEXT NOT NULL,created_at INTEGER NOT NULL,"
                    "is_active INTEGER NOT NULL DEFAULT 0 CHECK(is_active IN(0,1)),"
                    "PRIMARY KEY(template_id,version));"
                    "CREATE UNIQUE INDEX IF NOT EXISTS one_active_form_template "
                    "ON form_template_versions(is_active) WHERE is_active=1;"
                    "CREATE TABLE IF NOT EXISTS summary_drafts("
                    "id TEXT PRIMARY KEY,issue_id TEXT NOT NULL UNIQUE REFERENCES issues(id),"
                    "content_markdown TEXT NOT NULL,created_at INTEGER NOT NULL,"
                    "updated_at INTEGER NOT NULL);");
            {
                if (!columnExists(db_, "issues", "status_changed_at")) {
                    execute(db_,
                        "ALTER TABLE issues ADD COLUMN status_changed_at INTEGER;");
                }
                if (!columnExists(db_, "issues", "remind_at")) {
                    execute(db_, "ALTER TABLE issues ADD COLUMN remind_at INTEGER;");
                }
                if (!columnExists(db_, "issues", "group_name")) {
                    execute(db_, "ALTER TABLE issues ADD COLUMN group_name TEXT NOT NULL DEFAULT '';");
                }
                if (!columnExists(db_, "issues", "tags")) {
                    execute(db_, "ALTER TABLE issues ADD COLUMN tags TEXT NOT NULL DEFAULT '';");
                }
                if (!columnExists(db_, "issues", "tracked_milliseconds")) {
                    execute(db_, "ALTER TABLE issues ADD COLUMN tracked_milliseconds INTEGER NOT NULL DEFAULT 0;");
                }
                if (!columnExists(db_, "issues", "timer_started_at")) {
                    execute(db_, "ALTER TABLE issues ADD COLUMN timer_started_at INTEGER;");
                }
                execute(db_,
                    "UPDATE issues SET status_changed_at=updated_at "
                    "WHERE status_changed_at IS NULL;"
                    "UPDATE issues SET status='investigating' "
                    "WHERE status='verifying';"
                    "UPDATE issues SET status='completed' "
                    "WHERE status IN('resolved','closed');");
            }
            execute(db_, "BEGIN IMMEDIATE");
            try {
                if (columnExists(db_, "issues", "reported_at")) {
                    // Schema 9 exposes only created_at as the event time. Older
                    // workspaces already have created_at, so dropping the
                    // duplicate column preserves every visible value.
                    execute(db_, "ALTER TABLE issues DROP COLUMN reported_at;");
                }
                if (!existingVersion || *existingVersion < 10) {
                    execute(db_,
                        "INSERT INTO issue_time_sessions("
                        "id,issue_id,started_at,ended_at,created_at,updated_at) "
                        "SELECT lower(hex(randomblob(16))),id,"
                        "COALESCE(timer_started_at,updated_at)-tracked_milliseconds,"
                        "COALESCE(timer_started_at,updated_at),updated_at,updated_at "
                        "FROM issues WHERE tracked_milliseconds>0 AND NOT EXISTS("
                        "SELECT 1 FROM issue_time_sessions s WHERE s.issue_id=issues.id "
                        "AND s.ended_at IS NOT NULL);"
                        "INSERT INTO issue_time_sessions("
                        "id,issue_id,started_at,ended_at,created_at,updated_at) "
                        "SELECT lower(hex(randomblob(16))),id,timer_started_at,NULL,"
                        "timer_started_at,timer_started_at FROM issues "
                        "WHERE timer_started_at IS NOT NULL AND NOT EXISTS("
                        "SELECT 1 FROM issue_time_sessions s WHERE s.issue_id=issues.id "
                        "AND s.ended_at IS NULL);");
                }
                execute(db_,
                    "DELETE FROM issue_time_sessions "
                    "WHERE ended_at IS NOT NULL AND ended_at=started_at;"
                    "UPDATE issues SET tracked_milliseconds=(SELECT COALESCE("
                    "SUM(s.ended_at-s.started_at),0) FROM issue_time_sessions s "
                    "WHERE s.issue_id=issues.id AND s.ended_at IS NOT NULL);");
                execute(db_, "UPDATE metadata SET value='10' WHERE key='schema_version';");
                execute(db_, "COMMIT");
            } catch (...) {
                execute(db_, "ROLLBACK");
                throw;
            }
            execute(db_, "CREATE VIRTUAL TABLE IF NOT EXISTS issue_search USING "
                         "fts5(issue_id UNINDEXED,content,tokenize='trigram');");
            bool rebuildSearch = true;
            {
                Statement tokenizer(db_,
                    "SELECT value FROM metadata WHERE key='search_tokenizer'");
                if (sqlite3_step(tokenizer.get()) == SQLITE_ROW) {
                    rebuildSearch = columnText(tokenizer.get(), 0) != "trigram-v1";
                }
            }
            if (rebuildSearch) {
                execute(db_, "DROP TABLE issue_search;"
                             "CREATE VIRTUAL TABLE issue_search USING "
                             "fts5(issue_id UNINDEXED,content,tokenize='trigram');"
                             "INSERT INTO metadata(key,value) VALUES"
                             "('search_tokenizer','trigram-v1') ON CONFLICT(key) "
                             "DO UPDATE SET value=excluded.value;");
                Statement issueIds(db_,
                                   "SELECT id FROM issues WHERE deleted_at IS NULL");
                std::vector<std::string> ids;
                while (sqlite3_step(issueIds.get()) == SQLITE_ROW) {
                    ids.push_back(columnText(issueIds.get(), 0));
                }
                for (const auto& id : ids) refreshSearchDocument(db_, id);
            }
            if (!std::filesystem::exists(root_ / "workspace.json")) {
                std::ofstream metadata(root_ / "workspace.json");
                metadata << "{\n  \"formatVersion\": 1,\n  \"application\": "
                            "\"IssueTrace\"\n}\n";
            }
        } catch (...) {
            sqlite3_close(db_);
            db_ = nullptr;
            if (preMigrationBackup) {
                std::error_code ignored;
                std::filesystem::remove(databasePath, ignored);
                std::filesystem::remove(databasePath.string() + "-wal", ignored);
                std::filesystem::remove(databasePath.string() + "-shm", ignored);
                std::filesystem::copy_file(*preMigrationBackup, databasePath,
                    std::filesystem::copy_options::overwrite_existing, ignored);
            }
            throw;
        }
        // Cleanup failures must not trigger migration rollback or prevent opening the workspace.
        finishPurges(db_, root_);
    }

    ~Impl() {
        if (db_) sqlite3_close(db_);
    }

    std::filesystem::path root_;
    sqlite3* db_{};
    std::optional<WorkspaceLease> lease_;
};

IssueStore::IssueStore(const std::filesystem::path& workspaceRoot)
    : impl_(std::make_unique<Impl>(workspaceRoot)) {}
IssueStore::IssueStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
IssueStore::~IssueStore() = default;
IssueStore::IssueStore(IssueStore&&) noexcept = default;
IssueStore& IssueStore::operator=(IssueStore&&) noexcept = default;

const std::filesystem::path& IssueStore::workspaceRoot() const {
    return impl_->root_;
}

std::optional<std::string> IssueStore::replayableWrite(const std::string& key,
    const std::string& fingerprint, const std::function<WriteReceipt()>& write) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        std::optional<std::string> response;
        {
            Statement query(impl_->db_, "SELECT fingerprint,response FROM api_write_receipts WHERE key=?");
            bindText(query.get(), 1, key);
            const auto result = sqlite3_step(query.get());
            if (result == SQLITE_ROW) {
                if (columnText(query.get(), 0) != fingerprint)
                    throw IdempotencyConflict("Idempotency-Key was already used for a different request");
                response = columnText(query.get(), 1);
            } else if (result != SQLITE_DONE) {
                throw std::runtime_error(sqlite3_errmsg(impl_->db_));
            }
        }
        if (!response) {
            auto receipt = write();
            Statement insert(impl_->db_, "INSERT INTO api_write_receipts VALUES(?,?,?,?,?)");
            bindText(insert.get(), 1, key);
            bindText(insert.get(), 2, fingerprint);
            bindText(insert.get(), 3, receipt.eventId);
            bindText(insert.get(), 4, receipt.recordId);
            bindText(insert.get(), 5, receipt.response);
            if (sqlite3_step(insert.get()) != SQLITE_DONE) {
                throw std::runtime_error(sqlite3_errmsg(impl_->db_));
            }
            response = std::move(receipt.response);
        }
        execute(impl_->db_, "COMMIT");
        if (response->empty()) return std::nullopt;
        return response;
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

StoredIssue IssueStore::createIssue(std::string title, std::string reporter) {
    IssueDraft draft;
    draft.title = std::move(title);
    draft.reporter = std::move(reporter);
    return createIssue(std::move(draft));
}

void IssueStore::addQuickImage(const QuickDraftImage& image) {
    if (image.bytes.empty() || image.bytes.size() > 100 * 1024 * 1024)
        throw std::invalid_argument("图片为空或超过 100 MB");
    Statement insert(impl_->db_, "INSERT INTO quick_draft_images(id,name,mime,data) VALUES(?,?,?,?)");
    bindText(insert.get(), 1, image.id);
    bindText(insert.get(), 2, image.name);
    bindText(insert.get(), 3, image.mime);
    if (sqlite3_bind_blob64(insert.get(), 4, image.bytes.data(), image.bytes.size(), SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_step(insert.get()) != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
}

std::vector<QuickDraftImage> IssueStore::quickImages() const {
    Statement rows(impl_->db_, "SELECT id,name,mime,data FROM quick_draft_images ORDER BY rowid");
    std::vector<QuickDraftImage> images;
    int status;
    while ((status = sqlite3_step(rows.get())) == SQLITE_ROW) {
        const auto* data = static_cast<const char*>(sqlite3_column_blob(rows.get(), 3));
        const auto size = sqlite3_column_bytes(rows.get(), 3);
        if (!data || size <= 0) throw std::runtime_error("无法读取草稿图片");
        images.push_back({columnText(rows.get(), 0), columnText(rows.get(), 1),
                          columnText(rows.get(), 2), std::string(data, size)});
    }
    if (status != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return images;
}

void IssueStore::removeQuickImage(const std::string& id) {
    Statement remove(impl_->db_, "DELETE FROM quick_draft_images WHERE id=?");
    bindText(remove.get(), 1, id);
    if (sqlite3_step(remove.get()) != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
}

void IssueStore::discardQuickDraft() {
    execute(impl_->db_, "SAVEPOINT discard_quick");
    try {
        execute(impl_->db_, "DELETE FROM quick_draft_images;"
                            "DELETE FROM metadata WHERE key='quick_form'; RELEASE discard_quick");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK TO discard_quick; RELEASE discard_quick");
        throw;
    }
}

StoredIssue IssueStore::createIssue(IssueDraft draft, std::span<const AttachmentInput> descriptionImages,
                                    bool consumeQuickDraft) {
    if (draft.title.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("事件内容不能为空");
    }
    const auto now = nowMilliseconds();
    StoredIssue issue;
    issue.id = createUuid();
    issue.title = std::move(draft.title);
    issue.reporter = std::move(draft.reporter);
    issue.originalProblem = std::move(draft.description);
    issue.groupName = std::move(draft.group);
    issue.tags = std::move(draft.tags);
    issue.assignee = std::move(draft.assignee);
    issue.service = std::move(draft.service);
    issue.version = std::move(draft.version);
    issue.ticket = std::move(draft.ticket);
    issue.priority = std::move(draft.priority);
    issue.createdAt = now;
    issue.updatedAt = now;
    issue.statusChangedAt = now;
    std::vector<std::filesystem::path> written;
    execute(impl_->db_, "SAVEPOINT create_issue");
    try {
        Statement statement(impl_->db_,
            "INSERT INTO issues(id,title,reporter,status,priority,created_at,"
            "updated_at,status_changed_at,original_problem,group_name,tags,assignee,version,service,ticket) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        bindText(statement.get(), 1, issue.id);
        bindText(statement.get(), 2, issue.title);
        bindText(statement.get(), 3, issue.reporter);
        bindText(statement.get(), 4, issue.status);
        bindText(statement.get(), 5, issue.priority);
        sqlite3_bind_int64(statement.get(), 6, issue.createdAt);
        sqlite3_bind_int64(statement.get(), 7, issue.updatedAt);
        sqlite3_bind_int64(statement.get(), 8, issue.statusChangedAt);
        bindText(statement.get(), 9, issue.originalProblem);
        bindText(statement.get(), 10, issue.groupName);
        bindText(statement.get(), 11, issue.tags);
        bindText(statement.get(), 12, issue.assignee);
        bindText(statement.get(), 13, issue.version);
        bindText(statement.get(), 14, issue.service);
        bindText(statement.get(), 15, issue.ticket);
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        for (const auto& image : descriptionImages) {
            const auto entryId = createUuid();
            insertTimelineRow(impl_->db_, {entryId, issue.id, "_description_attachment",
                "事件描述图片", now, now, now, std::nullopt});
            insertAttachment(impl_->db_, impl_->root_, issue.id, entryId, image, now, written);
        }
        refreshSearchDocument(impl_->db_, issue.id);
        if (consumeQuickDraft) discardQuickDraft();
        execute(impl_->db_, "RELEASE create_issue");
    } catch (...) {
        removeUncommittedFiles(written);
        execute(impl_->db_, "ROLLBACK TO create_issue; RELEASE create_issue");
        throw;
    }
    return issue;
}

std::optional<LocalRelayIssue> IssueStore::localRelayIssue(
    const std::string& instance, std::int64_t eventId) const {
    Statement row(impl_->db_, "SELECT l.issue_id,l.revision,i.deleted_at IS NOT NULL FROM relay_links l JOIN issues i ON i.id=l.issue_id "
                              "WHERE l.instance_id=? AND l.event_id=?");
    bindText(row.get(), 1, instance);
    sqlite3_bind_int64(row.get(), 2, eventId);
    const auto step = sqlite3_step(row.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return LocalRelayIssue{columnText(row.get(), 0), sqlite3_column_int64(row.get(), 1),
                           sqlite3_column_int(row.get(), 2) != 0};
}

std::unordered_map<std::int64_t, RelayInboxState> IssueStore::relayInboxStates(
    const std::string& instance, std::span<const std::int64_t> ids) const {
    std::unordered_map<std::int64_t, RelayInboxState> result;
    // A normal Relay page contains 100 events. Bound bind counts for larger refreshes too.
    while (!ids.empty()) {
        const auto batch = ids.first(std::min<std::size_t>(ids.size(), 500));
        ids = ids.subspan(batch.size());
        std::string sql =
            "SELECT l.event_id,l.issue_id,l.revision,i.deleted_at IS NOT NULL,"
            "length(trim(p.value,?1))>0,"
            "length(trim(h.value,?1))>0,"
            "length(trim(c.value,?1))>0 "
            "FROM relay_links l JOIN issues i ON i.id=l.issue_id "
            "LEFT JOIN metadata p ON p.key='return.progress.'||l.issue_id "
            "LEFT JOIN metadata h ON h.key='return.propose.'||l.issue_id "
            "LEFT JOIN metadata c ON c.key='return.complete.'||l.issue_id "
            "WHERE l.instance_id=? AND l.event_id IN (?";
        for (std::size_t i = 1; i < batch.size(); ++i) sql += ",?";
        sql += ")";
        Statement query(impl_->db_, sql.c_str());
        auto* row = query.get();
        // Match QString::trimmed() for persisted drafts, including full-width spaces.
        bindText(row, 1, "\t\n\v\f\r \u0085\u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005"
                         "\u2006\u2007\u2008\u2009\u200a\u2028\u2029\u202f\u205f\u3000");
        bindText(row, 2, instance);
        int index = 3;
        for (auto id : batch) sqlite3_bind_int64(row, index++, id);
        int rc;
        while ((rc = sqlite3_step(row)) == SQLITE_ROW) {
            result.emplace(sqlite3_column_int64(row, 0), RelayInboxState{
                {columnText(row, 1), sqlite3_column_int64(row, 2), sqlite3_column_int(row, 3) != 0},
                sqlite3_column_int(row, 4) != 0, sqlite3_column_int(row, 5) != 0,
                sqlite3_column_int(row, 6) != 0});
        }
        if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    return result;
}

std::optional<RelayLink> IssueStore::relayLink(const std::string& issueId) const {
    Statement row(impl_->db_, "SELECT instance_id,event_id,revision FROM relay_links WHERE issue_id=?");
    bindText(row.get(), 1, issueId);
    const auto step = sqlite3_step(row.get());
    if (step == SQLITE_DONE) return std::nullopt;
    if (step != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return RelayLink{columnText(row.get(), 0), sqlite3_column_int64(row.get(), 1),
                     sqlite3_column_int64(row.get(), 2)};
}

RelayImportResult IssueStore::importRelay(const RelayLink& source, IssueDraft draft,
    std::string note, std::span<const AttachmentInput> files) {
    auto* db = impl_->db_;
    std::vector<std::filesystem::path> written;
    execute(db, "BEGIN IMMEDIATE");
    try {
        RelayImportResult result;
        {
            Statement lookup(db, "SELECT issue_id,revision FROM relay_links WHERE instance_id=? AND event_id=?");
            bindText(lookup.get(), 1, source.instanceId);
            sqlite3_bind_int64(lookup.get(), 2, source.eventId);
            const auto step = sqlite3_step(lookup.get());
            if (step == SQLITE_ROW) {
                result.issueId = columnText(lookup.get(), 0);
                result.revision = sqlite3_column_int64(lookup.get(), 1);
                if (!findIssue(result.issueId))
                    throw std::runtime_error("关联事件已在回收站，请先恢复后再导入");
            } else if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        }
        if (result.issueId.empty()) {
            result.issueId = createIssue(std::move(draft)).id;
            result.created = true;
        } else if (source.revision <= result.revision) {
            execute(db, "COMMIT");
            return result;
        }
        const auto now = nowMilliseconds();
        const auto entry = createUuid();
        insertTimelineRow(db, {entry, result.issueId, "note", std::move(note), now, now, now, std::nullopt});
        for (const auto& file : files) {
            if (!result.created) {
                Statement duplicate(db, "SELECT 1 FROM attachments a JOIN timeline_entries t "
                    "ON a.timeline_entry_id=t.id WHERE t.issue_id=? AND a.original_name=? AND a.sha256=? "
                    "AND a.deleted_at IS NULL AND t.deleted_at IS NULL LIMIT 1");
                bindText(duplicate.get(), 1, result.issueId);
                bindText(duplicate.get(), 2, file.name);
                bindText(duplicate.get(), 3, file.sha256);
                const auto step = sqlite3_step(duplicate.get());
                if (step == SQLITE_ROW) continue;
                if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
            }
            insertAttachment(db, impl_->root_, result.issueId, entry, file, now, written);
        }
        Statement link(db, "INSERT INTO relay_links(instance_id,event_id,revision,issue_id) VALUES(?,?,?,?) "
                           "ON CONFLICT(instance_id,event_id) DO UPDATE SET revision=excluded.revision");
        bindText(link.get(), 1, source.instanceId);
        sqlite3_bind_int64(link.get(), 2, source.eventId);
        sqlite3_bind_int64(link.get(), 3, source.revision);
        bindText(link.get(), 4, result.issueId);
        if (sqlite3_step(link.get()) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        Statement touch(db, "UPDATE issues SET updated_at=? WHERE id=?");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, result.issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        refreshSearchDocument(db, result.issueId);
        execute(db, "COMMIT");
        result.revision = source.revision;
        result.appended = true;
        return result;
    } catch (...) {
        removeUncommittedFiles(written);
        execute(db, "ROLLBACK");
        throw;
    }
}

std::vector<StoredIssue> IssueStore::listIssues() const {
    const std::string sql = std::string("SELECT ") + issueColumns +
                            " FROM issues WHERE deleted_at IS NULL "
                            "ORDER BY updated_at DESC,id ASC";
    Statement statement(impl_->db_, sql.c_str());
    std::vector<StoredIssue> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readIssue(statement.get()));
    }
    return result;
}

std::vector<StoredIssue> IssueStore::listDeletedIssues() const {
    const std::string sql = std::string("SELECT ") + issueColumns +
                            " FROM issues WHERE deleted_at IS NOT NULL "
                            "ORDER BY deleted_at DESC,id ASC";
    Statement statement(impl_->db_, sql.c_str());
    std::vector<StoredIssue> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readIssue(statement.get()));
    }
    return result;
}

static std::vector<StoredIssue> queryIssues(sqlite3* database, const IssueQuery& query) {
    std::string orderBy = "i.updated_at DESC,i.id ASC";
    if (query.sort == "updated_asc") orderBy = "i.updated_at ASC,i.id ASC";
    else if (query.sort == "created_desc") orderBy = "i.created_at DESC,i.id ASC";
    else if (query.sort == "priority_desc") {
        orderBy = "CASE i.priority WHEN 'urgent' THEN 0 WHEN 'high' THEN 1 "
                  "WHEN 'normal' THEN 2 ELSE 3 END,i.updated_at DESC,i.id ASC";
    } else if (query.sort == "title_asc") {
        orderBy = "i.title COLLATE NOCASE ASC,i.updated_at DESC,i.id ASC";
    } else if (query.sort == "tracked_desc") {
        orderBy = "i.tracked_milliseconds+CASE WHEN i.timer_started_at IS NULL "
                  "THEN 0 ELSE MAX(0," + std::to_string(nowMilliseconds()) +
                  "-i.timer_started_at) END DESC,i.updated_at DESC,i.id ASC";
    } else if (query.sort == "status") orderBy = "i.status ASC,i.updated_at DESC,i.id ASC";
    else if (query.sort == "service") orderBy = "i.service ASC,i.updated_at DESC,i.id ASC";
    else if (query.sort == "assignee") orderBy = "i.assignee ASC,i.updated_at DESC,i.id ASC";
    else if (query.sort == "group") {
        orderBy = "CASE WHEN trim(i.group_name)='' THEN 0 ELSE 1 END,"
                  "i.group_name COLLATE NOCASE,i.updated_at DESC,i.id ASC";
    }
    std::string excerpt = "NULL";
    if ((!query.text.empty() || !query.terms.empty()) &&
        (query.scope == "timeline" || query.scope == "attachment")) {
        // ?18 is the first literal term for both scopes. Limit text before it reaches QML.
        const bool attachment = query.scope == "attachment";
        const std::string field = attachment ? "a.original_name" : "t.content_markdown";
        const auto position = "instr(lower(" + field + "),lower(?18))";
        excerpt = "(SELECT substr(" + field + ",max(1," + position + "-16),116) FROM timeline_entries t ";
        if (attachment)
            excerpt += "JOIN attachments a ON a.timeline_entry_id=t.id AND a.deleted_at IS NULL ";
        excerpt += "WHERE t.issue_id=i.id AND t.deleted_at IS NULL AND " + position +
                   ">0 ORDER BY t.occurred_at DESC,t.rowid DESC LIMIT 1)";
    }
    std::string sql = std::string("SELECT ") + issueColumns + "," + excerpt +
        ",(SELECT event_id FROM relay_links WHERE issue_id=i.id) FROM issues i WHERE i.deleted_at IS NULL "
        "AND (?3='' OR i.status=?3) "
        "AND (?4='' OR CASE WHEN ?9 THEN i.service=?4 ELSE i.service LIKE '%'||?4||'%' END) "
        "AND (?5='' OR CASE WHEN ?9 THEN i.assignee=?5 ELSE i.assignee LIKE '%'||?5||'%' END) "
        "AND (?6='' OR i.reporter=?6) "
        "AND (?7=0 OR i.updated_at<=?7) "
        "AND (?8='' OR i.priority=?8) "
        "AND (?10='' OR COALESCE((SELECT t.content_markdown FROM timeline_entries t "
        "WHERE t.issue_id=i.id AND t.deleted_at IS NULL AND t.type='progress' "
        "ORDER BY t.occurred_at DESC,t.rowid DESC LIMIT 1),'') LIKE '%'||?10||'%') "
        "AND (?11='' OR i.title LIKE '%'||?11||'%') "
        "AND (?12=0 OR i.tracked_milliseconds+CASE WHEN i.timer_started_at IS NULL "
        "THEN 0 ELSE MAX(0,?14-i.timer_started_at) END>=?12) "
        "AND (?13=0 OR i.tracked_milliseconds+CASE WHEN i.timer_started_at IS NULL "
        "THEN 0 ELSE MAX(0,?14-i.timer_started_at) END<=?13) "
        "AND (?15='' OR (?15='__default__' AND trim(i.group_name)='') OR "
        "i.group_name=?15 OR instr(i.group_name,?15||'/')=1) "
        "AND (?16='' OR CASE WHEN ?9 THEN i.version=?16 ELSE i.version LIKE '%'||?16||'%' END) "
        "AND (?17='' OR instr(lower(i.ticket),lower(?17))>0) ";
    const std::string date = query.createdRange ? "i.created_at" : "i.updated_at";
    sql += "AND (?1=0 OR " + date + ">=?1) AND (?2=0 OR " + date + "<?2) ";
    if (query.quickView == "open" || query.quickView == "unassigned" || query.quickView == "stale")
        sql += "AND i.status<>'completed' ";
    if (query.quickView == "unassigned") sql += "AND trim(i.assignee)='' ";
    if (query.quickView == "running") sql += "AND i.timer_started_at IS NOT NULL ";
    if (query.hasConclusion.has_value()) {
        // Match the card's JavaScript trim(), including full-width spaces and pasted line breaks.
        sql += "AND trim(i.conclusion,char(9,10,11,12,13,32,160,5760,8192,8193,8194,8195,"
               "8196,8197,8198,8199,8200,8201,8202,8232,8233,8239,8287,12288,65279))";
        sql += *query.hasConclusion ? "<>'' " : "='' ";
    }
    if (query.quickView == "relay") sql += "AND EXISTS(SELECT 1 FROM relay_links WHERE issue_id=i.id) ";

    // Long terms use the trigram index. One- and two-character fragments
    // need literal matching, including punctuation such as % and _.
    std::vector<std::string> bindings;
    auto addTerm = [&](const std::string& term) {
        if (term.empty()) return;
        const auto arg = "?" + std::to_string(18 + bindings.size());
        bindings.push_back(term);
        const auto contains = [&](const std::string& field) {
            return "instr(lower(" + field + "),lower(" + arg + "))>0";
        };
        if (query.scope == "title") sql += "AND " + contains("i.title") + " ";
        else if (query.scope == "timeline")
            sql += "AND EXISTS(SELECT 1 FROM timeline_entries t WHERE t.issue_id=i.id "
                   "AND t.deleted_at IS NULL AND " + contains("t.content_markdown") + ") ";
        else if (query.scope == "attachment")
            sql += "AND EXISTS(SELECT 1 FROM timeline_entries t JOIN attachments a ON a.timeline_entry_id=t.id "
                   "WHERE t.issue_id=i.id AND t.deleted_at IS NULL AND a.deleted_at IS NULL AND " +
                   contains("a.original_name") + ") ";
        else if (query.scope == "id")
            sql += "AND (" + contains("i.id") + " OR EXISTS(SELECT 1 FROM relay_links WHERE issue_id=i.id "
                   "AND CAST(event_id AS TEXT)=ltrim(" + arg + ",'#'))) ";
        else if (utf8CharacterCount(term) >= 3) {
            bindings.back() = quoteFtsQuery(term);
            sql += "AND i.id IN(SELECT issue_id FROM issue_search WHERE issue_search MATCH " + arg + ") ";
        } else sql += "AND i.id IN(SELECT issue_id FROM issue_search WHERE " + contains("content") + ") ";
    };
    addTerm(query.text);
    for (const auto& term : query.terms) addTerm(term);
    sql += "ORDER BY " + orderBy;
    Statement statement(database, sql.c_str());
    for (std::size_t i = 0; i < bindings.size(); ++i)
        bindText(statement.get(), 18 + static_cast<int>(i), bindings[i]);
    sqlite3_bind_int64(statement.get(), 1, query.since);
    sqlite3_bind_int64(statement.get(), 2, query.until);
    bindText(statement.get(), 3, query.status);
    bindText(statement.get(), 4, query.service);
    bindText(statement.get(), 5, query.assignee);
    bindText(statement.get(), 6, query.reporter);
    const auto staleBefore = query.staleDays > 0
        ? nowMilliseconds() - static_cast<std::int64_t>(query.staleDays) * 86400000
        : 0;
    sqlite3_bind_int64(statement.get(), 7, staleBefore);
    bindText(statement.get(), 8, query.priority);
    sqlite3_bind_int(statement.get(), 9, query.exactFields);
    bindText(statement.get(), 10, query.progress);
    bindText(statement.get(), 11, query.titleText);
    sqlite3_bind_int64(statement.get(), 12,
        static_cast<std::int64_t>(query.minimumTrackedMinutes) * 60000);
    sqlite3_bind_int64(statement.get(), 13,
        static_cast<std::int64_t>(query.maximumTrackedMinutes) * 60000);
    sqlite3_bind_int64(statement.get(), 14, nowMilliseconds());
    bindText(statement.get(), 15, query.groupPath);
    bindText(statement.get(), 16, query.version);
    bindText(statement.get(), 17, query.ticket);
    const auto splitTags = [](std::string_view input) {
        std::vector<std::string_view> values;
        std::size_t start = 0;
        while (start <= input.size()) {
            const auto end = input.find(',', start);
            auto value = input.substr(start, end == std::string::npos
                ? std::string::npos : end - start);
            const auto first = value.find_first_not_of(" \t\r\n");
            const auto last = value.find_last_not_of(" \t\r\n");
            if (first != std::string::npos) values.push_back(value.substr(first, last - first + 1));
            if (end == std::string::npos) break;
            start = end + 1;
        }
        return values;
    };
    const auto selectedTags = splitTags(query.tag);
    std::vector<StoredIssue> result;
    int step = SQLITE_ROW;
    while ((step = sqlite3_step(statement.get())) == SQLITE_ROW) {
        auto issue = readIssue(statement.get());
        const int relayColumn = sqlite3_column_count(statement.get()) - 1;
        issue.searchExcerpt = columnText(statement.get(), relayColumn - 1);
        if (sqlite3_column_type(statement.get(), relayColumn) != SQLITE_NULL)
            issue.relayEventId = sqlite3_column_int64(statement.get(), relayColumn);
        if (!selectedTags.empty()) {
            const auto tags = splitTags(issue.tags);
            if (!std::ranges::all_of(selectedTags, [&](auto tag) {
                return std::ranges::find(tags, tag) != tags.end();
            })) continue;
        }
        result.push_back(std::move(issue));
    }
    if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(database));
    return result;
}

std::vector<StoredIssue> IssueStore::searchIssues(const IssueQuery& query) const {
    return queryIssues(impl_->db_, query);
}

std::vector<StoredIssue> IssueStore::searchReadOnly(
    const std::filesystem::path& workspace, const IssueQuery& query) {
    WorkspaceLease lease(workspace, false);
    requireNoInterruptedRestore(workspace);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(
        openDatabase(workspace / "issuetrace.db", SQLITE_OPEN_READONLY), sqlite3_close);
    sqlite3_busy_timeout(database.get(), 2000);
    return queryIssues(database.get(), query);
}

void IssueStore::renameIssueGroupPrefix(const std::string& sourcePrefix,
                                        const std::string& destinationPrefix,
                                        const std::optional<std::string>& groupOrder) {
    if (sourcePrefix.empty() || destinationPrefix.empty()) {
        throw std::invalid_argument("分组路径不能为空");
    }
    if (destinationPrefix == sourcePrefix ||
        destinationPrefix.starts_with(sourcePrefix + "/")) {
        throw std::invalid_argument("不能把分组移动到自身或其子分组");
    }
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement ids(impl_->db_,
            "SELECT id FROM issues WHERE deleted_at IS NULL AND "
            "(group_name=? OR instr(group_name,?||'/')=1)");
        bindText(ids.get(), 1, sourcePrefix);
        bindText(ids.get(), 2, sourcePrefix);
        std::vector<std::string> affected;
        int step;
        while ((step = sqlite3_step(ids.get())) == SQLITE_ROW) {
            affected.push_back(columnText(ids.get(), 0));
        }
        if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        if (affected.empty()) throw std::runtime_error("待移动分组不存在");
        Statement rename(impl_->db_,
            "UPDATE issues SET group_name=?||substr(group_name,length(?)+1) "
            "WHERE deleted_at IS NULL AND (group_name=? OR instr(group_name,?||'/')=1)");
        bindText(rename.get(), 1, destinationPrefix);
        bindText(rename.get(), 2, sourcePrefix);
        bindText(rename.get(), 3, sourcePrefix);
        bindText(rename.get(), 4, sourcePrefix);
        if (sqlite3_step(rename.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        for (const auto& id : affected) refreshSearchDocument(impl_->db_, id);
        if (groupOrder) setWorkspaceValue("group_order.v1", *groupOrder);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

std::optional<StoredIssue> IssueStore::findIssue(const std::string& id) const {
    const std::string sql = std::string("SELECT ") + issueColumns +
                            " FROM issues WHERE id=? AND deleted_at IS NULL";
    Statement statement(impl_->db_, sql.c_str());
    bindText(statement.get(), 1, id);
    if (sqlite3_step(statement.get()) == SQLITE_ROW) {
        return readIssue(statement.get());
    }
    return std::nullopt;
}

void IssueStore::updateIssue(const StoredIssue& issue, const StoredIssue* expected,
                             bool clearDetailsDraft) {
    if (issue.title.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("事件内容不能为空");
    }
    if (issue.createdAt <= 0) {
        throw std::invalid_argument("事件创建时间无效");
    }
    if (issue.resolvedAt && *issue.resolvedAt < issue.createdAt) {
        throw std::invalid_argument("事件解决时间不能早于创建时间");
    }
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
    if (expected || issue.status == "completed") {
        const auto current = findIssue(issue.id);
        if (!current) throw std::runtime_error("事件不存在或已删除");
        // Appending a record or changing the timer does not edit form fields.
        if (expected) {
            auto baseline = *expected;
            baseline.updatedAt = current->updatedAt;
            baseline.trackedMilliseconds = current->trackedMilliseconds;
            baseline.timerStartedAt = current->timerStartedAt;
            if (*current != baseline)
                throw std::runtime_error("事件信息已在其他窗口修改，请重新打开核对后保存");
        }
        if (issue.status == "completed" && current->status != "completed" && current->timerStartedAt)
            closeTimer(impl_->db_, issue.id, nowMilliseconds());
    }
    Statement statement(impl_->db_,
        "UPDATE issues SET title=?,original_problem=?,reporter=?,assignee=?,service=?,"
        "version=?,ticket=?,status=?,priority=?,group_name=?,tags=?,conclusion=?,resolved_at=?,"
        "created_at=?,updated_at=?,status_changed_at=?,remind_at=? "
        "WHERE id=? AND deleted_at IS NULL");
    const std::array<const std::string*, 12> values{
        &issue.title, &issue.originalProblem, &issue.reporter, &issue.assignee,
        &issue.service, &issue.version, &issue.ticket, &issue.status,
        &issue.priority, &issue.groupName, &issue.tags, &issue.conclusion};
    int index = 1;
    for (const auto* value : values) bindText(statement.get(), index++, *value);
    if (issue.resolvedAt) sqlite3_bind_int64(statement.get(), index++, *issue.resolvedAt);
    else sqlite3_bind_null(statement.get(), index++);
    sqlite3_bind_int64(statement.get(), index++, issue.createdAt);
    sqlite3_bind_int64(statement.get(), index++, nowMilliseconds());
    sqlite3_bind_int64(statement.get(), index++, issue.statusChangedAt);
    if (issue.remindAt) sqlite3_bind_int64(statement.get(), index++, *issue.remindAt);
    else sqlite3_bind_null(statement.get(), index++);
    bindText(statement.get(), index, issue.id);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    if (sqlite3_changes(impl_->db_) != 1) {
        throw std::runtime_error("Issue does not exist");
    }
    if (clearDetailsDraft) {
        Statement clear(impl_->db_, "DELETE FROM metadata WHERE key='details.'||?");
        bindText(clear.get(), 1, issue.id);
        if (sqlite3_step(clear.get()) != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    refreshSearchDocument(impl_->db_, issue.id);
    execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::setIssueReminder(const std::string& id,
                                  const std::optional<std::int64_t> remindAt) {
    Statement statement(impl_->db_,
                        "UPDATE issues SET remind_at=? WHERE id=? AND deleted_at IS NULL");
    if (remindAt) sqlite3_bind_int64(statement.get(), 1, *remindAt);
    else sqlite3_bind_null(statement.get(), 1);
    bindText(statement.get(), 2, id);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    if (sqlite3_changes(impl_->db_) != 1) {
        throw std::runtime_error("Issue does not exist");
    }
}

void IssueStore::setIssueTrackedMilliseconds(
    const std::string& id, const std::int64_t trackedMilliseconds) {
    if (trackedMilliseconds < 0) {
        throw std::invalid_argument("累计处理时间不能为负数");
    }
    const auto issue = findIssue(id);
    if (!issue) throw std::runtime_error("Issue does not exist");
    if (issue->timerStartedAt) {
        throw std::runtime_error("请先暂停计时再修改累计处理时间");
    }
    const auto delta = trackedMilliseconds - issue->trackedMilliseconds;
    if (delta == 0) return;

    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        if (delta > 0) {
            Statement latest(impl_->db_,
                "SELECT id,started_at,ended_at FROM issue_time_sessions "
                "WHERE issue_id=? AND ended_at IS NOT NULL "
                "ORDER BY ended_at DESC,created_at DESC LIMIT 1");
            bindText(latest.get(), 1, id);
            if (sqlite3_step(latest.get()) == SQLITE_ROW) {
                const auto sessionId = columnText(latest.get(), 0);
                const auto endedAt = sqlite3_column_int64(latest.get(), 2);
                if (endedAt + delta > nowMilliseconds()) {
                    throw std::runtime_error(
                        "增加后的最后暂停时间不能晚于当前时间，请稍后修正或新增计时");
                }
                Statement extend(impl_->db_,
                    "UPDATE issue_time_sessions SET ended_at=?,updated_at=? WHERE id=?");
                sqlite3_bind_int64(extend.get(), 1, endedAt + delta);
                sqlite3_bind_int64(extend.get(), 2, nowMilliseconds());
                bindText(extend.get(), 3, sessionId);
                if (sqlite3_step(extend.get()) != SQLITE_DONE) {
                    throw std::runtime_error(sqlite3_errmsg(impl_->db_));
                }
            } else {
                const auto endedAt = nowMilliseconds();
                Statement create(impl_->db_,
                    "INSERT INTO issue_time_sessions("
                    "id,issue_id,started_at,ended_at,created_at,updated_at) "
                    "VALUES(?,?,?,?,?,?)");
                bindText(create.get(), 1, createUuid());
                bindText(create.get(), 2, id);
                sqlite3_bind_int64(create.get(), 3, endedAt - delta);
                sqlite3_bind_int64(create.get(), 4, endedAt);
                sqlite3_bind_int64(create.get(), 5, endedAt);
                sqlite3_bind_int64(create.get(), 6, endedAt);
                if (sqlite3_step(create.get()) != SQLITE_DONE) {
                    throw std::runtime_error(sqlite3_errmsg(impl_->db_));
                }
            }
        } else {
            auto remaining = -delta;
            struct Shrink {
                std::string id;
                std::int64_t start;
                std::int64_t end;
            };
            std::vector<Shrink> changes;
            {
                Statement sessions(impl_->db_,
                    "SELECT id,started_at,ended_at FROM issue_time_sessions "
                    "WHERE issue_id=? AND ended_at IS NOT NULL "
                    "ORDER BY ended_at DESC,created_at DESC");
                bindText(sessions.get(), 1, id);
                while (remaining > 0 &&
                       sqlite3_step(sessions.get()) == SQLITE_ROW) {
                    const auto startedAt = static_cast<std::int64_t>(
                        sqlite3_column_int64(sessions.get(), 1));
                    const auto endedAt = static_cast<std::int64_t>(
                        sqlite3_column_int64(sessions.get(), 2));
                    const auto shrink = std::min(remaining, endedAt - startedAt);
                    changes.push_back({columnText(sessions.get(), 0), startedAt,
                                       endedAt - shrink});
                    remaining -= shrink;
                }
            }
            if (remaining != 0) {
                throw std::runtime_error("计时明细与累计时间不一致，无法安全修正");
            }
            for (const auto& change : changes) {
                if (change.end == change.start) {
                    Statement remove(impl_->db_,
                        "DELETE FROM issue_time_sessions WHERE id=?");
                    bindText(remove.get(), 1, change.id);
                    if (sqlite3_step(remove.get()) != SQLITE_DONE) {
                        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
                    }
                } else {
                    Statement shrink(impl_->db_,
                        "UPDATE issue_time_sessions SET ended_at=?,updated_at=? WHERE id=?");
                    sqlite3_bind_int64(shrink.get(), 1, change.end);
                    sqlite3_bind_int64(shrink.get(), 2, nowMilliseconds());
                    bindText(shrink.get(), 3, change.id);
                    if (sqlite3_step(shrink.get()) != SQLITE_DONE) {
                        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
                    }
                }
            }
        }
        Statement verify(impl_->db_,
            "SELECT COALESCE(SUM(ended_at-started_at),0) FROM issue_time_sessions "
            "WHERE issue_id=? AND ended_at IS NOT NULL");
        bindText(verify.get(), 1, id);
        if (sqlite3_step(verify.get()) != SQLITE_ROW ||
            sqlite3_column_int64(verify.get(), 0) != trackedMilliseconds) {
            throw std::runtime_error("计时明细合计校验失败");
        }
        Statement update(impl_->db_,
            "UPDATE issues SET tracked_milliseconds=? WHERE id=? AND deleted_at IS NULL "
            "AND timer_started_at IS NULL");
        sqlite3_bind_int64(update.get(), 1, trackedMilliseconds);
        bindText(update.get(), 2, id);
        if (sqlite3_step(update.get()) != SQLITE_DONE || sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("累计处理时间保存失败");
        }
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::startIssueTimer(const std::string& id, bool pauseOthers) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        const auto startedAt = nowMilliseconds();
        if (pauseOthers) {
            Statement running(impl_->db_, "SELECT id FROM issues WHERE deleted_at IS NULL "
                "AND timer_started_at IS NOT NULL AND id<>?");
            bindText(running.get(), 1, id);
            std::vector<std::string> ids;
            int status;
            while ((status = sqlite3_step(running.get())) == SQLITE_ROW)
                ids.push_back(columnText(running.get(), 0));
            if (status != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
            for (const auto& other : ids) closeTimer(impl_->db_, other, startedAt);
        }
        Statement update(impl_->db_,
            "UPDATE issues SET timer_started_at=? WHERE id=? AND deleted_at IS NULL "
            "AND timer_started_at IS NULL");
        sqlite3_bind_int64(update.get(), 1, startedAt);
        bindText(update.get(), 2, id);
        if (sqlite3_step(update.get()) != SQLITE_DONE || sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("事件不存在或计时已经开始");
        }
        Statement insert(impl_->db_,
            "INSERT INTO issue_time_sessions("
            "id,issue_id,started_at,ended_at,created_at,updated_at) "
            "VALUES(?,?,?,NULL,?,?)");
        bindText(insert.get(), 1, createUuid());
        bindText(insert.get(), 2, id);
        sqlite3_bind_int64(insert.get(), 3, startedAt);
        sqlite3_bind_int64(insert.get(), 4, startedAt);
        sqlite3_bind_int64(insert.get(), 5, startedAt);
        if (sqlite3_step(insert.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::pauseIssueTimer(const std::string& id) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        closeTimer(impl_->db_, id, nowMilliseconds());
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

IssueTimeSession IssueStore::createIssueTimeSession(
    const std::string& issueId, const std::int64_t startedAt,
    const std::int64_t endedAt) {
    ensureClosedTimeRange(startedAt, endedAt, false);
    const auto now = nowMilliseconds();
    const auto sessionId = createUuid();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        const auto issue = findIssue(issueId);
        if (!issue) throw std::runtime_error("事件不存在");
        if (issue->timerStartedAt) {
            throw std::runtime_error("请先暂停计时再新增计时段");
        }
        ensureTimeRangeDoesNotOverlap(impl_->db_, issueId, {}, startedAt, endedAt);
        Statement insert(impl_->db_,
            "INSERT INTO issue_time_sessions("
            "id,issue_id,started_at,ended_at,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?)");
        bindText(insert.get(), 1, sessionId);
        bindText(insert.get(), 2, issueId);
        sqlite3_bind_int64(insert.get(), 3, startedAt);
        sqlite3_bind_int64(insert.get(), 4, endedAt);
        sqlite3_bind_int64(insert.get(), 5, now);
        sqlite3_bind_int64(insert.get(), 6, now);
        if (sqlite3_step(insert.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        refreshTrackedMilliseconds(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
    for (const auto& session : listIssueTimeSessions(issueId)) {
        if (session.id == sessionId) return session;
    }
    throw std::runtime_error("新增计时段后无法重新读取");
}

void IssueStore::updateIssueTimeSession(const std::string& sessionId,
                                        const std::int64_t startedAt,
                                        const std::int64_t endedAt) {
    ensureClosedTimeRange(startedAt, endedAt, true);
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        std::string issueId;
        {
            Statement owner(impl_->db_,
                "SELECT s.issue_id,i.timer_started_at,s.ended_at "
                "FROM issue_time_sessions s JOIN issues i ON i.id=s.issue_id "
                "WHERE s.id=? AND i.deleted_at IS NULL");
            bindText(owner.get(), 1, sessionId);
            if (sqlite3_step(owner.get()) != SQLITE_ROW) {
                throw std::runtime_error("计时段不存在");
            }
            issueId = columnText(owner.get(), 0);
            if (sqlite3_column_type(owner.get(), 1) != SQLITE_NULL) {
                throw std::runtime_error("请先暂停计时再修改计时段");
            }
            if (sqlite3_column_type(owner.get(), 2) == SQLITE_NULL) {
                throw std::runtime_error("运行中的计时段不能手工修改");
            }
        }
        if (startedAt == endedAt) {
            Statement remove(impl_->db_,
                "DELETE FROM issue_time_sessions WHERE id=? AND ended_at IS NOT NULL");
            bindText(remove.get(), 1, sessionId);
            if (sqlite3_step(remove.get()) != SQLITE_DONE ||
                sqlite3_changes(impl_->db_) != 1) {
                throw std::runtime_error("计时段删除失败");
            }
        } else {
            ensureTimeRangeDoesNotOverlap(
                impl_->db_, issueId, sessionId, startedAt, endedAt);
            Statement update(impl_->db_,
                "UPDATE issue_time_sessions SET started_at=?,ended_at=?,updated_at=? "
                "WHERE id=? AND ended_at IS NOT NULL");
            sqlite3_bind_int64(update.get(), 1, startedAt);
            sqlite3_bind_int64(update.get(), 2, endedAt);
            sqlite3_bind_int64(update.get(), 3, nowMilliseconds());
            bindText(update.get(), 4, sessionId);
            if (sqlite3_step(update.get()) != SQLITE_DONE ||
                sqlite3_changes(impl_->db_) != 1) {
                throw std::runtime_error("计时段保存失败");
            }
        }
        refreshTrackedMilliseconds(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::deleteIssueTimeSession(const std::string& sessionId) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        std::string issueId;
        {
            Statement owner(impl_->db_,
                "SELECT s.issue_id,i.timer_started_at,s.ended_at "
                "FROM issue_time_sessions s JOIN issues i ON i.id=s.issue_id "
                "WHERE s.id=? AND i.deleted_at IS NULL");
            bindText(owner.get(), 1, sessionId);
            if (sqlite3_step(owner.get()) != SQLITE_ROW) {
                throw std::runtime_error("计时段不存在");
            }
            issueId = columnText(owner.get(), 0);
            if (sqlite3_column_type(owner.get(), 1) != SQLITE_NULL ||
                sqlite3_column_type(owner.get(), 2) == SQLITE_NULL) {
                throw std::runtime_error("请先暂停计时再删除计时段");
            }
        }
        Statement remove(impl_->db_,
            "DELETE FROM issue_time_sessions WHERE id=? AND ended_at IS NOT NULL");
        bindText(remove.get(), 1, sessionId);
        if (sqlite3_step(remove.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("计时段删除失败");
        }
        refreshTrackedMilliseconds(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

std::vector<IssueTimeSession> IssueStore::listIssueTimeSessions(
    const std::string& issueId) const {
    Statement statement(impl_->db_,
        "SELECT id,issue_id,started_at,ended_at,created_at,updated_at "
        "FROM issue_time_sessions WHERE issue_id=? "
        "ORDER BY started_at DESC,created_at DESC");
    bindText(statement.get(), 1, issueId);
    std::vector<IssueTimeSession> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readTimeSession(statement.get()));
    }
    return result;
}

std::vector<IssueTimeSession> IssueStore::listTimeSessions(
    const std::int64_t rangeStart, const std::int64_t rangeEnd) const {
    if (rangeEnd <= rangeStart) throw std::invalid_argument("统计时间范围无效");
    Statement statement(impl_->db_,
        "SELECT s.id,s.issue_id,s.started_at,s.ended_at,s.created_at,s.updated_at "
        "FROM issue_time_sessions s JOIN issues i ON i.id=s.issue_id "
        "WHERE i.deleted_at IS NULL AND s.started_at<? "
        "AND COALESCE(s.ended_at,?)>? ORDER BY s.started_at");
    sqlite3_bind_int64(statement.get(), 1, rangeEnd);
    sqlite3_bind_int64(statement.get(), 2, nowMilliseconds());
    sqlite3_bind_int64(statement.get(), 3, rangeStart);
    std::vector<IssueTimeSession> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readTimeSession(statement.get()));
    }
    return result;
}

namespace {
std::vector<std::string> distinctIssueValues(sqlite3* db, const char* column) {
    const std::string sql = std::string("SELECT DISTINCT trim(") + column +
        ") FROM issues WHERE deleted_at IS NULL AND trim(" + column +
        ")<>'' ORDER BY trim(" + column + ") COLLATE NOCASE";
    Statement statement(db, sql.c_str());
    std::vector<std::string> values;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) values.push_back(columnText(statement.get(), 0));
    return values;
}
}

std::vector<std::string> IssueStore::distinctServices() const {
    return distinctIssueValues(impl_->db_, "service");
}

std::vector<std::string> IssueStore::distinctVersions() const {
    return distinctIssueValues(impl_->db_, "version");
}

std::vector<std::string> IssueStore::distinctReporters() const {
    return distinctIssueValues(impl_->db_, "reporter");
}

std::vector<std::string> IssueStore::distinctAssignees() const {
    return distinctIssueValues(impl_->db_, "assignee");
}

std::vector<std::string> IssueStore::distinctGroups() const {
    return distinctIssueValues(impl_->db_, "group_name");
}

void IssueStore::softDeleteIssue(const std::string& id) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
    const auto now = nowMilliseconds();
    Statement closeSession(impl_->db_,
        "UPDATE issue_time_sessions SET ended_at=?,updated_at=? "
        "WHERE issue_id=? AND ended_at IS NULL");
    sqlite3_bind_int64(closeSession.get(), 1, now);
    sqlite3_bind_int64(closeSession.get(), 2, now);
    bindText(closeSession.get(), 3, id);
    if (sqlite3_step(closeSession.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    Statement statement(impl_->db_,
                        "UPDATE issues SET deleted_at=?,updated_at=?,"
                        "tracked_milliseconds=tracked_milliseconds+CASE "
                        "WHEN timer_started_at IS NULL THEN 0 ELSE MAX(0,?-timer_started_at) END,"
                        "timer_started_at=NULL "
                        "WHERE id=? AND deleted_at IS NULL");
    sqlite3_bind_int64(statement.get(), 1, now);
    sqlite3_bind_int64(statement.get(), 2, now);
    sqlite3_bind_int64(statement.get(), 3, now);
    bindText(statement.get(), 4, id);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    if (sqlite3_changes(impl_->db_) != 1) {
        throw std::runtime_error("Issue does not exist");
    }
    refreshSearchDocument(impl_->db_, id);
    execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::restoreIssue(const std::string& id) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement statement(impl_->db_,
            "UPDATE issues SET deleted_at=NULL,updated_at=? "
            "WHERE id=? AND deleted_at IS NOT NULL");
        sqlite3_bind_int64(statement.get(), 1, nowMilliseconds());
        bindText(statement.get(), 2, id);
        if (sqlite3_step(statement.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        if (sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Deleted issue does not exist");
        }
        refreshSearchDocument(impl_->db_, id);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

bool IssueStore::permanentlyDeleteIssue(const std::string& id) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement deleted(impl_->db_,
            "SELECT 1 FROM issues WHERE id=? AND deleted_at IS NOT NULL");
        bindText(deleted.get(), 1, id);
        if (sqlite3_step(deleted.get()) != SQLITE_ROW) {
            throw std::runtime_error("Deleted issue does not exist");
        }
        queuePurge(impl_->db_, impl_->root_, "SELECT a.relative_path FROM attachments a JOIN timeline_entries t "
            "ON t.id=a.timeline_entry_id WHERE t.issue_id=?", id);
        Statement removeSearch(impl_->db_, "DELETE FROM issue_search WHERE issue_id=?");
        bindText(removeSearch.get(), 1, id);
        if (sqlite3_step(removeSearch.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        Statement removeSummary(impl_->db_, "DELETE FROM summary_drafts WHERE issue_id=?");
        bindText(removeSummary.get(), 1, id);
        if (sqlite3_step(removeSummary.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        Statement removeAttachments(impl_->db_,
            "DELETE FROM attachments WHERE timeline_entry_id IN("
            "SELECT id FROM timeline_entries WHERE issue_id=?)");
        bindText(removeAttachments.get(), 1, id);
        if (sqlite3_step(removeAttachments.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        Statement removeDrafts(impl_->db_,
            "DELETE FROM metadata WHERE key='timeline_draft.'||?1 "
            "OR key='details.'||?1 OR key IN ('return.progress.'||?1,'return.propose.'||?1,'return.complete.'||?1) OR key IN("
            "SELECT 'entry_edit.'||id FROM timeline_entries WHERE issue_id=?1)");
        bindText(removeDrafts.get(), 1, id);
        if (sqlite3_step(removeDrafts.get()) != SQLITE_DONE)
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        Statement removeTimeline(impl_->db_,
            "DELETE FROM timeline_entries WHERE issue_id=?");
        bindText(removeTimeline.get(), 1, id);
        if (sqlite3_step(removeTimeline.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        Statement removeTimeSessions(impl_->db_,
            "DELETE FROM issue_time_sessions WHERE issue_id=?");
        bindText(removeTimeSessions.get(), 1, id);
        if (sqlite3_step(removeTimeSessions.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        Statement removeIssue(impl_->db_,
            "DELETE FROM issues WHERE id=? AND deleted_at IS NOT NULL");
        bindText(removeIssue.get(), 1, id);
        if (sqlite3_step(removeIssue.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Deleted issue does not exist");
        }
        Statement retire(impl_->db_,
            "UPDATE api_write_receipts SET event_id='',record_id='',response='' WHERE event_id=?");
        bindText(retire.get(), 1, id);
        if (sqlite3_step(retire.get()) != SQLITE_DONE)
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        sqlite3_exec(impl_->db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
    return finishPurges(impl_->db_, impl_->root_);
}

std::int64_t IssueStore::dataVersion() const {
    Statement version(impl_->db_, "PRAGMA data_version");
    if (sqlite3_step(version.get()) != SQLITE_ROW) {
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
    return sqlite3_column_int64(version.get(), 0);
}

TimelineEntry IssueStore::createTimelineEntry(const std::string& issueId,
                                              std::string type,
                                              std::string contentMarkdown,
                                              const std::span<const AttachmentInput> attachments) {
    if (contentMarkdown.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("记录内容不能为空");
    }
    if (type.empty()) type = "note";
    const auto now = nowMilliseconds();
    TimelineEntry entry{createUuid(), issueId, std::move(type),
                        std::move(contentMarkdown), now, now, now, std::nullopt};
    std::vector<std::filesystem::path> written;
    execute(impl_->db_, "SAVEPOINT create_timeline_entry");
    try {
        insertTimelineRow(impl_->db_, entry);
        Statement touch(impl_->db_,
                        "UPDATE issues SET updated_at=? WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        for (const auto& attachment : attachments) {
            static_cast<void>(insertAttachment(
                impl_->db_, impl_->root_, issueId, entry.id, attachment, now, written));
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "RELEASE create_timeline_entry");
    } catch (...) {
        removeUncommittedFiles(written);
        execute(impl_->db_, "ROLLBACK TO create_timeline_entry; RELEASE create_timeline_entry");
        throw;
    }
    return entry;
}

int IssueStore::timelineCount(const std::string& issueId) const {
    Statement query(impl_->db_, "SELECT count(*) FROM timeline_entries WHERE issue_id=? "
                                "AND deleted_at IS NULL AND type<>'_description_attachment'");
    bindText(query.get(), 1, issueId);
    if (sqlite3_step(query.get()) != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return sqlite3_column_int(query.get(), 0);
}

std::vector<TimelineEntry> IssueStore::listTimelineEntries(
    const std::string& issueId, int limit, int offset) const {
    // Keep the attachment predicate on the join so an entry whose last file
    // was removed still appears. One statement gives records and files the same snapshot.
    Statement statement(impl_->db_,
        "SELECT t.id,t.issue_id,t.type,t.content_markdown,t.occurred_at,t.created_at,t.updated_at,"
        "t.deleted_at,a.id,a.timeline_entry_id,a.relative_path,a.original_name,a.mime_type,"
        "a.byte_size,a.sha256,a.created_at FROM ("
        // Page records before joining so a multi-file record cannot straddle two pages.
        "SELECT rowid AS seq,* FROM timeline_entries WHERE issue_id=? AND deleted_at IS NULL "
        "AND type<>'_description_attachment' ORDER BY occurred_at DESC,rowid DESC LIMIT ? OFFSET ?"
        ") t LEFT JOIN attachments a ON a.timeline_entry_id=t.id AND a.deleted_at IS NULL "
        "ORDER BY t.occurred_at DESC,t.seq DESC,a.created_at,a.id");
    bindText(statement.get(), 1, issueId);
    sqlite3_bind_int(statement.get(), 2, limit);
    sqlite3_bind_int(statement.get(), 3, offset);
    std::vector<TimelineEntry> result;
    int step;
    while ((step = sqlite3_step(statement.get())) == SQLITE_ROW) {
        if (result.empty() || result.back().id != columnText(statement.get(), 0))
            result.push_back(readTimelineEntry(statement.get()));
        if (sqlite3_column_type(statement.get(), 8) != SQLITE_NULL)
            result.back().attachments.push_back(readAttachment(statement.get(), 8));
    }
    if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return result;
}

void IssueStore::visitTimeline(const std::string& issueId, const std::string& type,
                               const std::function<void(const TimelineEntry&)>& visit) const {
    // Stream one joined record at a time. The visitor sees all its attachments, even
    // when only one filename matched. Do not materialize a full-history subquery.
    Statement query(impl_->db_,
        "SELECT t.id,t.issue_id,t.type,t.content_markdown,t.occurred_at,t.created_at,t.updated_at,"
        "t.deleted_at,a.id,a.timeline_entry_id,a.relative_path,a.original_name,a.mime_type,"
        "a.byte_size,a.sha256,a.created_at FROM timeline_entries t "
        "LEFT JOIN attachments a ON a.timeline_entry_id=t.id AND a.deleted_at IS NULL "
        "WHERE t.issue_id=?1 AND t.deleted_at IS NULL AND t.type<>'_description_attachment' "
        "AND (?2='' OR t.type=?2) ORDER BY t.occurred_at DESC,t.rowid DESC,a.created_at,a.id");
    auto* row = query.get();
    bindText(row, 1, issueId);
    bindText(row, 2, type);
    std::optional<TimelineEntry> current;
    int step;
    while ((step = sqlite3_step(row)) == SQLITE_ROW) {
        if (!current || current->id != columnText(row, 0)) {
            if (current) visit(*current);
            current = readTimelineEntry(row);
        }
        if (sqlite3_column_type(row, 8) != SQLITE_NULL)
            current->attachments.push_back(readAttachment(row, 8));
    }
    if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    if (current) visit(*current);
}

std::vector<TimelineEntry> IssueStore::previewTimeline(const std::string& issueId, bool progressOnly) const {
    Statement rows(impl_->db_,
        "SELECT t.id,t.issue_id,t.type,substr(t.content_markdown,1,240),t.occurred_at,t.created_at,t.updated_at,"
        "t.deleted_at FROM timeline_entries t JOIN issues i ON i.id=t.issue_id "
        "WHERE t.issue_id=?1 AND i.deleted_at IS NULL AND t.deleted_at IS NULL "
        "AND t.type<>'_description_attachment' AND (?2=0 OR t.type='progress') "
        "ORDER BY t.occurred_at DESC,t.rowid DESC LIMIT 5");
    bindText(rows.get(), 1, issueId);
    sqlite3_bind_int(rows.get(), 2, progressOnly);
    std::vector<TimelineEntry> result;
    int step;
    while ((step = sqlite3_step(rows.get())) == SQLITE_ROW) result.push_back(readTimelineEntry(rows.get()));
    if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return result;
}

std::vector<TimelineEntry> IssueStore::listDeletedTimelineEntries() const {
    Statement statement(impl_->db_,
        "SELECT t.id,t.issue_id,t.type,t.content_markdown,t.occurred_at,t.created_at,"
        "t.updated_at,t.deleted_at FROM timeline_entries t JOIN issues i "
        "ON i.id=t.issue_id WHERE t.deleted_at IS NOT NULL "
        "AND t.type<>'_description_attachment' AND i.deleted_at IS NULL "
        "ORDER BY t.deleted_at DESC,t.id");
    std::vector<TimelineEntry> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readTimelineEntry(statement.get()));
    }
    return result;
}

void IssueStore::updateTimelineEntry(const std::string& id, std::string type,
                                     std::string contentMarkdown,
                                     const std::int64_t occurredAt,
                                     const std::int64_t expectedUpdatedAt) {
    if (contentMarkdown.find_first_not_of(" \t\r\n") == std::string::npos) {
        throw std::invalid_argument("记录内容不能为空");
    }
    if (type.empty()) type = "note";
    if (occurredAt <= 0 || occurredAt > nowMilliseconds()) {
        throw std::invalid_argument("记录时间无效或晚于当前时间");
    }
    const auto issueId = issueIdForTimelineEntry(impl_->db_, id);
    const auto now = nowMilliseconds();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement statement(impl_->db_,
            "UPDATE timeline_entries SET type=?,content_markdown=?,occurred_at=?,updated_at=max(?,updated_at+1) "
            "WHERE id=? AND deleted_at IS NULL AND updated_at=?");
        bindText(statement.get(), 1, type);
        bindText(statement.get(), 2, contentMarkdown);
        sqlite3_bind_int64(statement.get(), 3, occurredAt);
        sqlite3_bind_int64(statement.get(), 4, now);
        bindText(statement.get(), 5, id);
        sqlite3_bind_int64(statement.get(), 6, expectedUpdatedAt);
        if (sqlite3_step(statement.get()) != SQLITE_DONE)
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        if (sqlite3_changes(impl_->db_) != 1)
            throw std::runtime_error("记录已变化或删除，草稿已保留。请复制修改内容并核对最新记录");
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE deleted_at IS NULL AND id=("
            "SELECT issue_id FROM timeline_entries WHERE id=?)");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, id);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        saveEntryDraft(id, {});
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::softDeleteTimelineEntry(const std::string& id) {
    const auto issueId = issueIdForTimelineEntry(impl_->db_, id);
    const auto now = nowMilliseconds();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement statement(impl_->db_,
            "UPDATE timeline_entries SET deleted_at=?,updated_at=max(?,updated_at+1) "
            "WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(statement.get(), 1, now);
        sqlite3_bind_int64(statement.get(), 2, now);
        bindText(statement.get(), 3, id);
        if (sqlite3_step(statement.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Timeline entry does not exist");
        }
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE deleted_at IS NULL AND id=("
            "SELECT issue_id FROM timeline_entries WHERE id=?)");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, id);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::restoreTimelineEntry(const std::string& id) {
    const auto issueId = issueIdForTimelineEntry(impl_->db_, id);
    const auto now = nowMilliseconds();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement restore(impl_->db_,
            "UPDATE timeline_entries SET deleted_at=NULL,updated_at=max(?,updated_at+1) "
            "WHERE id=? AND deleted_at IS NOT NULL AND issue_id IN("
            "SELECT id FROM issues WHERE deleted_at IS NULL)");
        sqlite3_bind_int64(restore.get(), 1, now);
        bindText(restore.get(), 2, id);
        if (sqlite3_step(restore.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Deleted timeline entry does not exist");
        }
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

bool IssueStore::permanentlyDeleteTimelineEntry(const std::string& id) {
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement owner(impl_->db_,
            "SELECT t.issue_id FROM timeline_entries t JOIN issues i ON i.id=t.issue_id "
            "WHERE t.id=? AND t.deleted_at IS NOT NULL AND i.deleted_at IS NULL");
        bindText(owner.get(), 1, id);
        if (sqlite3_step(owner.get()) != SQLITE_ROW) {
            throw std::runtime_error("Deleted timeline entry does not exist");
        }
        const auto issueId = columnText(owner.get(), 0);
        queuePurge(impl_->db_, impl_->root_, "SELECT relative_path FROM attachments WHERE timeline_entry_id=?", id);
        const auto now = nowMilliseconds();
        Statement removeAttachments(impl_->db_,
            "DELETE FROM attachments WHERE timeline_entry_id=?");
        bindText(removeAttachments.get(), 1, id);
        if (sqlite3_step(removeAttachments.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        saveEntryDraft(id, {});
        Statement removeEntry(impl_->db_,
            "DELETE FROM timeline_entries WHERE id=? AND deleted_at IS NOT NULL");
        bindText(removeEntry.get(), 1, id);
        if (sqlite3_step(removeEntry.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Deleted timeline entry does not exist");
        }
        Statement retire(impl_->db_,
            "UPDATE api_write_receipts SET event_id='',record_id='',response='' WHERE record_id=?");
        bindText(retire.get(), 1, id);
        if (sqlite3_step(retire.get()) != SQLITE_DONE)
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        sqlite3_exec(impl_->db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
    return finishPurges(impl_->db_, impl_->root_);
}

std::unordered_map<std::string, std::string> IssueStore::currentProgressByIssue() const {
    Statement rows(impl_->db_,
        "SELECT i.id,t.content_markdown FROM issues i JOIN timeline_entries t ON t.rowid=("
        "SELECT p.rowid FROM timeline_entries p WHERE p.issue_id=i.id "
        "AND p.type='progress' AND p.deleted_at IS NULL "
        "ORDER BY p.occurred_at DESC,p.rowid DESC LIMIT 1) WHERE i.deleted_at IS NULL");
    std::unordered_map<std::string, std::string> progress;
    int step;
    while ((step = sqlite3_step(rows.get())) == SQLITE_ROW)
        progress.emplace(columnText(rows.get(), 0), columnText(rows.get(), 1));
    if (step != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return progress;
}

std::string IssueStore::currentProgress(const std::string& issueId) const {
    Statement statement(impl_->db_,
        "SELECT content_markdown FROM timeline_entries "
        "WHERE issue_id=? AND type='progress' AND deleted_at IS NULL "
        "ORDER BY occurred_at DESC,rowid DESC LIMIT 1");
    bindText(statement.get(), 1, issueId);
    return sqlite3_step(statement.get()) == SQLITE_ROW
               ? columnText(statement.get(), 0)
               : std::string{};
}

Attachment IssueStore::addAttachment(
    const std::string& timelineEntryId, const std::string& originalName,
    const std::string& mimeType, const std::string& sha256,
    const std::span<const unsigned char> content) {
    const auto now = nowMilliseconds();
    std::vector<std::filesystem::path> written;
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        std::string issueId;
        {
            Statement owner(impl_->db_,
                "SELECT issue_id FROM timeline_entries WHERE id=? AND deleted_at IS NULL");
            bindText(owner.get(), 1, timelineEntryId);
            if (sqlite3_step(owner.get()) != SQLITE_ROW) {
                throw std::runtime_error("Timeline entry does not exist");
            }
            issueId = columnText(owner.get(), 0);
        }
        auto attachment = insertAttachment(impl_->db_, impl_->root_, issueId, timelineEntryId,
            {originalName, mimeType, sha256, content}, now, written);
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE deleted_at IS NULL AND id=?");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
        return attachment;
    } catch (...) {
        removeUncommittedFiles(written);
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

std::vector<Attachment> IssueStore::listAttachments(
    const std::string& timelineEntryId) const {
    Statement statement(impl_->db_,
        "SELECT id,timeline_entry_id,relative_path,original_name,mime_type,"
        "byte_size,sha256,created_at FROM attachments "
        "WHERE timeline_entry_id=? AND deleted_at IS NULL ORDER BY created_at,id");
    bindText(statement.get(), 1, timelineEntryId);
    std::vector<Attachment> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readAttachment(statement.get()));
    }
    return result;
}

std::vector<Attachment> IssueStore::listDescriptionAttachments(
    const std::string& issueId) const {
    Statement statement(impl_->db_,
        "SELECT a.id,a.timeline_entry_id,a.relative_path,a.original_name,a.mime_type,"
        "a.byte_size,a.sha256,a.created_at FROM attachments a JOIN timeline_entries t "
        "ON t.id=a.timeline_entry_id WHERE t.issue_id=? AND t.type='_description_attachment' "
        "AND t.deleted_at IS NULL AND a.deleted_at IS NULL ORDER BY a.created_at,a.id");
    bindText(statement.get(), 1, issueId);
    std::vector<Attachment> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        result.push_back(readAttachment(statement.get()));
    }
    return result;
}

void IssueStore::renameAttachment(const std::string& id,
                                  std::string displayName) {
    if (displayName.empty()) throw std::invalid_argument("附件显示名称不能为空");
    if (displayName.size() > 512 || std::any_of(
            displayName.begin(), displayName.end(), [](const char value) {
                return static_cast<unsigned char>(value) < 32;
            })) {
        throw std::invalid_argument("附件显示名称无效");
    }

    Statement owner(impl_->db_,
        "SELECT t.issue_id FROM attachments a JOIN timeline_entries t "
        "ON t.id=a.timeline_entry_id WHERE a.id=? AND a.deleted_at IS NULL");
    bindText(owner.get(), 1, id);
    if (sqlite3_step(owner.get()) != SQLITE_ROW) {
        throw std::runtime_error("Attachment does not exist");
    }
    const auto issueId = columnText(owner.get(), 0);
    const auto now = nowMilliseconds();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement rename(impl_->db_,
            "UPDATE attachments SET original_name=? WHERE id=? AND deleted_at IS NULL");
        bindText(rename.get(), 1, displayName);
        bindText(rename.get(), 2, id);
        if (sqlite3_step(rename.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Attachment does not exist");
        }
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

void IssueStore::softDeleteAttachment(const std::string& id) {
    Statement owner(impl_->db_,
        "SELECT t.issue_id FROM attachments a JOIN timeline_entries t "
        "ON t.id=a.timeline_entry_id WHERE a.id=? AND a.deleted_at IS NULL");
    bindText(owner.get(), 1, id);
    if (sqlite3_step(owner.get()) != SQLITE_ROW) {
        throw std::runtime_error("Attachment does not exist");
    }
    const auto issueId = columnText(owner.get(), 0);
    const auto now = nowMilliseconds();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement statement(impl_->db_,
            "UPDATE attachments SET deleted_at=? WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(statement.get(), 1, now);
        bindText(statement.get(), 2, id);
        if (sqlite3_step(statement.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Attachment does not exist");
        }
        Statement touch(impl_->db_,
            "UPDATE issues SET updated_at=? WHERE id=? AND deleted_at IS NULL");
        sqlite3_bind_int64(touch.get(), 1, now);
        bindText(touch.get(), 2, issueId);
        if (sqlite3_step(touch.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

std::unordered_map<std::string, std::string> IssueStore::entryDrafts() const {
    std::unordered_map<std::string, std::string> result;
    Statement query(impl_->db_, "SELECT substr(key,length('entry_edit.')+1),value FROM metadata WHERE key GLOB 'entry_edit.*'");
    int status;
    while ((status = sqlite3_step(query.get())) == SQLITE_ROW)
        result.emplace(columnText(query.get(), 0), columnText(query.get(), 1));
    if (status != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    return result;
}

void IssueStore::saveEntryDraft(const std::string& entryId, const std::string& json) {
    Statement write(impl_->db_, json.empty()
        ? "DELETE FROM metadata WHERE key='entry_edit.'||?1"
        : "INSERT OR REPLACE INTO metadata(key,value) SELECT 'entry_edit.'||id,?2 "
          "FROM timeline_entries WHERE id=?1");
    bindText(write.get(), 1, entryId);
    if (!json.empty()) bindText(write.get(), 2, json);
    if (sqlite3_step(write.get()) != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
}

std::optional<std::string> IssueStore::workspaceValue(
    const std::string& key) const {
    Statement statement(impl_->db_, "SELECT value FROM metadata WHERE key=?");
    bindText(statement.get(), 1, key);
    if (sqlite3_step(statement.get()) == SQLITE_ROW) {
        return columnText(statement.get(), 0);
    }
    return std::nullopt;
}

bool IssueStore::saveDraftBatch(const std::unordered_map<std::string, std::string>& drafts,
                                DraftWrite mode) {
    if (drafts.empty()) return true;
    if (mode == DraftWrite::Try) {
        // The UI timer must not wait for another writer. Restore the normal
        // timeout immediately after acquiring (or failing to acquire) the lock.
        sqlite3_busy_timeout(impl_->db_, 0);
        const int rc = sqlite3_exec(impl_->db_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
        sqlite3_busy_timeout(impl_->db_, kBusyTimeoutMs);
        if (rc == SQLITE_BUSY) return false;
        if (rc != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    } else {
        execute(impl_->db_, "BEGIN IMMEDIATE");
    }
    try {
        constexpr std::string_view entry = "entry_edit.";
        for (const auto& [key, value] : drafts) {
            if (key.starts_with(entry)) saveEntryDraft(key.substr(entry.size()), value);
            else setWorkspaceValue(key, value);
        }
        execute(impl_->db_, "COMMIT");
        return true;
    } catch (...) {
        sqlite3_exec(impl_->db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}

void IssueStore::setWorkspaceValue(const std::string& key,
                                   const std::string& value) {
    Statement statement(impl_->db_,
        "INSERT INTO metadata(key,value) VALUES(?,?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    bindText(statement.get(), 1, key);
    bindText(statement.get(), 2, value);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(impl_->db_));
    }
}

std::optional<std::string> IssueStore::activeFormTemplateJson() const {
    Statement statement(impl_->db_,
        "SELECT content_json FROM form_template_versions WHERE is_active=1 LIMIT 1");
    if (sqlite3_step(statement.get()) == SQLITE_ROW) {
        return columnText(statement.get(), 0);
    }
    return std::nullopt;
}

void IssueStore::publishFormTemplate(const std::string& templateId,
                                     const int version,
                                     const std::string& contentJson) {
    if (templateId.empty() || version < 1 || contentJson.empty()) {
        throw std::invalid_argument("Invalid form template version");
    }
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        execute(impl_->db_, "UPDATE form_template_versions SET is_active=0 "
                            "WHERE is_active=1");
        Statement insert(impl_->db_,
            "INSERT INTO form_template_versions(template_id,version,content_json,"
            "created_at,is_active) VALUES(?,?,?,?,1)");
        bindText(insert.get(), 1, templateId);
        sqlite3_bind_int(insert.get(), 2, version);
        bindText(insert.get(), 3, contentJson);
        sqlite3_bind_int64(insert.get(), 4, nowMilliseconds());
        if (sqlite3_step(insert.get()) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(impl_->db_));
        }
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
}

std::optional<SummaryDraft> IssueStore::findSummaryDraft(
    const std::string& issueId) const {
    Statement statement(impl_->db_,
        "SELECT id,issue_id,content_markdown,created_at,updated_at "
        "FROM summary_drafts WHERE issue_id=?");
    bindText(statement.get(), 1, issueId);
    if (sqlite3_step(statement.get()) != SQLITE_ROW) return std::nullopt;
    SummaryDraft draft;
    draft.id = columnText(statement.get(), 0);
    draft.issueId = columnText(statement.get(), 1);
    draft.contentMarkdown = columnText(statement.get(), 2);
    draft.createdAt = sqlite3_column_int64(statement.get(), 3);
    draft.updatedAt = sqlite3_column_int64(statement.get(), 4);
    return draft;
}

SummaryDraft IssueStore::saveSummaryDraft(const std::string& issueId,
                                          const std::string& contentMarkdown) {
    if (contentMarkdown.empty()) throw std::invalid_argument("总结内容不能为空");
    const auto now = nowMilliseconds();
    execute(impl_->db_, "BEGIN IMMEDIATE");
    try {
        Statement statement(impl_->db_,
            "INSERT INTO summary_drafts(id,issue_id,content_markdown,created_at,updated_at) "
            "SELECT ?,?,?,?,? WHERE EXISTS(SELECT 1 FROM issues WHERE id=? "
            "AND deleted_at IS NULL) ON CONFLICT(issue_id) DO UPDATE SET "
            "content_markdown=excluded.content_markdown,updated_at=excluded.updated_at");
        bindText(statement.get(), 1, createUuid());
        bindText(statement.get(), 2, issueId);
        bindText(statement.get(), 3, contentMarkdown);
        sqlite3_bind_int64(statement.get(), 4, now);
        sqlite3_bind_int64(statement.get(), 5, now);
        bindText(statement.get(), 6, issueId);
        if (sqlite3_step(statement.get()) != SQLITE_DONE ||
            sqlite3_changes(impl_->db_) != 1) {
            throw std::runtime_error("Issue does not exist");
        }
        refreshSearchDocument(impl_->db_, issueId);
        execute(impl_->db_, "COMMIT");
    } catch (...) {
        execute(impl_->db_, "ROLLBACK");
        throw;
    }
    const auto saved = findSummaryDraft(issueId);
    if (!saved) throw std::runtime_error("Cannot reload saved summary");
    return *saved;
}

WorkspaceVerification IssueStore::verifyWorkspace() const {
    return verifyWorkspaceFiles(impl_->root_);
}

std::filesystem::path IssueStore::createBackup(
    const std::filesystem::path& destinationRoot) const {
    if (destinationRoot.empty()) throw std::invalid_argument("备份位置不能为空");
    if (pathIsWithin(destinationRoot, impl_->root_ / "attachments")) {
        throw std::invalid_argument("备份位置不能位于工作区附件目录中");
    }
    std::filesystem::create_directories(destinationRoot);
    const auto suffix = createUuid();
    const auto target = destinationRoot /
        ("IssueTraceBackup-" + backupTimestamp() + "-" + suffix.substr(0, 8));
    const auto temporary = destinationRoot / (".issuetrace-backup-" + suffix);
    if (std::filesystem::exists(target) || std::filesystem::exists(temporary)) {
        throw std::runtime_error("备份目录已存在");
    }
    bool copyFallbackCreatedTarget = false;
    try {
        std::filesystem::create_directories(temporary);
        backupDatabase(impl_->db_, temporary / "issuetrace.db");
        copyTree(impl_->root_ / "attachments", temporary / "attachments");
        std::filesystem::copy_file(
            impl_->root_ / "workspace.json", temporary / "workspace.json");
        const auto verification = verifyWorkspaceFiles(temporary);
        if (!verification.ok) {
            throw std::runtime_error("备份验证失败：" + verification.errors.front());
        }
        std::ofstream manifest(temporary / "backup.json", std::ios::trunc);
        manifest << "{\n"
                 << "  \"formatVersion\": 1,\n"
                 << "  \"application\": \"IssueTrace\",\n"
                 << "  \"createdAt\": " << nowMilliseconds() << ",\n"
                 << "  \"issues\": " << verification.issueCount << ",\n"
                 << "  \"timelineEntries\": " << verification.timelineCount << ",\n"
                 << "  \"attachments\": " << verification.attachmentCount << "\n"
                 << "}\n";
        if (!manifest) throw std::runtime_error("无法写入备份清单");
        manifest.close();
        std::error_code renameError;
        for (int attempt = 0; attempt < 10; ++attempt) {
            std::filesystem::rename(temporary, target, renameError);
            if (!renameError) break;
            if (std::filesystem::exists(target)) {
                throw std::runtime_error("备份目标目录意外存在");
            }
            std::this_thread::sleep_for(
                std::chrono::milliseconds(50 * (attempt + 1)));
        }
        if (renameError) {
            // Windows Defender and file indexers can briefly retain a handle
            // after SQLite verification. Publishing by verified copy avoids
            // making a transient directory-rename lock fatal to an upgrade.
            std::filesystem::create_directories(target);
            copyFallbackCreatedTarget = true;
            copyTree(temporary, target);
            const auto published = verifyBackup(target);
            if (!published.ok) {
                throw std::runtime_error("备份复制发布验证失败：" +
                    (published.errors.empty() ? std::string("未知错误")
                                              : published.errors.front()));
            }
            std::error_code ignored;
            std::filesystem::remove_all(temporary, ignored);
        }
        return target;
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove_all(temporary, ignored);
        if (copyFallbackCreatedTarget) {
            std::filesystem::remove_all(target, ignored);
        }
        throw;
    }
}

WorkspaceVerification IssueStore::verifyBackup(
    const std::filesystem::path& backupRoot) {
    auto result = verifyWorkspaceFiles(backupRoot);
    const auto manifestPath = backupRoot / "backup.json";
    if (!std::filesystem::is_regular_file(manifestPath)) {
        result.errors.push_back("缺少 backup.json");
        result.ok = false;
    } else {
        std::ifstream manifest(manifestPath);
        const std::string content((std::istreambuf_iterator<char>(manifest)),
                                  std::istreambuf_iterator<char>());
        if (!manifest || content.find("\"application\": \"IssueTrace\"") ==
                             std::string::npos ||
            content.find("\"formatVersion\": 1") == std::string::npos) {
            result.errors.push_back("backup.json 不是受支持的 IssueTrace 备份清单");
            result.ok = false;
        }
    }
    return result;
}

std::optional<std::filesystem::path> IssueStore::restoreBackup(
    const std::filesystem::path& backupRoot, const std::filesystem::path& workspaceRoot,
    bool preserveCurrent) {
    if (backupRoot.empty() || workspaceRoot.empty()) {
        throw std::invalid_argument("备份或工作区位置不能为空");
    }
    std::filesystem::create_directories(workspaceRoot);
    const WorkspaceLease lease(workspaceRoot, true);
    requireNoInterruptedRestore(workspaceRoot);
    const auto verification = verifyBackup(backupRoot);
    if (!verification.ok) {
        throw std::runtime_error("备份不可恢复：" + verification.errors.front());
    }
    std::optional<std::filesystem::path> safetyBackup;
    if (preserveCurrent && std::filesystem::is_regular_file(workspaceRoot / "issuetrace.db")) {
        IssueStore current(std::make_unique<Impl>(workspaceRoot, true));
        safetyBackup = current.createBackup(workspaceRoot / "backups");
    }
    std::filesystem::create_directories(workspaceRoot / "exports");
    const auto suffix = createUuid();
    const auto staging = workspaceRoot / (".issuetrace-restore-" + suffix);
    const auto rollback = workspaceRoot / "backups" /
                          (restoreRollbackPrefix + suffix);
    const auto retired = workspaceRoot / "backups" / (".restore-cleanup-" + suffix);
    struct RestoreFile {
        std::filesystem::path name;
        bool hasReplacement;
        bool moved{};
        bool installed{};
    };
    std::array<RestoreFile, 5> files{{
        {"issuetrace.db", true}, {"issuetrace.db-wal", false},
        {"issuetrace.db-shm", false}, {"workspace.json", true}, {"attachments", true},
    }};
    try {
        std::filesystem::create_directories(staging);
        std::filesystem::copy_file(backupRoot / "issuetrace.db",
                                   staging / "issuetrace.db");
        std::filesystem::copy_file(backupRoot / "workspace.json",
                                   staging / "workspace.json");
        copyTree(backupRoot / "attachments", staging / "attachments");
        const auto staged = verifyWorkspaceFiles(staging);
        if (!staged.ok) {
            throw std::runtime_error("恢复暂存验证失败：" + staged.errors.front());
        }

        std::filesystem::create_directories(rollback);
        for (auto& file : files) {
            const auto source = workspaceRoot / file.name;
            if (!std::filesystem::exists(std::filesystem::symlink_status(source))) continue;
            std::filesystem::rename(source, rollback / file.name);
            file.moved = true;
        }
        for (auto& file : files) {
            if (!file.hasReplacement) continue;
            std::filesystem::rename(staging / file.name, workspaceRoot / file.name);
            file.installed = true;
        }
        std::filesystem::rename(rollback, retired);
    } catch (...) {
        bool rollbackFailed = false;
        for (auto it = files.rbegin(); it != files.rend(); ++it) {
            const auto live = workspaceRoot / it->name;
            std::error_code error;
            if (it->installed) std::filesystem::rename(live, staging / it->name, error);
            if (!error && it->moved) std::filesystem::rename(rollback / it->name, live, error);
            rollbackFailed |= static_cast<bool>(error);
        }
        if (rollbackFailed) {
            std::throw_with_nested(std::runtime_error(
                "自动回滚未完成，恢复文件保存在 " + pathUtf8(rollback)));
        }
        std::error_code ignored;
        std::filesystem::remove_all(staging, ignored);
        std::filesystem::remove_all(rollback, ignored);
        throw;
    }
    std::error_code ignored;
    std::filesystem::remove_all(staging, ignored);
    std::filesystem::remove_all(retired, ignored);
    return safetyBackup;
}

}  // namespace issuetrace
