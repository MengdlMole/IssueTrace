#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace issuetrace {

struct IdempotencyConflict final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct WriteReceipt {
    std::string eventId;
    std::string recordId;
    std::string response;
};

struct StoredIssue {
    bool operator==(const StoredIssue&) const = default;
    [[nodiscard]] std::int64_t trackedAt(std::int64_t asOf) const {
        return trackedMilliseconds + (timerStartedAt && asOf > *timerStartedAt ? asOf - *timerStartedAt : 0);
    }
    std::string id;
    std::string title;
    std::string originalProblem;
    std::string reporter;
    std::string assignee;
    std::string service;
    std::string version;
    std::string ticket;
    std::string status{"pending"};
    std::string priority{"normal"};
    std::string groupName;
    std::string tags;
    std::string conclusion;
    std::optional<std::int64_t> resolvedAt;
    std::int64_t createdAt{};
    std::int64_t updatedAt{};
    std::int64_t statusChangedAt{};
    std::optional<std::int64_t> remindAt;
    std::int64_t trackedMilliseconds{};
    std::optional<std::int64_t> timerStartedAt;
    std::optional<std::int64_t> deletedAt;
    std::optional<std::int64_t> relayEventId;
    std::string searchExcerpt;
};

struct QuickDraftImage {
    std::string id, name, mime, bytes;
};

struct IssueDraft {
    std::string title, reporter, description, group, tags;
    std::string assignee, version, service, ticket;
    std::string priority{"normal"};
};

struct Attachment {
    std::string id;
    std::string timelineEntryId;
    std::string relativePath;
    std::string originalName;
    std::string mimeType;
    std::int64_t byteSize{};
    std::string sha256;
    std::int64_t createdAt{};
};

struct TimelineEntry {
    std::string id;
    std::string issueId;
    std::string type{"note"};
    std::string contentMarkdown;
    std::int64_t occurredAt{};
    std::int64_t createdAt{};
    std::int64_t updatedAt{};
    std::optional<std::int64_t> deletedAt;
    // Populated by listTimelineEntries, omitted for previews and trash.
    std::vector<Attachment> attachments{};
};

struct IssueTimeSession {
    std::string id;
    std::string issueId;
    std::int64_t startedAt{};
    std::optional<std::int64_t> endedAt;
    std::int64_t createdAt{};
    std::int64_t updatedAt{};
};

struct AttachmentInput {
    std::string name;
    std::string mimeType;
    std::string sha256;
    std::span<const unsigned char> bytes;
};

struct IssueQuery {
    std::string text;
    std::string status;
    std::string service;
    std::string assignee;
    std::string sort{"updated_desc"};
    int staleDays{};
    std::string priority;
    std::string tag;
    std::string progress;
    std::string titleText;
    int minimumTrackedMinutes{};
    int maximumTrackedMinutes{};
    std::string groupPath;
    std::string version;
    std::string ticket;
    std::string reporter;
    std::vector<std::string> terms;
    std::string scope;
    std::string quickView;
    std::optional<bool> hasConclusion;
    std::int64_t since{}, until{};
    bool createdRange{}, exactFields{};
    bool operator==(const IssueQuery&) const = default;
};

struct SummaryDraft {
    std::string id;
    std::string issueId;
    std::string contentMarkdown;
    std::int64_t createdAt{};
    std::int64_t updatedAt{};
};

struct RelayLink {
    std::string instanceId;
    std::int64_t eventId{}, revision{};
};

struct LocalRelayIssue {
    std::string issueId;
    std::int64_t revision{};
    bool deleted{};
};

struct RelayInboxState {
    LocalRelayIssue link;
    bool progress{}, handoff{}, closure{};
};

struct RelayImportResult {
    std::string issueId;
    std::int64_t revision{};
    bool created{}, appended{};
};

struct WorkspaceVerification {
    bool ok{};
    std::int64_t issueCount{};
    std::int64_t timelineCount{};
    std::int64_t attachmentCount{};
    std::vector<std::string> errors;
};

class IssueStore final {
public:
    explicit IssueStore(const std::filesystem::path& workspaceRoot);
    ~IssueStore();
    IssueStore(IssueStore&&) noexcept;
    IssueStore& operator=(IssueStore&&) noexcept;
    IssueStore(const IssueStore&) = delete;
    IssueStore& operator=(const IssueStore&) = delete;

