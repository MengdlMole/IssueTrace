#include "event_service.hpp"

#include <QCryptographicHash>
#include <QSet>
#include <QStringList>

namespace event_service {

namespace {
// The caller keeps image.bytes alive until the synchronous store operation finishes.
issuetrace::AttachmentInput attachment(const DescriptionImage& image) {
    if (image.bytes.isEmpty() || !image.mime.startsWith(QStringLiteral("image/")))
        throw std::invalid_argument("事件描述图片无效或为空");
    return {image.name.toStdString(), image.mime.toStdString(),
        QCryptographicHash::hash(image.bytes, QCryptographicHash::Sha256).toHex().toStdString(),
        {reinterpret_cast<const unsigned char*>(image.bytes.constData()),
         static_cast<std::size_t>(image.bytes.size())}};
}
}

std::string normalizedTags(QString value) {
    value.replace(QChar(0xff0c), QChar(','));
    QStringList result;
    QSet<QString> seen;
    for (const auto& part : value.split(',', Qt::SkipEmptyParts)) {
        const auto tag = part.trimmed();
        if (!tag.isEmpty() && !seen.contains(tag)) {
            result.push_back(tag);
            seen.insert(tag);
        }
    }
    return result.join(QStringLiteral(",")).toUtf8().toStdString();
}

std::string normalizedGroup(const QString& value) {
    QStringList result;
    for (const auto& part : value.split('/', Qt::SkipEmptyParts)) {
        const auto level = part.trimmed();
        if (!level.isEmpty()) result.push_back(level);
    }
    return result.join(QStringLiteral("/")).toUtf8().toStdString();
}

issuetrace::StoredIssue create(issuetrace::IssueStore& store, const NewEvent& input,
                              std::span<const DescriptionImage> images, bool consumeQuickDraft) {
    issuetrace::IssueDraft draft;
    draft.title = input.title.trimmed().toStdString();
    draft.reporter = input.reporter.trimmed().toStdString();
    draft.description = input.description.toStdString();
    draft.group = normalizedGroup(input.group);
    draft.tags = normalizedTags(input.tags);
    draft.assignee = input.owner.trimmed().toStdString();
    draft.version = input.version.trimmed().toStdString();
    draft.service = input.service.trimmed().toStdString();
    draft.ticket = input.ticket.trimmed().toStdString();
    const auto priority = input.priority.trimmed();
    if (!priority.isEmpty()) draft.priority = priority.toStdString();
    if (draft.priority != "normal" && draft.priority != "low" &&
        draft.priority != "high" && draft.priority != "urgent")
        throw std::invalid_argument("优先级必须是 low、normal、high 或 urgent");
    std::vector<issuetrace::AttachmentInput> attachments;
    attachments.reserve(images.size());
    for (const auto& image : images) attachments.push_back(attachment(image));
    return store.createIssue(std::move(draft), attachments, consumeQuickDraft);
}

void addDescriptionImage(issuetrace::IssueStore& store, const std::string& id, const DescriptionImage& image) {
    const auto file = attachment(image);
    static_cast<void>(store.createTimelineEntry(id, "_description_attachment", "事件描述图片", {&file, 1}));
}

}  // namespace event_service
