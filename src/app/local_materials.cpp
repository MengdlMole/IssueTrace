#include "local_materials.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <stdexcept>

namespace local_materials {
namespace {

QString utf8(const std::string& text) { return QString::fromStdString(text); }

QString safeName(QString value, const QString& fallback) {
    value.replace(QRegularExpression(QStringLiteral("[\\x00-\\x1f<>:\"/\\\\|?*]")),
                  QStringLiteral("_"));
    value = value.trimmed().left(44);
    while (value.endsWith(u'.') || value.endsWith(u' ')) value.chop(1);
    return value.isEmpty() ? fallback : value;
}

QString escapeLabel(QString label) {
    label.replace(u'\\', QStringLiteral("\\\\"));
    label.replace(u'[', QStringLiteral("\\["));
    label.replace(u']', QStringLiteral("\\]"));
    label.replace(QRegularExpression(QStringLiteral("[\\r\\n]")), QStringLiteral(" "));
    return label;
}

void saveText(const QString& path, const QString& body) {
    QFile file(path);
    const auto bytes = body.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush()) {
        throw std::runtime_error("无法写入归档文档");
    }
}

QString attachmentPath(const issuetrace::IssueStore& store, const issuetrace::Attachment& attachment) {
    const QDir workspace(QString::fromStdU16String(store.workspaceRoot().u16string()));
    const auto relativeSource = utf8(attachment.relativePath);
    static const QRegularExpression storagePath(
        QStringLiteral("^attachments/[a-zA-Z0-9-]+/[a-zA-Z0-9-]+(?:\\.[a-zA-Z0-9]+)?$"));
    static const QRegularExpression storageId(QStringLiteral("^[a-zA-Z0-9-]+$"));
    if (!storagePath.match(relativeSource).hasMatch() ||
        !storageId.match(utf8(attachment.id)).hasMatch()) {
        throw std::runtime_error("归档附件存储路径无效");
    }
    const QFileInfo source(workspace.filePath(relativeSource));
    const QFileInfo storage(workspace.filePath(QStringLiteral("attachments")));
    const auto attachmentRoot = storage.canonicalFilePath();
    const auto actualPath = source.canonicalFilePath();
    if (attachmentRoot.isEmpty() || storage.isSymLink() || actualPath.isEmpty() ||
        source.isSymLink() || QFileInfo(source.absolutePath()).isSymLink() || !source.isFile() ||
        !actualPath.startsWith(attachmentRoot + u'/')) {
        throw std::runtime_error("归档附件缺失或路径不在工作区附件目录内");
    }
    return actualPath;
}

QString archiveAttachment(const issuetrace::IssueStore& store,
                          const issuetrace::Attachment& attachment,
                          const QDir& staging) {
    const auto actualPath = attachmentPath(store, attachment);
    const QFileInfo source(actualPath);
    const auto displayName = utf8(attachment.originalName);
    const QFileInfo display(displayName);
    const auto suffix = source.suffix().toLower();
    const auto log = suffix == QStringLiteral("log") || suffix == QStringLiteral("txt") ||
                     suffix == QStringLiteral("out") || suffix == QStringLiteral("trace");
    const bool image = attachment.mimeType.starts_with("image/");
    const auto folder = log && !image ? QStringLiteral("logs") : QStringLiteral("attachment");
    const auto name = QStringLiteral("材料-") + safeName(display.completeBaseName(), QStringLiteral("附件")) + u'-' +
        utf8(attachment.id).left(8) + (suffix.isEmpty() ? QString{} : u'.' + suffix);
    const auto relative = folder + u'/' + name;
    if (!staging.mkpath(folder) || !QFile::copy(actualPath, staging.filePath(relative))) {
        throw std::runtime_error("无法复制归档附件");
    }
    return (image ? QStringLiteral("![") : QStringLiteral("[")) +
        escapeLabel(displayName) + QStringLiteral("](") +
        QString::fromLatin1(QUrl::toPercentEncoding(relative, "/")) + QStringLiteral(")\n\n");
}

QString localTime(const std::int64_t value) {
    return QDateTime::fromMSecsSinceEpoch(value).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString typeLabel(const std::string& type) {
    if (type == "progress") return QStringLiteral("进展");
    if (type == "conclusion") return QStringLiteral("结论");
    return QStringLiteral("记录");
}

}  // namespace

QByteArray returnPayload(const issuetrace::IssueStore& store, const QString& issueId,
                   const QString& progress, const QString& minutes,
                   const QStringList& ids, qint64 expectedRevision) {
    const auto key = issueId.toStdString();
    const auto link = store.relayLink(key);
    if (!link || !store.findIssue(key) || (expectedRevision >= 0 && expectedRevision != link->revision))
        throw std::runtime_error("事件未关联 Relay 或版本已变化，请重新打开");
    if (progress.trimmed().isEmpty() || progress.contains(QChar::Null) || progress.toUtf8().size() > returnTextLimit)
        throw std::invalid_argument("请填写进展，最多 16 KiB");
    QJsonObject header{{"schema", "issuetrace.desk-return"}, {"version", 1},
        {"instanceId", utf8(link->instanceId)}, {"eventId", qint64(link->eventId)},
        {"revision", qint64(link->revision)}, {"progress", progress}};
    if (!minutes.isEmpty()) {
        bool valid = false;
        const int value = minutes.toInt(&valid);
        if (!valid || value < 0 || value > 525600) throw std::invalid_argument("工时应为 0 到 525600 分钟");
        header.insert("minutes", value);
    }
    QJsonArray files;
    QByteArray payload;
    auto collect = [&](const auto& attachments) {
        for (const auto& file : attachments) {
            if (!ids.contains(utf8(file.id))) continue;
            const auto name = utf8(file.originalName);
            if (name.trimmed().isEmpty() || name == "." || name == ".." || name.toUtf8().size() > 180 ||
                name.contains(QRegularExpression(R"([/\\\x00-\x1f\x7f])")))
                throw std::invalid_argument("附件名不符合 Relay 要求，请先重命名");
            if (file.byteSize <= 0 || file.byteSize > 10 * 1024 * 1024 - payload.size())
                throw std::invalid_argument("附件不能为空，合计上限 10 MiB");
            QFile input(attachmentPath(store, file));
            if (!input.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取附件");
            const auto data = input.read(file.byteSize + 1);
            if (data.size() != file.byteSize ||
                QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().toStdString() != file.sha256)
                throw std::runtime_error("附件校验失败");
            files.append(QJsonObject{{"name", name}, {"size", qint64(data.size())},
                {"kind", name.endsWith(".log", Qt::CaseInsensitive) ? "log" : "attachment"}});
            payload.append(data);
        }
    };
    if (ids.size() > 100) throw std::invalid_argument("最多选择 100 个附件");
    if (!ids.isEmpty()) {
        collect(store.listDescriptionAttachments(key));
        for (const auto& row : store.listTimelineEntries(key)) collect(row.attachments);
    }
    if (files.size() != ids.size()) throw std::invalid_argument("所选附件重复或不属于当前事件");
    header.insert("attachments", files);
    const auto json = QJsonDocument(header).toJson(QJsonDocument::Compact);
    if (json.size() > 65536) throw std::invalid_argument("请缩短进展或减少附件");
    return json + '\n' + payload;
}

void prepareReturn(const issuetrace::IssueStore& store, const QString& issueId,
                   const QString& destination, const QString& progress, const QString& minutes,
                   const QStringList& ids, qint64 expectedRevision) {
    const auto payload = returnPayload(store, issueId, progress, minutes, ids, expectedRevision);
    QFile output(destination);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        throw std::runtime_error("无法创建回传文件，请选择未使用的文件名");
    if (output.write(payload) != payload.size() || !output.flush()) {
        output.remove();
        throw std::runtime_error("回传文件写入失败");
    }
}

std::filesystem::path nativePath(const QString& path) {
    return std::filesystem::path(path.toStdU16String());
}

issuetrace::TimelineEntry importRecord(
    issuetrace::IssueStore& store, const QString& issueId,
    const QString& type, const QString& content, const QStringList& files,
    const QByteArray& screenshot) {
    if (type != QStringLiteral("note") && type != QStringLiteral("progress") &&
        type != QStringLiteral("conclusion")) {
        throw std::invalid_argument("记录类型必须是 note、progress 或 conclusion");
    }
    if (files.size() > 100 || screenshot.size() > batchLimitBytes) {
        throw std::invalid_argument("导入数量或大小超过限制");
    }

    std::vector<QByteArray> bodies;
    std::vector<issuetrace::AttachmentInput> attachments;
    bodies.reserve(files.size() + 1);
    attachments.reserve(files.size() + 1);
    qint64 remaining = batchLimitBytes;
    const auto add = [&](const QString& name, const QString& mime, QByteArray bytes) {
        if (bytes.isEmpty() || bytes.size() > remaining) {
            throw std::runtime_error(
                QStringLiteral("附件为空或超过单批 100 MB：%1").arg(name).toStdString());
        }
        remaining -= bytes.size();
        auto& body = bodies.emplace_back(std::move(bytes));
        attachments.push_back({name.toStdString(), mime.toStdString(),
            QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex().toStdString(),
            {reinterpret_cast<const unsigned char*>(body.constData()),
             static_cast<std::size_t>(body.size())}});
    };
    if (!screenshot.isEmpty()) {
        add(QStringLiteral("剪贴板截图.png"), QStringLiteral("image/png"), screenshot);
    }
    const QMimeDatabase mime;
    for (const auto& path : files) {
        const QFileInfo info(path);
        QFile file(path);
        if (!info.isFile() || !file.open(QIODevice::ReadOnly)) {
            throw std::runtime_error(
                QStringLiteral("无法读取附件：%1").arg(info.fileName()).toStdString());
        }
        const auto expected = file.size();
        if (expected <= 0 || expected > remaining) {
            throw std::runtime_error(
                QStringLiteral("附件为空或超过单批 100 MB：%1").arg(info.fileName()).toStdString());
        }
        auto bytes = file.read(expected + 1);
        if (file.error() != QFileDevice::NoError) {
            throw std::runtime_error(
                QStringLiteral("读取附件失败：%1").arg(info.fileName()).toStdString());
        }
        if (bytes.size() != expected) {
            throw std::runtime_error(
                QStringLiteral("附件在读取时发生变化：%1").arg(info.fileName()).toStdString());
        }
        add(info.fileName(), mime.mimeTypeForFile(info, QMimeDatabase::MatchExtension).name(),
            std::move(bytes));
    }
    const auto body = content.trimmed();
    return store.createTimelineEntry(issueId.toStdString(), type.toStdString(),
        body.isEmpty() && !attachments.empty() ? "导入材料" : body.toStdString(), attachments);
}

QString archiveIssue(const issuetrace::IssueStore& store, const QString& issueId,
                     const QString& destination, const std::optional<QStringList>& entryIds) {
    const auto issue = store.findIssue(issueId.toStdString());
    if (!issue) throw std::runtime_error("找不到事件");
    if (!QFileInfo(destination).isDir()) throw std::runtime_error("请选择已存在的归档目录");
    const QDir parent(QFileInfo(destination).canonicalFilePath());
    const QDir workspace(QString::fromStdU16String(store.workspaceRoot().u16string()));
    for (const auto& name : {QStringLiteral("attachments"), QStringLiteral("backups")}) {
        const auto restricted = QFileInfo(workspace.filePath(name)).canonicalFilePath();
        if (!restricted.isEmpty() &&
            (parent.path() == restricted || parent.path().startsWith(restricted + u'/'))) {
            throw std::runtime_error("请选择附件和备份目录之外的归档位置");
        }
    }
    auto entries = store.listTimelineEntries(issue->id);
    std::ranges::reverse(entries);
    if (entryIds) {
        std::erase_if(entries, [&](const auto& entry) { return !entryIds->contains(utf8(entry.id)); });
        if (static_cast<qsizetype>(entries.size()) != entryIds->size()) {
            throw std::runtime_error("选中的时间线记录已变更，请重新选择");
        }
    }

    QTemporaryDir temporary(parent.filePath(QStringLiteral(".issuetrace-archive-XXXXXX")));
    if (!temporary.isValid()) throw std::runtime_error("无法创建临时归档目录");
    const QDir staging(temporary.path());
    QString timeline = QStringLiteral("# %1 · 时间线\n\n").arg(utf8(issue->title));
    for (const auto& entry : entries) {
        timeline += QStringLiteral("## %1 · %2\n\n%3\n\n").arg(
            localTime(entry.occurredAt), typeLabel(entry.type), utf8(entry.contentMarkdown));
        for (const auto& attachment : entry.attachments) {
            timeline += archiveAttachment(store, attachment, staging);
        }
    }
    saveText(staging.filePath(QStringLiteral("时间线.md")), timeline);
    QString description = utf8(issue->originalProblem);
    for (const auto& attachment : store.listDescriptionAttachments(issue->id)) {
        description += QStringLiteral("\n\n") + archiveAttachment(store, attachment, staging);
    }
    auto latestProgress = QString{};
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        if (it->type == "progress") {
            latestProgress = utf8(it->contentMarkdown);
            break;
        }
    }
    saveText(staging.filePath(QStringLiteral("事件.md")),
        QStringLiteral("# %1\n\n- 事件 ID：%2\n- 创建时间：%3\n- 整理时间：%4\n"
                       "- 状态：%5\n\n## 事件摘要\n\n%6\n\n## 已选进展\n\n%7\n\n"
                       "## 待确认与下一步\n\n<!-- 在此补充 -->\n\n"
                       "## 接手先看\n\n[所选时间线](时间线.md)\n\n## 结论\n\n%8\n")
            .arg(utf8(issue->title), issueId, localTime(issue->createdAt),
                 localTime(QDateTime::currentMSecsSinceEpoch()), utf8(issue->status),
                 description, latestProgress, utf8(issue->conclusion)));
    const auto prefix = QDateTime::fromMSecsSinceEpoch(issue->createdAt)
        .toString(QStringLiteral("yyyyMMddHH"));
    const auto name = prefix + u' ' + safeName(utf8(issue->title), QStringLiteral("事件")) +
        u' ' + QFileInfo(temporary.path()).fileName().right(6);
    const auto target = parent.filePath(name);
    std::error_code error;
    if (QFileInfo::exists(target)) throw std::runtime_error("归档目录已存在");
    std::filesystem::rename(nativePath(temporary.path()), nativePath(target), error);
    if (error) {
        throw std::runtime_error("无法发布归档目录");
    }
    return target;
}

}  // namespace local_materials