    [[nodiscard]] const std::filesystem::path& workspaceRoot() const;
    [[nodiscard]] std::int64_t dataVersion() const;
    // The callback must write through this store and must not create external files.
    [[nodiscard]] std::optional<std::string> replayableWrite(const std::string& key,
        const std::string& fingerprint, const std::function<WriteReceipt()>& write);
    [[nodiscard]] StoredIssue createIssue(std::string title,
                                          std::string reporter = {});
    [[nodiscard]] StoredIssue createIssue(IssueDraft draft,
        std::span<const AttachmentInput> descriptionImages = {}, bool consumeQuickDraft = false);
    void addQuickImage(const QuickDraftImage& image);
    [[nodiscard]] std::vector<QuickDraftImage> quickImages() const;
    void removeQuickImage(const std::string& id);
    void discardQuickDraft();
    [[nodiscard]] RelayImportResult importRelay(const RelayLink& source, IssueDraft draft,
        std::string note, std::span<const AttachmentInput> files);
    [[nodiscard]] std::optional<LocalRelayIssue> localRelayIssue(
        const std::string& instance, std::int64_t eventId) const;
    [[nodiscard]] std::unordered_map<std::int64_t, RelayInboxState> relayInboxStates(
        const std::string& instance, std::span<const std::int64_t> eventIds) const;
    [[nodiscard]] std::optional<RelayLink> relayLink(const std::string& issueId) const;
    [[nodiscard]] std::vector<StoredIssue> listIssues() const;
    [[nodiscard]] std::vector<StoredIssue> listDeletedIssues() const;
    [[nodiscard]] std::vector<StoredIssue> searchIssues(
        const IssueQuery& query) const;
    [[nodiscard]] static std::vector<StoredIssue> searchReadOnly(
        const std::filesystem::path& workspace, const IssueQuery& query);
    [[nodiscard]] std::optional<StoredIssue> findIssue(
        const std::string& id) const;
    void updateIssue(const StoredIssue& issue, const StoredIssue* expected = nullptr,
                     bool clearDetailsDraft = false);
    void renameIssueGroupPrefix(const std::string& sourcePrefix,
                                const std::string& destinationPrefix,
                                const std::optional<std::string>& groupOrder = std::nullopt);
    void setIssueReminder(const std::string& id,
                          std::optional<std::int64_t> remindAt);
    void setIssueTrackedMilliseconds(const std::string& id,
                                     std::int64_t trackedMilliseconds);
    void startIssueTimer(const std::string& id, bool pauseOthers = false);
    void pauseIssueTimer(const std::string& id);
    [[nodiscard]] IssueTimeSession createIssueTimeSession(
        const std::string& issueId, std::int64_t startedAt,
        std::int64_t endedAt);
    void updateIssueTimeSession(const std::string& sessionId,
                                std::int64_t startedAt,
                                std::int64_t endedAt);
    void deleteIssueTimeSession(const std::string& sessionId);
    [[nodiscard]] std::vector<IssueTimeSession> listIssueTimeSessions(
        const std::string& issueId) const;
    [[nodiscard]] std::vector<IssueTimeSession> listTimeSessions(
        std::int64_t rangeStart, std::int64_t rangeEnd) const;
    [[nodiscard]] std::vector<std::string> distinctServices() const;
    [[nodiscard]] std::vector<std::string> distinctVersions() const;
    [[nodiscard]] std::vector<std::string> distinctReporters() const;
    [[nodiscard]] std::vector<std::string> distinctAssignees() const;
    [[nodiscard]] std::vector<std::string> distinctGroups() const;
    void softDeleteIssue(const std::string& id);
    void restoreIssue(const std::string& id);
    bool permanentlyDeleteIssue(const std::string& id);
    [[nodiscard]] TimelineEntry createTimelineEntry(
        const std::string& issueId, std::string type, std::string contentMarkdown,
        std::span<const AttachmentInput> attachments = {});
    [[nodiscard]] std::vector<TimelineEntry> listTimelineEntries(
        const std::string& issueId, int limit = -1, int offset = 0) const;
    void visitTimeline(const std::string& issueId, const std::string& type,
                       const std::function<void(const TimelineEntry&)>& visit) const;
    [[nodiscard]] int timelineCount(const std::string& issueId) const;
    [[nodiscard]] std::vector<TimelineEntry> previewTimeline(const std::string& issueId, bool progressOnly) const;
    [[nodiscard]] std::vector<TimelineEntry> listDeletedTimelineEntries() const;
    void updateTimelineEntry(const std::string& id, std::string type,
                             std::string contentMarkdown,
                             std::int64_t occurredAt, std::int64_t expectedUpdatedAt);
    void softDeleteTimelineEntry(const std::string& id);
    void restoreTimelineEntry(const std::string& id);
    bool permanentlyDeleteTimelineEntry(const std::string& id);
    [[nodiscard]] std::string currentProgress(const std::string& issueId) const;
    [[nodiscard]] std::unordered_map<std::string, std::string> currentProgressByIssue() const;
    [[nodiscard]] Attachment addAttachment(
        const std::string& timelineEntryId, const std::string& originalName,
        const std::string& mimeType, const std::string& sha256,
        std::span<const unsigned char> content);
    [[nodiscard]] std::vector<Attachment> listAttachments(
        const std::string& timelineEntryId) const;
    [[nodiscard]] std::vector<Attachment> listDescriptionAttachments(
        const std::string& issueId) const;
    void renameAttachment(const std::string& id, std::string displayName);
    void softDeleteAttachment(const std::string& id);
    [[nodiscard]] std::unordered_map<std::string, std::string> entryDrafts() const;
    void saveEntryDraft(const std::string& entryId, const std::string& json);
    [[nodiscard]] std::optional<std::string> workspaceValue(
        const std::string& key) const;
    enum class DraftWrite { Wait, Try };
    // Try returns false only when another writer owns the database.
    [[nodiscard]] bool saveDraftBatch(const std::unordered_map<std::string, std::string>& drafts,
                                      DraftWrite mode = DraftWrite::Wait);
    void setWorkspaceValue(const std::string& key, const std::string& value);
    [[nodiscard]] std::optional<std::string> activeFormTemplateJson() const;
    void publishFormTemplate(const std::string& templateId, int version,
                             const std::string& contentJson);
    [[nodiscard]] std::optional<SummaryDraft> findSummaryDraft(
        const std::string& issueId) const;
    [[nodiscard]] SummaryDraft saveSummaryDraft(
        const std::string& issueId, const std::string& contentMarkdown);
    [[nodiscard]] WorkspaceVerification verifyWorkspace() const;
    [[nodiscard]] std::filesystem::path createBackup(
        const std::filesystem::path& destinationRoot) const;

    [[nodiscard]] static WorkspaceVerification verifyBackup(
        const std::filesystem::path& backupRoot);
    static std::optional<std::filesystem::path> restoreBackup(
        const std::filesystem::path& backupRoot,
        const std::filesystem::path& workspaceRoot,
        bool preserveCurrent = false);

private:
    class Impl;
    explicit IssueStore(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace issuetrace
