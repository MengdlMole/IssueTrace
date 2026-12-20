#include "team_tasks.hpp"
#include "time_dashboard.hpp"
#include "issue_groups.hpp"
#include "worklists.hpp"
#include "app_controller.hpp"
#include "event_service.hpp"
#include "form_template.hpp"
#include "issue_export_service.hpp"
#include "local_materials.hpp"
#include "html_report.hpp"

#include <QDateTime>
#include <QBuffer>
#include <QCoreApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTimeZone>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <filesystem>
#include <algorithm>
#include <functional>
#include <stdexcept>

namespace {

std::filesystem::path nativePath(const QString& path) {
#ifdef _WIN32
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(path.toUtf8().constData());
#endif
}

QString fromUtf8(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

std::string toUtf8(const QVariantMap& values, const char* key) {
    return values.value(QString::fromLatin1(key)).toString().toUtf8().toStdString();
}

std::string issueValue(const QVariantMap& values, const char* snakeCase,
                       const char* legacyCamelCase = nullptr) {
    const auto key = QString::fromLatin1(snakeCase);
    if (values.contains(key)) return values.value(key).toString().toUtf8().toStdString();
    return legacyCamelCase ? toUtf8(values, legacyCamelCase) : std::string{};
}

// Only editable metadata participates. Timeline and timer changes can coexist with a draft.
QString formToken(const issuetrace::StoredIssue& issue) {
    const QJsonArray fields{fromUtf8(issue.id), fromUtf8(issue.title), fromUtf8(issue.originalProblem),
        fromUtf8(issue.reporter), fromUtf8(issue.assignee), fromUtf8(issue.service),
        fromUtf8(issue.version), fromUtf8(issue.ticket), fromUtf8(issue.status),
        fromUtf8(issue.priority), fromUtf8(issue.groupName), fromUtf8(issue.tags),
        fromUtf8(issue.conclusion), static_cast<qint64>(issue.createdAt),
        static_cast<qint64>(issue.resolvedAt.value_or(0))};
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(fields).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}

QString portablePackageRoot() {
    QDir directory(QCoreApplication::applicationDirPath());
    for (int level = 0; level < 6; ++level) {
        if (QFileInfo::exists(directory.filePath(QStringLiteral("release-manifest.json")))) {
            return directory.absolutePath();
        }
        if (!directory.cdUp()) break;
    }
    return {};
}

QString elapsedText(const std::int64_t since, const std::int64_t now) {
    const auto minutes = std::max<std::int64_t>(0, (now - since) / 60000);
    if (minutes < 1) return QStringLiteral("刚刚");
    if (minutes < 60) return QStringLiteral("%1 分钟").arg(minutes);
    const auto hours = minutes / 60;
    if (hours < 24) return QStringLiteral("%1 小时 %2 分钟").arg(hours).arg(minutes % 60);
    return QStringLiteral("%1 天 %2 小时").arg(hours / 24).arg(hours % 24);
}

QString statusDisplayName(const QString& status) {
    if (status == QStringLiteral("pending")) return QStringLiteral("待处理");
    if (status == QStringLiteral("investigating")) return QStringLiteral("处理中");
    if (status == QStringLiteral("waiting")) return QStringLiteral("等待");
    if (status == QStringLiteral("completed")) return QStringLiteral("完成");
    return status;
}

using event_service::normalizedGroup;
using event_service::normalizedTags;

bool localPathIsWithin(QString candidate, QString parent) {
    // QDir::cleanPath() always uses '/' separators, including on Windows.
    // Appending QDir::separator() here therefore produced a mixed `C:/...\\...`
    // prefix and rejected every valid child path on Windows.
    candidate = QDir::fromNativeSeparators(
        QDir::cleanPath(QFileInfo(candidate).absoluteFilePath()));
    parent = QDir::fromNativeSeparators(
        QDir::cleanPath(QFileInfo(parent).absoluteFilePath()));
#ifdef _WIN32
    constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
    constexpr auto caseSensitivity = Qt::CaseSensitive;
#endif
    if (candidate.compare(parent, caseSensitivity) == 0) return true;
    if (!parent.endsWith('/')) parent += '/';
    return candidate.startsWith(parent, caseSensitivity);
}

qint64 parseLocalTimestamp(const QString& value, const char* fieldName) {
    const auto text = value.trimmed();
    const auto format = QStringLiteral("yyyy-MM-dd HH:mm:ss");
    const auto parsed = QDateTime::fromString(text, format);
    if (!parsed.isValid() || parsed.toString(format) != text) {
        throw std::runtime_error(
            (QString::fromUtf8(fieldName) + QStringLiteral("格式应为 yyyy-MM-dd HH:mm:ss"))
                .toUtf8().constData());
    }
    const QDateTime local(parsed.date(), parsed.time(), QTimeZone::systemTimeZone());
    if (!local.isValid()) {
        throw std::runtime_error(
            (QString::fromUtf8(fieldName) + QStringLiteral("在本机时区中不存在"))
                .toUtf8().constData());
    }
    return local.toMSecsSinceEpoch();
}

}  // namespace

AppController::AppController(QObject* parent) : QObject(parent) {
    connect(&drafts_.timer, &QTimer::timeout, this, [this] {
        writeDrafts(issuetrace::IssueStore::DraftWrite::Try);
    });
    activeQuery_.sort = "updated_desc";
    loadDefaultFormTemplate();
    defaultExportPath_ = QSettings{}
        .value(QStringLiteral("export/defaultPath"))
        .toString();
    auto path = qEnvironmentVariable("ISSUETRACE_WORKSPACE");
    if (path.isEmpty()) {
        path = QSettings{}.value(QStringLiteral("workspace/path")).toString();
    }
    if (path.isEmpty()) {
        auto documents = QStandardPaths::writableLocation(
            QStandardPaths::DocumentsLocation);
        if (documents.isEmpty()) documents = QDir::homePath();
        path = QDir(documents).filePath(QStringLiteral("IssueTraceWorkspace"));
    }
    openWorkspace(path);
}

QString AppController::appVersion() const {
    return QStringLiteral(ISSUETRACE_APP_VERSION);
}

bool AppController::createQuickIssue(const QString& title,
                                     const QString& reporter,
                                     const QString& assignee,
                                     const QString& group,
                                     const QString& tags,
                                     const QString& version,
                                     const QString& service,
                                     const QString& priority,
                                     const QString& originalProblem,
                                     const QString& ticket) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        std::vector<event_service::DescriptionImage> images;
        for (const auto& value : quickDescriptionImages_) {
            const auto image = value.toMap();
            images.push_back({image.value(QStringLiteral("name")).toString(),
                              image.value(QStringLiteral("mime")).toString(),
                              image.value(QStringLiteral("bytes")).toByteArray()});
        }
        const auto saved = event_service::create(*store_, {
            .title = title, .reporter = reporter, .description = originalProblem.trimmed(),
            .group = group, .tags = tags, .owner = assignee, .version = version,
            .service = service, .ticket = ticket, .priority = priority}, images, true);
        drafts_.forget("quick_form");
        clearQuickDescriptionImages();
        refreshIssues();
        refreshFieldOptions();
        setSelected(saved);
        refreshTimeline();
        setStatus(QStringLiteral("事件已创建，可以继续补充详情"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("创建失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::selectIssue(const QString& id) {
    try {
        if (!store_) return;
        const auto issue = store_->findIssue(id.toUtf8().toStdString());
        if (!issue) throw std::runtime_error("事件不存在或已删除");
        setSelected(*issue);
        refreshTimeline();
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("打开失败：") + QString::fromUtf8(error.what()));
    }
}

QVariantMap AppController::detailsDraft(const QString& id) {
    if (!store_ || id.isEmpty()) return {};
    const auto key = "details." + id;
    try {
        const auto bytes = drafts_.read(*store_, key).toUtf8();
        if (bytes.isEmpty()) return {};
        const auto object = QJsonDocument::fromJson(bytes).object();
        if (object.value("id").toString() != id || object.value("formToken").toString().isEmpty())
            throw std::runtime_error("详情草稿格式异常");
        return object.toVariantMap();
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("详情草稿读取失败：") + QString::fromUtf8(error.what()));
        return {{"loadFailed", true}};
    }
}

void AppController::queueDetailsDraft(const QString& id, const QVariantMap& draft) {
    if (!store_ || id.isEmpty() || id != selectedIssue_.value("id").toString() ||
        draft.value("id").toString() != id || draft.value("formToken").toString().isEmpty()) return;
    drafts_.queueForm("details." + id, draft);
}

bool AppController::discardDetailsDraft(const QString& id) {
    if (!store_ || id.isEmpty()) return false;
    const auto key = "details." + id;
    try {
        store_->setWorkspaceValue(key.toStdString(), "");
        drafts_.forget(key);
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("未能清除详情草稿：") + QString::fromUtf8(error.what()));
        return false;
    }
}

int AppController::returnTextBytes(const QString& text) const {
    return text.toUtf8().size();
}

int AppController::returnTextLimit() const {
    return local_materials::returnTextLimit;
}

bool AppController::saveIssue(const QVariantMap& values) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        for (const auto& item : activeTemplate_.fields) {
            const auto field = item.toMap();
            if (!field.value(QStringLiteral("required")).toBool() ||
                field.value(QStringLiteral("readOnly")).toBool()) continue;
            const auto id = field.value(QStringLiteral("id")).toString();
            if (values.value(id).toString().trimmed().isEmpty()) {
                throw std::runtime_error(
                    (field.value(QStringLiteral("label")).toString() +
                     QStringLiteral("不能为空")).toUtf8().constData());
            }
        }
        const auto id = toUtf8(values, "id");
        auto issue = store_->findIssue(id);
        if (!issue) throw std::runtime_error("事件不存在或已删除");
        if (values.value(QStringLiteral("formToken")).toString() != formToken(*issue))
            throw std::runtime_error("事件信息已变化，草稿未覆盖新数据，请复制修改内容并重新打开核对");
        const auto expected = *issue;
        issue->title = toUtf8(values, "title");
        issue->originalProblem = issueValue(values, "original_problem", "originalProblem");
        issue->reporter = toUtf8(values, "reporter");
        issue->assignee = toUtf8(values, "assignee");
        issue->service = toUtf8(values, "service");
        issue->version = toUtf8(values, "version");
        issue->ticket = toUtf8(values, "ticket");
        const auto oldStatus = issue->status;
        issue->status = toUtf8(values, "status");
        issue->priority = toUtf8(values, "priority");
        issue->groupName = normalizedGroup(values.value(QStringLiteral("group_name")).toString());
        issue->tags = normalizedTags(values.value(QStringLiteral("tags")).toString());
        issue->conclusion = toUtf8(values, "conclusion");
        const auto createdText = values.value(QStringLiteral("created_at")).toString().trimmed();
        const auto minuteText = [](std::int64_t ms) {
            return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        };
        if (!createdText.isEmpty() && createdText != minuteText(issue->createdAt)) {
            const auto created = QDateTime::fromString(
                createdText, QStringLiteral("yyyy-MM-dd HH:mm"));
            if (!created.isValid()) {
                throw std::runtime_error("事件时间格式应为 yyyy-MM-dd HH:mm");
            }
            if (created > QDateTime::currentDateTime()) {
                throw std::runtime_error("事件时间不能晚于当前时间");
            }
            issue->createdAt = created.toMSecsSinceEpoch();
        }
        const auto resolvedText = values.value(QStringLiteral("resolved_at")).toString().trimmed();
        if (resolvedText.isEmpty()) {
            issue->resolvedAt.reset();
        } else if (!issue->resolvedAt || resolvedText != minuteText(*issue->resolvedAt)) {
            const auto resolved = QDateTime::fromString(
                resolvedText, QStringLiteral("yyyy-MM-dd HH:mm"));
            if (!resolved.isValid()) {
                throw std::runtime_error("解决时间格式应为 yyyy-MM-dd HH:mm");
            }
            if (resolved > QDateTime::currentDateTime()) {
                throw std::runtime_error("解决时间不能晚于当前时间");
            }
            issue->resolvedAt = resolved.toMSecsSinceEpoch();
        }
        const auto isResolved = issue->status == "completed";
        const auto wasResolved = oldStatus == "completed";
        if (issue->status != oldStatus) {
            issue->statusChangedAt = QDateTime::currentMSecsSinceEpoch();
        }
        if (isResolved && !wasResolved) {
            issue->resolvedAt = QDateTime::currentMSecsSinceEpoch();
        } else if (isResolved && !issue->resolvedAt) {
            throw std::runtime_error("完成状态必须填写解决时间");
        } else if (!isResolved) {
            issue->resolvedAt.reset();
        }
        if (isResolved) issue->remindAt.reset();
        store_->updateIssue(*issue, &expected, true);
        drafts_.forget("details." + fromUtf8(id));
        refreshIssues();
        refreshFieldOptions();
        if (const auto saved = store_->findIssue(id)) setSelected(*saved);
        setStatus(QStringLiteral("修改已保存"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("保存失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::deleteIssue(const QString& id) {
    try {
        if (!store_ || id.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要删除的事件");
        }
        const auto issueId = id.toUtf8().toStdString();
        store_->softDeleteIssue(issueId);
        if (toUtf8(selectedIssue_, "id") == issueId) {
            selectedIssue_.clear();
            timelineView_ = {};
            selectedTimeSessions_.clear();
            descriptionAttachments_.clear();
            emit selectedIssueChanged();
            emit timelineChanged();
            emit selectedTimeSessionsChanged();
            emit descriptionAttachmentsChanged();
        }
        refreshIssues();
        refreshTrash();
        refreshFieldOptions();
        setStatus(QStringLiteral("事件已删除，数据仍保留在工作区中"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("删除失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::restoreIssue(const QString& id) {
    try {
        if (!store_ || id.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要恢复的事件");
        }
        store_->restoreIssue(id.toUtf8().toStdString());
        refreshIssues();
        refreshTrash();
        refreshFieldOptions();
        setStatus(QStringLiteral("事件已从回收站恢复"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("恢复失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::permanentlyDeleteIssue(const QString& id) {
    try {
        if (!store_ || id.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要永久删除的事件");
        }
        if (!flushDrafts()) return false;
        const bool clean = store_->permanentlyDeleteIssue(id.toUtf8().toStdString());
        refreshIssues();
        refreshTrash();
        refreshFieldOptions();
        setStatus(clean ? QStringLiteral("事件及其记录和附件已永久删除") :
                  QStringLiteral("已删除，仍有附件待清理，下次打开工作区将重试"));
        return true;
    } catch (const std::exception& error) {
        refreshTrash();
        setStatus(QStringLiteral("永久删除失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::moveIssueGroup(const QString& sourcePath,
                                   const QString& targetPath,
                                   const QString& placement) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        const auto source = QString::fromUtf8(normalizedGroup(sourcePath).c_str());
        const auto target = QString::fromUtf8(normalizedGroup(targetPath).c_str());
        const auto dropPlacement = target.isEmpty() ? QStringLiteral("root")
                                                    : placement;
        if (dropPlacement != QStringLiteral("before") &&
            dropPlacement != QStringLiteral("child") &&
            dropPlacement != QStringLiteral("after") &&
            dropPlacement != QStringLiteral("root")) {
            throw std::invalid_argument("未知的分组拖放位置");
        }
        if (source.isEmpty() || targetPath == QStringLiteral("__default__") ||
            source == target || (!target.isEmpty() && target.startsWith(source + '/'))) {
            throw std::invalid_argument("不能把分组移动到该位置");
        }
        const auto leaf = source.section('/', -1);
        const auto separator = target.lastIndexOf('/');
        const auto parent = dropPlacement == QStringLiteral("child")
            ? target : (separator < 0 ? QString{} : target.left(separator));
        const auto destination = parent.isEmpty() ? leaf : parent + '/' + leaf;

        bool destinationExists = false;
        for (const auto& item : issueGroups_) {
            const auto path = item.toMap().value(QStringLiteral("path")).toString();
            if (path == destination && path != source) {
                destinationExists = true;
                break;
            }
        }
        if (destinationExists) throw std::invalid_argument("目标位置已有同名分组");

        QStringList order;
        for (const auto& item : issueGroups_) {
            const auto path = item.toMap().value(QStringLiteral("path")).toString();
            if (!path.isEmpty() && path != QStringLiteral("__default__")) {
                order.push_back(path);
            }
        }
        QStringList movingSubtree;
        for (const auto& path : order) {
            if (path == source || path.startsWith(source + '/')) {
                movingSubtree.push_back(destination + path.mid(source.size()));
            }
        }
        order.erase(std::remove_if(order.begin(), order.end(),
            [&source](const QString& path) {
                return path == source || path.startsWith(source + '/');
            }), order.end());
        if (movingSubtree.isEmpty()) throw std::runtime_error("待移动分组不存在");

        int insertionIndex = order.size();
        if (!target.isEmpty()) {
            insertionIndex = order.indexOf(target);
            if (insertionIndex < 0) throw std::runtime_error("目标分组不存在");
            if (dropPlacement == QStringLiteral("after") ||
                dropPlacement == QStringLiteral("child")) {
                ++insertionIndex;
                const auto targetPrefix = target + '/';
                while (insertionIndex < order.size() &&
                       order.at(insertionIndex).startsWith(targetPrefix)) {
                    ++insertionIndex;
                }
            }
        }
        for (const auto& path : movingSubtree) {
            order.insert(insertionIndex++, path);
        }
        QJsonArray serialized;
        for (const auto& path : order) serialized.push_back(path);
        const auto groupOrder = QJsonDocument(serialized).toJson(QJsonDocument::Compact).toStdString();
        if (destination != source)
            store_->renameIssueGroupPrefix(source.toStdString(), destination.toStdString(), groupOrder);
        else
            store_->setWorkspaceValue("group_order.v1", groupOrder);
        if (activeQuery_.groupPath == source.toUtf8().toStdString() ||
            QString::fromUtf8(activeQuery_.groupPath).startsWith(source + '/')) {
            const auto current = QString::fromUtf8(activeQuery_.groupPath);
            activeQuery_.groupPath = (destination + current.mid(source.size()))
                                         .toUtf8().toStdString();
        }
        refreshIssues();
        refreshFieldOptions();
        if (!selectedIssue_.isEmpty()) {
            if (const auto selected = store_->findIssue(toUtf8(selectedIssue_, "id"))) {
                setSelected(*selected);
            }
        }
        emit issueGroupMoved(source, destination);
        setStatus(destination == source
            ? QStringLiteral("分组顺序已更新")
            : QStringLiteral("分组已移动到 %1").arg(destination));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("移动分组失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::loadDefaultFormTemplate() {
    QFile file(QStringLiteral(":/issuetrace/resources/templates/forms/default-issue.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("无法读取内置表单模板");
    }
    defaultTemplate_ = parseFormTemplate(file.readAll());
    activateFormTemplate(defaultTemplate_);
}

void AppController::rebuildVisibleFormFields() {
    QVariantList visible;
    for (const auto& item : activeTemplate_.fields) {
        if (item.toMap().value(QStringLiteral("detailVisible")).toBool()) {
            visible.push_back(item);
        }
    }
    formFields_ = std::move(visible);
    emit formFieldsChanged();
}

void AppController::activateFormTemplate(FormTemplateDefinition definition) {
    activeTemplate_ = std::move(definition);
    rebuildVisibleFormFields();
}

bool AppController::addTimelineEntry(const QString& type, const QString& content) {
    try {
        if (!store_ || selectedIssue_.isEmpty()) {
            throw std::runtime_error("请先选择一个事件");
        }
        static_cast<void>(local_materials::importRecord(*store_,
            selectedIssue_.value(QStringLiteral("id")).toString(), type, content));
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("跟踪记录已添加"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("记录失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

QVariantMap AppController::materialFile(const QUrl& url) const {
    const QFileInfo info(url.toLocalFile());
    return {{QStringLiteral("name"), info.fileName()},
            {QStringLiteral("bytes"), url.isLocalFile() && info.isFile() ? info.size() : -1}};
}

bool AppController::captureMaterialScreenshot() {
    const auto image = QGuiApplication::clipboard()->image();
    QByteArray bytes;
    QBuffer output(&bytes);
    if (image.isNull() || !output.open(QIODevice::WriteOnly) || !image.save(&output, "PNG") ||
        bytes.size() > local_materials::batchLimitBytes) return false;
    materialScreenshot_ = std::move(bytes);
    return true;
}

void AppController::clearMaterialScreenshot() { materialScreenshot_.clear(); }

AppController::~AppController() {
    flushDrafts();
    if (materialJob_) materialJob_->wait();
    if (searchJob_) searchJob_->wait();
}

void AppController::startMaterialJob(
    bool importing, std::function<QString(issuetrace::IssueStore&)> operation,
    std::shared_ptr<QString> relayIssue, std::shared_ptr<QByteArray> onlineReturn) {
    if (materialJob_) throw std::runtime_error("另一项材料操作正在进行");
    struct Result {
        QString message;
        QString error;
    };
    const auto result = std::make_shared<Result>();
    const auto workspace = store_->workspaceRoot();
    auto* thread = QThread::create([workspace, result, operation = std::move(operation)] {
        try {
            issuetrace::IssueStore store(workspace);
            result->message = operation(store);
        } catch (const std::exception& error) {
            result->error = QString::fromUtf8(error.what());
        }
    });
    thread->setParent(this);
    materialJob_ = thread;
    connect(thread, &QThread::finished, this, [this, thread, result, importing, relayIssue, onlineReturn] {
        thread->wait();
        materialJob_ = nullptr;
        thread->deleteLater();
        if (result->error.isEmpty()) {
            if (importing) refreshExternalChanges();
            setStatus(result->message);
        }
        emit materialJobActiveChanged();
        if (onlineReturn && result->error.isEmpty()) emit relayReturnReady(*onlineReturn);
        else if (!relayIssue) emit materialJobFinished(importing, result->error);
        else if (result->error.isEmpty()) emit relayImportFinished(*relayIssue);
        else {
            setStatus(QStringLiteral("Relay 导入失败：") + result->error);
            emit relayImportFailed(result->error);
        }
    });
    emit materialJobActiveChanged();
    thread->start();
}

QVariantList AppController::resolveTeamRows(const QString& instance, const QVariantList& items,
                                            const QString& view) {
    if (!store_) return {};
    try {
        return team_tasks::resolve(*store_, drafts_, instance, items, view);
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("读取本地关联失败：") + QString::fromUtf8(error.what()));
        return {};
    }
}

QVariantMap AppController::teamTasks(const QVariantList& rows, qint64 nowSeconds) const {
    return team_tasks::summarize(rows, nowSeconds);
}

void AppController::importRelayBytes(const QByteArray& bytes, const QString& instance, const QString& actor,
                                     qint64 id, qint64 revision) {
    runRelayImport([=](issuetrace::IssueStore& store) {
        const issuetrace::RelayLink expected{instance.toStdString(), id, revision};
        return local_materials::importRelayBytes(store, bytes, &expected, actor);
    });
}

void AppController::importRelayArchive(const QUrl& archive) {
    if (!archive.isLocalFile()) return setStatus(QStringLiteral("请选择本地 Relay ZIP"));
    runRelayImport([path = archive.toLocalFile()](issuetrace::IssueStore& store) {
        return local_materials::importRelayArchive(store, path);
    });
}

void AppController::runRelayImport(std::function<issuetrace::RelayImportResult(issuetrace::IssueStore&)> operation) {
    try {
        if (!store_) throw std::runtime_error("请先打开工作区");
        auto issueId = std::make_shared<QString>();
        startMaterialJob(true, [issueId, operation](issuetrace::IssueStore& store) {
            const auto result = operation(store);
            *issueId = QString::fromStdString(result.issueId);
            if (result.created) return QStringLiteral("已创建本地事件并导入 Relay 材料");
            if (result.appended) return QStringLiteral("已追加 Relay 材料，保留个人记录");
            return QStringLiteral("当前已导入 r%1，已跳过相同或更早版本").arg(result.revision);
        }, issueId);
        setStatus(QStringLiteral("正在导入 Relay 材料…"));
    } catch (const std::exception& error) {
        emit relayImportFailed(QString::fromUtf8(error.what()));
        setStatus(QString::fromUtf8(error.what()));
    }
}

QString AppController::importMaterials(const QString& issueId, const QString& type,
                                       const QString& content, const QVariantList& files,
                                       const bool includeScreenshot) {
    try {
        if (!store_ || issueId.isEmpty() || issueId != selectedIssue_.value(QStringLiteral("id")).toString()) {
            throw std::runtime_error("事件已切换，请重新打开导入窗口");
        }
        QStringList paths;
        for (const auto& value : files) {
            const auto url = value.toUrl();
            if (!url.isLocalFile()) throw std::runtime_error("请选择本地附件");
            paths.push_back(url.toLocalFile());
        }
        if (includeScreenshot && materialScreenshot_.isEmpty()) {
            throw std::runtime_error("截图已失效，请重新粘贴");
        }
        startMaterialJob(true, [issueId, type, content, paths,
                                screenshot = includeScreenshot ? materialScreenshot_ : QByteArray{}](
                                   issuetrace::IssueStore& store) {
            static_cast<void>(local_materials::importRecord(store, issueId, type, content,
                                                            paths, screenshot));
            return QStringLiteral("材料已导入时间线");
        });
        return {};
    } catch (const std::exception& error) {
        return QString::fromUtf8(error.what());
    }
}

QString AppController::prepareRelayReturn(const QString& id, const QUrl& destination, const QString& progress,
        const QString& minutes, const QStringList& ids, qint64 revision) {
    try {
        if (!store_ || (!destination.isEmpty() && !destination.isLocalFile()) || id != selectedIssue_.value("id").toString())
            throw std::runtime_error("请选择当前事件和本地文件");
        if (destination.isEmpty()) {
            auto payload = std::make_shared<QByteArray>();
            startMaterialJob(false, [=](issuetrace::IssueStore& store) {
                *payload = local_materials::returnPayload(store, id, progress, minutes, ids, revision);
                return QStringLiteral("已准备回传预览，尚未提交");
            }, {}, payload);
            return {};
        }
        startMaterialJob(false, [=](issuetrace::IssueStore& store) {
            local_materials::prepareReturn(store, id, destination.toLocalFile(), progress, minutes, ids, revision);
            return QStringLiteral("回传文件已生成，请到 Relay 事件详情预览并确认提交");
        });
        return {};
    } catch (const std::exception& error) {
        return QString::fromUtf8(error.what());
    }
}

QString AppController::archiveLocalIssue(const QString& issueId, const QUrl& destination,
                                         const QStringList& entryIds) {
    try {
        if (!store_ || !destination.isLocalFile() ||
            issueId != selectedIssue_.value(QStringLiteral("id")).toString()) {
            throw std::runtime_error("请选择当前事件的本地归档目录");
        }
        startMaterialJob(false, [issueId, path = destination.toLocalFile(), entryIds](
                                    issuetrace::IssueStore& store) {
            return QStringLiteral("材料已归档：") +
                local_materials::archiveIssue(store, issueId, path, entryIds);
        });
        return {};
    } catch (const std::exception& error) {
        return QString::fromUtf8(error.what());
    }
}

void AppController::refreshExternalChanges() {
    if (!store_) return;
    try {
        const auto version = store_->dataVersion();
        if (version == workspaceDataVersion_) return;
        refreshIssues();
        refreshSelectedIssue();
        refreshTimeline();
        refreshFieldOptions();
        workspaceDataVersion_ = version;
    } catch (const std::exception&) {
        // The next timer tick can retry while a second process holds the database.
    }
}

bool AppController::saveTimelineEntry(const QString& id, const QString& type,
                                      const QString& content,
                                      const QString& occurredAt, qint64 expectedUpdatedAt) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        const auto timeText = occurredAt.trimmed();
        const auto occurred = QDateTime::fromString(
            timeText, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (!occurred.isValid()) {
            throw std::runtime_error("记录时间格式应为 yyyy-MM-dd HH:mm:ss");
        }
        if (occurred > QDateTime::currentDateTime()) {
            throw std::runtime_error("记录时间不能晚于当前时间");
        }
        auto occurredAtMs = occurred.toMSecsSinceEpoch();
        for (const auto& value : timelineView_.loaded()) {
            const auto entry = value.toMap();
            if (entry.value(QStringLiteral("id")).toString() == id &&
                entry.value(QStringLiteral("occurredAt")).toString() == timeText) {
                occurredAtMs = entry.value(QStringLiteral("occurredAtMs")).toLongLong();
                break;
            }
        }
        store_->updateTimelineEntry(id.toUtf8().toStdString(),
                                    type.toUtf8().toStdString(),
                                    content.trimmed().toUtf8().toStdString(),
                                    occurredAtMs, expectedUpdatedAt);
        drafts_.forget("entry_edit." + id);
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("跟踪记录已更新"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("更新失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::deleteTimelineEntry(const QString& id) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        store_->softDeleteTimelineEntry(id.toUtf8().toStdString());
        refreshAfterTimelineChange();
        refreshTrash();
        setStatus(QStringLiteral("跟踪记录已删除"));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("删除失败：") + QString::fromUtf8(error.what()));
    }
}

bool AppController::restoreTimelineEntry(const QString& id) {
    try {
        if (!store_ || id.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要恢复的记录");
        }
        store_->restoreTimelineEntry(id.toUtf8().toStdString());
        refreshIssues();
        refreshTrash();
        refreshTimeline();
        refreshSelectedIssue();
        setStatus(QStringLiteral("事件记录已从回收站恢复"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("恢复失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::permanentlyDeleteTimelineEntry(const QString& id) {
    try {
        if (!store_ || id.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要永久删除的记录");
        }
        if (!flushDrafts()) return false;
        const bool clean = store_->permanentlyDeleteTimelineEntry(id.toUtf8().toStdString());
        refreshIssues();
        refreshTrash();
        refreshTimeline();
        refreshSelectedIssue();
        setStatus(clean ? QStringLiteral("事件记录及其附件已永久删除") :
                  QStringLiteral("已删除，仍有附件待清理，下次打开工作区将重试"));
        return true;
    } catch (const std::exception& error) {
        refreshTrash();
        setStatus(QStringLiteral("永久删除失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::pasteScreenshot(const QString& timelineEntryId) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        const auto image = QGuiApplication::clipboard()->image();
        if (image.isNull()) throw std::runtime_error("剪贴板中没有图片");
        QByteArray bytes;
        QBuffer buffer(&bytes);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
            throw std::runtime_error("无法编码剪贴板图片");
        }
        const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)
                              .toHex().toStdString();
        const auto now = QDateTime::currentDateTime().toString(
            QStringLiteral("yyyyMMdd-HHmmss"));
        static_cast<void>(store_->addAttachment(
            timelineEntryId.toUtf8().toStdString(),
            QStringLiteral("截图-%1.png").arg(now).toUtf8().toStdString(),
            "image/png", hash,
            {reinterpret_cast<const unsigned char*>(bytes.constData()),
             static_cast<std::size_t>(bytes.size())}));
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("截图已保存到工作区"));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("粘贴失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::attachFile(const QString& timelineEntryId,
                               const QUrl& sourceFile) {
    try {
        if (!store_ || !sourceFile.isLocalFile()) {
            throw std::runtime_error("请选择本地文件");
        }
        QFile file(sourceFile.toLocalFile());
        if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("无法读取附件");
        constexpr qint64 maximumSize = 100 * 1024 * 1024;
        if (file.size() > maximumSize) throw std::runtime_error("单个附件不能超过 100 MB");
        const auto bytes = file.readAll();
        const auto info = QFileInfo(file);
        const auto mime = QMimeDatabase{}.mimeTypeForFile(info).name();
        const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)
                              .toHex().toStdString();
        static_cast<void>(store_->addAttachment(
            timelineEntryId.toUtf8().toStdString(),
            info.fileName().toUtf8().toStdString(), mime.toUtf8().toStdString(), hash,
            {reinterpret_cast<const unsigned char*>(bytes.constData()),
             static_cast<std::size_t>(bytes.size())}));
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("附件已复制到工作区"));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("添加附件失败：") + QString::fromUtf8(error.what()));
    }
}

bool AppController::attachText(const QString& timelineEntryId,
                               const QString& displayName,
                               const QString& content) {
    try {
        if (!store_ || timelineEntryId.trimmed().isEmpty()) {
            throw std::runtime_error("请先选择一条事件记录");
        }
        auto name = displayName.trimmed();
        if (name.isEmpty()) throw std::runtime_error("请输入附件名称");
        if (!name.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive)) {
            name += QStringLiteral(".txt");
        }
        const auto bytes = content.toUtf8();
        if (bytes.isEmpty()) throw std::runtime_error("请输入要保存的文本");
        if (bytes.size() > 10 * 1024 * 1024) {
            throw std::runtime_error("文本附件不能超过 10 MB");
        }
        const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)
                              .toHex().toStdString();
        static_cast<void>(store_->addAttachment(
            timelineEntryId.toUtf8().toStdString(), name.toUtf8().toStdString(),
            "text/plain; charset=utf-8", hash,
            {reinterpret_cast<const unsigned char*>(bytes.constData()),
             static_cast<std::size_t>(bytes.size())}));
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("文本已保存为附件：") + name);
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("保存文本附件失败：") +
                  QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::renameAttachment(const QString& id,
                                     const QString& displayName) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        const auto name = displayName.trimmed();
        if (name.isEmpty()) throw std::runtime_error("附件显示名称不能为空");
        store_->renameAttachment(id.toUtf8().toStdString(),
                                 name.toUtf8().toStdString());
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("附件显示名称已更新"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("重命名附件失败：") +
                  QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::copyAttachmentAbsolutePath(const QString& id) {
    QUrl file;
    const auto findUrl = [&id](const QVariantList& attachments) {
        for (const auto& value : attachments) {
            const auto item = value.toMap();
            if (!id.isEmpty() && item.value(QStringLiteral("id")).toString() == id)
                return item.value(QStringLiteral("url")).toUrl();
        }
        return QUrl{};
    };
    for (const auto& value : timelineView_.loaded()) {
        file = findUrl(value.toMap().value(QStringLiteral("attachments")).toList());
        if (!file.isEmpty()) break;
    }
    if (file.isEmpty()) file = findUrl(descriptionAttachments_);

    const QFileInfo attachment(file.toLocalFile());
    const auto canonicalAttachment = attachment.canonicalFilePath();
    const auto canonicalWorkspace = QFileInfo(workspacePath_).canonicalFilePath();
    if (!file.isLocalFile() || !attachment.isFile() ||
        canonicalAttachment.isEmpty() || canonicalWorkspace.isEmpty() ||
        !localPathIsWithin(canonicalAttachment, canonicalWorkspace)) {
        setStatus(QStringLiteral("无法复制无效的附件路径"));
        return false;
    }

    auto* clipboard = QGuiApplication::clipboard();
    if (!clipboard) {
        setStatus(QStringLiteral("系统剪贴板不可用"));
        return false;
    }
    const auto path = QDir::toNativeSeparators(attachment.absoluteFilePath());
    clipboard->setText(path, QClipboard::Clipboard);
    if (clipboard->text(QClipboard::Clipboard) != path) {
        setStatus(QStringLiteral("无法写入系统剪贴板，请重试"));
        return false;
    }
    setStatus(QStringLiteral("附件绝对路径已复制"));
    return true;
}

void AppController::openAttachment(const QUrl& file) {
    if (!file.isLocalFile() || !QDesktopServices::openUrl(file)) {
        setStatus(QStringLiteral("无法使用系统默认程序打开附件"));
    }
}

void AppController::deleteAttachment(const QString& id) {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        store_->softDeleteAttachment(id.toUtf8().toStdString());
        refreshAfterTimelineChange();
        setStatus(QStringLiteral("附件已从事件中隐藏，原文件仍保留"));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("删除附件失败：") + QString::fromUtf8(error.what()));
    }
}

bool AppController::addDescriptionClipboardImage() {
    try {
        if (!store_ || selectedIssue_.isEmpty()) throw std::runtime_error("请先选择一个事件");
        const auto image = QGuiApplication::clipboard()->image();
        if (image.isNull()) throw std::runtime_error("剪贴板中没有图片");
        QByteArray bytes;
        QBuffer buffer(&bytes);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
            throw std::runtime_error("无法编码剪贴板图片");
        const auto name = QStringLiteral("事件描述-%1.png").arg(
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
        event_service::addDescriptionImage(*store_, toUtf8(selectedIssue_, "id"),
                                           {name, QStringLiteral("image/png"), bytes});
        refreshDescriptionAttachments();
        refreshIssues();
        setStatus(QStringLiteral("图片已加入事件描述"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("添加描述图片失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::addDescriptionImage(const QUrl& sourceFile) {
    try {
        if (!store_ || selectedIssue_.isEmpty() || !sourceFile.isLocalFile())
            throw std::runtime_error("请选择本地图片");
        QFile file(sourceFile.toLocalFile());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 100LL * 1024 * 1024)
            throw std::runtime_error("无法读取图片或图片超过 100 MB");
        const auto mime = QMimeDatabase{}.mimeTypeForFile(file.fileName()).name();
        event_service::addDescriptionImage(*store_, toUtf8(selectedIssue_, "id"),
                                           {QFileInfo(file).fileName(), mime, file.readAll()});
        refreshDescriptionAttachments();
        refreshIssues();
        setStatus(QStringLiteral("图片已加入事件描述"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("添加描述图片失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

static QVariantMap quickImageRow(QString id, QString name, QString mime, const QByteArray& bytes) {
    QImage image = QImage::fromData(bytes);
    QByteArray preview;
    QBuffer buffer(&preview);
    QString url;
    if (!image.isNull() && buffer.open(QIODevice::WriteOnly) &&
        image.scaled(280, 180, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&buffer, "PNG"))
        url = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(preview.toBase64());
    return {{"id", id}, {"name", name}, {"mime", mime}, {"bytes", bytes}, {"url", url}};
}

void AppController::stageQuickImage(const QString& name, const QString& mime, const QByteArray& bytes) {
    if (!store_) throw std::runtime_error("工作区尚未打开");
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto row = quickImageRow(id, name, mime, bytes);
    store_->addQuickImage({id.toStdString(), name.toStdString(), mime.toStdString(), bytes.toStdString()});
    quickDescriptionImages_.append(row);
    emit quickDescriptionImagesChanged();
}

QVariantMap AppController::loadQuickDraft() {
    if (!store_ || !flushDrafts()) return {};
    try {
        const auto json = store_->workspaceValue("quick_form");
        auto values = json ? QJsonDocument::fromJson(QByteArray::fromStdString(*json)).object().toVariantMap()
                           : QVariantMap{};
        if (!values.contains("priority")) values.insert("priority", "normal");
        QVariantList images;
        for (const auto& file : store_->quickImages())
            images.append(quickImageRow(fromUtf8(file.id), fromUtf8(file.name), fromUtf8(file.mime),
                                        QByteArray::fromStdString(file.bytes)));
        quickDescriptionImages_ = std::move(images);
        emit quickDescriptionImagesChanged();
        return values;
    } catch (const std::exception& e) {
        setStatus(QStringLiteral("恢复快速记录失败：") + QString::fromUtf8(e.what()));
        return {};
    }
}

void AppController::queueQuickDraft(const QVariantMap& values) {
    if (!store_) return;
    drafts_.queueForm("quick_form", values);
}

bool AppController::discardQuickDraft() {
    if (!store_) return false;
    try {
        store_->discardQuickDraft();
        drafts_.forget("quick_form");
        clearQuickDescriptionImages();
        return true;
    } catch (const std::exception& e) {
        setStatus(QStringLiteral("放弃草稿失败：") + QString::fromUtf8(e.what()));
        return false;
    }
}

bool AppController::addQuickDescriptionClipboardImage() {
    try {
        const auto image = QGuiApplication::clipboard()->image();
        if (image.isNull()) throw std::runtime_error("剪贴板中没有图片");
        QByteArray bytes;
        QBuffer buffer(&bytes);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
            throw std::runtime_error("无法编码剪贴板图片");
        }
        const auto name = QStringLiteral("事件描述-%1.png").arg(
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
        stageQuickImage(name, QStringLiteral("image/png"), bytes);
        setStatus(QStringLiteral("图片已加入快速记录草稿"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("添加描述图片失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::addQuickDescriptionImage(const QUrl& sourceFile) {
    try {
        if (!sourceFile.isLocalFile()) throw std::runtime_error("请选择本地图片");
        QFile file(sourceFile.toLocalFile());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 100LL * 1024 * 1024) {
            throw std::runtime_error("无法读取图片或图片超过 100 MB");
        }
        const auto mime = QMimeDatabase{}.mimeTypeForFile(file.fileName()).name();
        if (!mime.startsWith(QStringLiteral("image/"))) {
            throw std::runtime_error("文件不是图片");
        }
        const auto bytes = file.readAll();
        stageQuickImage(QFileInfo(file).fileName(), mime, bytes);
        setStatus(QStringLiteral("图片已加入快速记录草稿"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("添加描述图片失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::removeQuickDescriptionImage(const QString& id) {
    for (qsizetype index = quickDescriptionImages_.size() - 1; index >= 0; --index) {
        if (quickDescriptionImages_.at(index).toMap().value(QStringLiteral("id")).toString() == id) {
            try {
                if (!store_) return;
                store_->removeQuickImage(id.toStdString());
            } catch (const std::exception& e) {
                setStatus(QStringLiteral("移除图片失败：") + QString::fromUtf8(e.what()));
                return;
            }
            quickDescriptionImages_.removeAt(index);
            emit quickDescriptionImagesChanged();
            break;
        }
    }
}

void AppController::clearQuickDescriptionImages() {
    if (quickDescriptionImages_.isEmpty()) return;
    quickDescriptionImages_.clear();
    emit quickDescriptionImagesChanged();
}

void AppController::chooseWorkspace(const QUrl& folder) {
    if (folder.isLocalFile()) openWorkspace(folder.toLocalFile());
}

issuetrace::IssueQuery AppController::managementQuery() const {
    auto query = activeQuery_;
    if (managementDays_ > 0) {
        const auto today = QDate::currentDate();
        query.since = today.addDays(1 - managementDays_).startOfDay().toMSecsSinceEpoch();
        query.until = today.addDays(1).startOfDay().toMSecsSinceEpoch();
    }
    // Ignore UI selections that don't constrain the result set.
    if (query.service.empty() && query.assignee.empty() && query.version.empty())
        query.exactFields = false;
    if (query.terms.empty() && query.text.empty()) query.scope.clear();
    if (!managementDays_) query.createdRange = false;
    return query;
}

QVariantList AppController::issueRows(const std::vector<issuetrace::StoredIssue>& issues) const {
    QVariantList rows;
    rows.reserve(issues.size());
    for (const auto& issue : issues) rows.push_back(toVariantMap(issue));
    return rows;
}

void AppController::refreshManagementList() {
    publishManagement(issueRows(store_->searchIssues(managementQuery())));
}

void AppController::publishManagement(QVariantList rows) {
    if (managementModel_.rows() == rows) return;
    emit issuesAboutToChange();
    managementModel_.replace(std::move(rows));
    emit issuesChanged();
}

void AppController::refreshIssues() {
    if (!store_) return;
    ++searchGeneration_;
    searchPending_ = false;
    try {
        listProgress_ = store_->currentProgressByIssue();
        const auto query = managementQuery();
        const issuetrace::IssueQuery unfiltered;
        const auto all = store_->searchIssues(unfiltered);
        auto management = query == unfiltered ? issueRows(all) : issueRows(store_->searchIssues(query));
        // QVariantList shares storage until modified. The two views keep independent filters.
        if (query == editorQuery_) publishEditor(management);
        else if (editorQuery_ == unfiltered) publishEditor(issueRows(all));
        else refreshEditorIssues();
        publishManagement(std::move(management));
        QVariantList calendar;
        calendar.reserve(all.size());
        for (const auto& issue : all) {
            calendar.push_back(QVariantMap{
                {QStringLiteral("id"), fromUtf8(issue.id)},
                {QStringLiteral("title"), fromUtf8(issue.title)},
                {QStringLiteral("status"), fromUtf8(issue.status)},
                {QStringLiteral("group_name"), fromUtf8(issue.groupName)},
                {QStringLiteral("createdAt"),
                 QDateTime::fromMSecsSinceEpoch(issue.createdAt).toString(
                     QStringLiteral("yyyy-MM-dd HH:mm"))},
                {QStringLiteral("createdAtMs"),
                 static_cast<qlonglong>(issue.createdAt)},
                {QStringLiteral("resolvedAt"), issue.resolvedAt
                    ? QDateTime::fromMSecsSinceEpoch(*issue.resolvedAt).toString(
                          QStringLiteral("yyyy-MM-dd HH:mm"))
                    : QString{}},
                {QStringLiteral("resolvedAtMs"),
                 issue.resolvedAt
                     ? QVariant::fromValue(static_cast<qlonglong>(*issue.resolvedAt))
                     : QVariant{}}});
        }
        if (calendarIssues_ != calendar) {
            calendarIssues_ = std::move(calendar);
            emit calendarIssuesChanged();
        }
        refreshIssueGroups(all);
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("读取失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::refreshTrash() {
    QVariantList deletedIssues;
    QVariantList deletedEntries;
    if (store_) {
        try {
            QHash<QString, QString> issueTitles;
            for (const auto& issue : store_->listIssues()) {
                issueTitles.insert(fromUtf8(issue.id), fromUtf8(issue.title));
            }
            for (const auto& issue : store_->listDeletedIssues()) {
                issueTitles.insert(fromUtf8(issue.id), fromUtf8(issue.title));
                deletedIssues.push_back(toVariantMap(issue));
            }
            for (const auto& entry : store_->listDeletedTimelineEntries()) {
                const auto issueId = fromUtf8(entry.issueId);
                deletedEntries.push_back(QVariantMap{
                    {QStringLiteral("id"), fromUtf8(entry.id)},
                    {QStringLiteral("issueId"), issueId},
                    {QStringLiteral("issueTitle"), issueTitles.value(issueId)},
                    {QStringLiteral("type"), fromUtf8(entry.type)},
                    {QStringLiteral("content"), fromUtf8(entry.contentMarkdown)},
                    {QStringLiteral("occurredAt"),
                     QDateTime::fromMSecsSinceEpoch(entry.occurredAt).toString(
                         QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
                    {QStringLiteral("deletedAt"), entry.deletedAt
                         ? QDateTime::fromMSecsSinceEpoch(*entry.deletedAt).toString(
                               QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                         : QString{}}});
            }
        } catch (const std::exception& error) {
            setStatus(QStringLiteral("读取回收站失败：") + QString::fromUtf8(error.what()));
        }
    }
    trashIssues_ = std::move(deletedIssues);
    trashTimelineEntries_ = std::move(deletedEntries);
    emit trashChanged();
}

void AppController::refreshEditorIssues() {
    if (store_) publishEditor(issueRows(store_->searchIssues(editorQuery_)));
}

void AppController::publishEditor(QVariantList rows) {
    if (editorIssues_ != rows) {
        editorIssues_ = std::move(rows);
        emit editorIssuesChanged();
    }
    refreshWorklists();
}

void AppController::refreshIssueGroups(const std::vector<issuetrace::StoredIssue>& all) {
    auto groups = buildIssueGroups(all, store_->workspaceValue("group_order.v1"));
    if (issueGroups_ == groups) return;
    issueGroups_ = std::move(groups);
    emit issueGroupsChanged();
}

void AppController::refreshWorklists() {
    auto next = buildWorklists(editorIssues_, QDateTime::currentDateTime());
    if (worklists_ == next) return;
    worklists_ = std::move(next);
    emit worklistsChanged();
}

bool AppController::setSelectedIssueStatus(const QString& status) {
    try {
        if (!store_ || selectedIssue_.isEmpty()) {
            throw std::runtime_error("请先选择一个事件");
        }
        static const QSet<QString> allowedStatuses{
            QStringLiteral("pending"), QStringLiteral("investigating"),
            QStringLiteral("waiting"), QStringLiteral("completed")};
        if (!allowedStatuses.contains(status)) {
            throw std::runtime_error("事件状态无效");
        }

        const auto id = toUtf8(selectedIssue_, "id");
        auto issue = store_->findIssue(id);
        if (!issue) throw std::runtime_error("事件不存在或已删除");
        const auto nextStatus = status.toUtf8().toStdString();
        if (issue->status != nextStatus) {
            const auto expected = *issue;
            const auto transitionAt = QDateTime::currentMSecsSinceEpoch();
            issue->status = nextStatus;
            issue->statusChangedAt = transitionAt;
            if (issue->status == "completed") {
                issue->resolvedAt = transitionAt;
                issue->remindAt.reset();
            } else {
                issue->resolvedAt.reset();
            }
            store_->updateIssue(*issue, &expected);
        }

        const auto saved = store_->findIssue(id);
        if (!saved) throw std::runtime_error("状态保存后无法重新读取事件");
        setSelected(*saved);
        refreshIssues();
        setStatus(QStringLiteral("事件状态已更新为：") + statusDisplayName(status));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("状态更新失败：") + QString::fromUtf8(error.what()));
        // A checkable QML button changes its local state before invoking this
        // method. Re-notify the unchanged projection so a failed write rolls
        // the button group back to the persisted status immediately.
        emit selectedIssueChanged();
        return false;
    }
}

bool AppController::remindSelectedIssueIn(const int minutes) {
    try {
        if (!store_ || selectedIssue_.isEmpty() || minutes <= 0) {
            throw std::runtime_error("提醒时间无效");
        }
        const auto id = toUtf8(selectedIssue_, "id");
        auto issue = store_->findIssue(id);
        if (!issue) throw std::runtime_error("事件不存在");
        const auto remindAt = QDateTime::currentMSecsSinceEpoch() +
                              static_cast<qint64>(minutes) * 60000;
        store_->setIssueReminder(id, remindAt);
        notifiedReminders_.remove(fromUtf8(id));
        const auto saved = store_->findIssue(id);
        if (!saved) throw std::runtime_error("提醒保存后无法重新读取事件");
        setSelected(*saved);
        refreshIssues();
        setStatus(QStringLiteral("提醒已设置：%1")
                      .arg(QDateTime::fromMSecsSinceEpoch(remindAt)
                               .toString(QStringLiteral("yyyy-MM-dd HH:mm"))));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("设置提醒失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::remindSelectedIssueAt(const QString& localDateTime) {
    try {
        if (!store_ || selectedIssue_.isEmpty()) {
            throw std::runtime_error("请先选择一个事件");
        }
        const auto value = localDateTime.trimmed();
        const auto format = QStringLiteral("yyyy-MM-dd HH:mm");
        const auto parsed = QDateTime::fromString(value, format);
        if (!parsed.isValid() || parsed.toString(format) != value) {
            throw std::runtime_error("请输入 yyyy-MM-dd HH:mm 格式的时间");
        }
        const QDateTime target(parsed.date(), parsed.time(),
                               QTimeZone::systemTimeZone());
        if (!target.isValid()) throw std::runtime_error("该本地时间不存在");
        const auto remindAt = target.toMSecsSinceEpoch();
        if (remindAt <= QDateTime::currentMSecsSinceEpoch()) {
            throw std::runtime_error("提醒时间必须晚于当前时间");
        }

        const auto id = toUtf8(selectedIssue_, "id");
        if (!store_->findIssue(id)) throw std::runtime_error("事件不存在");
        store_->setIssueReminder(id, remindAt);
        notifiedReminders_.remove(fromUtf8(id));
        const auto saved = store_->findIssue(id);
        if (!saved) throw std::runtime_error("提醒保存后无法重新读取事件");
        setSelected(*saved);
        refreshIssues();
        setStatus(QStringLiteral("提醒已设置：%1").arg(target.toString(format)));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("设置提醒失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::clearSelectedIssueReminder() {
    try {
        if (!store_ || selectedIssue_.isEmpty()) return false;
        const auto id = toUtf8(selectedIssue_, "id");
        auto issue = store_->findIssue(id);
        if (!issue) throw std::runtime_error("事件不存在");
        store_->setIssueReminder(id, std::nullopt);
        notifiedReminders_.remove(fromUtf8(id));
        const auto saved = store_->findIssue(id);
        if (!saved) throw std::runtime_error("提醒取消后无法重新读取事件");
        setSelected(*saved);
        refreshIssues();
        setStatus(QStringLiteral("提醒已取消"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("取消提醒失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

QStringList AppController::otherRunningTimers() {
    QStringList titles;
    if (!store_) return titles;
    try {
        issuetrace::IssueQuery query;
        query.quickView = "running";
        for (const auto& issue : store_->searchIssues(query))
            if (issue.id != toUtf8(selectedIssue_, "id")) titles.append(fromUtf8(issue.title));
    } catch (const std::exception& e) {
        setStatus(QStringLiteral("读取计时失败：") + QString::fromUtf8(e.what()));
        return {QStringLiteral("无法确认其他事件的计时状态")};
    }
    return titles;
}

bool AppController::startSelectedIssueTimer(bool pauseOthers) {
    try {
        if (!store_ || selectedIssue_.isEmpty()) throw std::runtime_error("请先选择一个事件");
        const auto id = toUtf8(selectedIssue_, "id");
        store_->startIssueTimer(id, pauseOthers);
        if (const auto issue = store_->findIssue(id)) setSelected(*issue);
        refreshIssues();
        setStatus(QStringLiteral("事件计时已开始"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("开始计时失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::pauseSelectedIssueTimer() {
    try {
        if (!store_ || selectedIssue_.isEmpty()) throw std::runtime_error("请先选择一个事件");
        const auto id = toUtf8(selectedIssue_, "id");
        store_->pauseIssueTimer(id);
        if (const auto issue = store_->findIssue(id)) setSelected(*issue);
        refreshIssues();
        setStatus(QStringLiteral("事件计时已暂停"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("暂停计时失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::setSelectedIssueTrackedDuration(const int hours,
                                                    const int minutes) {
    try {
        if (!store_ || selectedIssue_.isEmpty()) {
            throw std::runtime_error("请先选择一个事件");
        }
        if (hours < 0 || minutes < 0 || minutes > 59) {
            throw std::runtime_error("请输入有效的小时和分钟");
        }
        const auto id = toUtf8(selectedIssue_, "id");
        const auto issue = store_->findIssue(id);
        if (!issue) throw std::runtime_error("事件不存在");
        if (issue->timerStartedAt) {
            throw std::runtime_error("请先暂停计时再修改累计处理时间");
        }
        constexpr std::int64_t millisecondsPerMinute = 60LL * 1000LL;
        const auto totalMinutes = static_cast<std::int64_t>(hours) * 60LL + minutes;
        store_->setIssueTrackedMilliseconds(id, totalMinutes * millisecondsPerMinute);
        const auto saved = store_->findIssue(id);
        if (!saved) throw std::runtime_error("计时数据保存后无法重新读取事件");
        setSelected(*saved);
        refreshIssues();
        setStatus(QStringLiteral("累计处理时间已更新为 %1 小时 %2 分钟")
                      .arg(hours)
                      .arg(minutes));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("修改计时数据失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::addSelectedIssueTimeSession(const QString& startedAt,
                                                const QString& endedAt) {
    try {
        if (!store_ || selectedIssue_.isEmpty()) {
            throw std::runtime_error("请先选择一个事件");
        }
        const auto start = parseLocalTimestamp(startedAt, "开始时间");
        const auto end = parseLocalTimestamp(endedAt, "暂停时间");
        static_cast<void>(store_->createIssueTimeSession(
            toUtf8(selectedIssue_, "id"), start, end));
        refreshSelectedIssue();
        refreshIssues();
        setStatus(QStringLiteral("计时段已新增，累计处理时间已同步"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("新增计时段失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::saveSelectedIssueTimeSession(const QString& sessionId,
                                                 const QString& startedAt,
                                                 const QString& endedAt) {
    try {
        if (!store_ || selectedIssue_.isEmpty() || sessionId.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要修改的计时段");
        }
        const auto start = parseLocalTimestamp(startedAt, "开始时间");
        const auto end = parseLocalTimestamp(endedAt, "暂停时间");
        store_->updateIssueTimeSession(
            sessionId.toUtf8().toStdString(), start, end);
        refreshSelectedIssue();
        refreshIssues();
        setStatus(start == end
            ? QStringLiteral("零时长计时段已删除，累计处理时间已同步")
            : QStringLiteral("计时段已保存，累计处理时间已同步"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("保存计时段失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

bool AppController::deleteSelectedIssueTimeSession(const QString& sessionId) {
    try {
        if (!store_ || selectedIssue_.isEmpty() || sessionId.trimmed().isEmpty()) {
            throw std::runtime_error("请选择要删除的计时段");
        }
        store_->deleteIssueTimeSession(sessionId.toUtf8().toStdString());
        refreshSelectedIssue();
        refreshIssues();
        setStatus(QStringLiteral("计时段已删除，累计处理时间已同步"));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("删除计时段失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

QVariantMap AppController::timeDistribution(const QString& startDate,
                                            const QString& endDate,
                                            const QString& dimension) const {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        return buildTimeDashboard(*store_, startDate, endDate, dimension,
                                  QDateTime::currentMSecsSinceEpoch());
    } catch (const std::exception& error) {
        return QVariantMap{
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), QString::fromUtf8(error.what())},
            {QStringLiteral("items"), QVariantList{}}};
    }
}

void AppController::checkReminders() {
    if (!store_) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto all = store_->listIssues();
    for (const auto& issue : all) {
        if (!issue.remindAt || *issue.remindAt > now || issue.status == "completed") continue;
        const auto key = fromUtf8(issue.id);
        if (notifiedReminders_.value(key, -1) == *issue.remindAt) continue;
        notifiedReminders_.insert(key, *issue.remindAt);
        emit reminderDue(fromUtf8(issue.id), fromUtf8(issue.title),
                         QStringLiteral("已到提醒时间，最近一次活动在 %1前")
                             .arg(elapsedText(issue.updatedAt, now)));
    }
    refreshWorklists();
}

bool AppController::clipboardHasImage() const {
    return !QGuiApplication::clipboard()->image().isNull();
}

QString AppController::clipboardText() const {
    return QGuiApplication::clipboard()->text();
}

QVariantMap AppController::loadEntryDrafts() {
    if (!store_) return {};
    try {
        return drafts_.entries(*store_);
    } catch (const std::exception& e) {
        setStatus(QStringLiteral("读取编辑草稿失败：") + QString::fromUtf8(e.what()));
        return {};
    }
}

void AppController::queueEntryDraft(const QString& id, const QVariantMap& draft) {
    if (!store_ || id.isEmpty()) return;
    const auto key = "entry_edit." + id;
    if (draft.isEmpty()) {
        drafts_.queue(key, {});
        flushDrafts();
    } else drafts_.queueForm(key, draft);
}

QString AppController::returnDraft(const QString& id, const QString& operation) {
    const auto key = DraftBuffer::returnKey(id, operation);
    if (!store_ || key.isEmpty()) return {};
    try {
        return drafts_.read(*store_, key);
    } catch (const std::exception& e) {
        setStatus(QStringLiteral("读取回传草稿失败：") + QString::fromUtf8(e.what()));
        return {};
    }
}

void AppController::queueReturnDraft(const QString& id, const QString& operation, const QString& text) {
    const auto key = DraftBuffer::returnKey(id, operation);
    if (!store_ || key.isEmpty()) return;
    drafts_.queue(key, text);
}

bool AppController::flushDrafts() {
    return writeDrafts(issuetrace::IssueStore::DraftWrite::Wait);
}

bool AppController::writeDrafts(issuetrace::IssueStore::DraftWrite mode) {
    try {
        drafts_.flush(store_.get(), mode);
        return true;
    } catch (const std::exception& e) {
        setStatus(QStringLiteral("编辑草稿未保存，请检查工作区：") + QString::fromUtf8(e.what()));
        return false;
    }
}

QVariantMap AppController::loadTimelineDraft(const QString& issueId) {
    if (!store_ || issueId.isEmpty()) return {};
    try {
        const auto value = drafts_.read(*store_, "timeline_draft." + issueId);
        return QJsonDocument::fromJson(value.toUtf8()).object().toVariantMap();
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("读取时间线草稿失败：") + QString::fromUtf8(error.what()));
        return {};
    }
}

void AppController::saveTimelineDraft(const QString& issueId,
                                      const QString& type,
                                      const QString& content) {
    if (!store_ || issueId.isEmpty()) return;
    drafts_.queueForm("timeline_draft." + issueId,
        {{"type", type}, {"content", content}, {"updatedAt", QDateTime::currentMSecsSinceEpoch()}});
    flushDrafts();
}

QVariantList AppController::previewTimeline(const QString& issueId, bool progressOnly) {
    QVariantList result;
    if (!store_) return result;
    try {
        for (const auto& row : store_->previewTimeline(issueId.toStdString(), progressOnly)) {
            result.append(QVariantMap{{"type", fromUtf8(row.type)}, {"content", fromUtf8(row.contentMarkdown)},
                {"time", QDateTime::fromMSecsSinceEpoch(row.occurredAt).toString("yyyy-MM-dd HH:mm")}});
        }
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("读取事件预览失败：") + QString::fromUtf8(error.what()));
    }
    return result;
}

void AppController::filterIssues(const QVariantMap& filters) {
    if (!store_) return;
    issuetrace::IssueQuery query;
    auto field = [&](const char* name) { return filters.value(name).toString().trimmed().toStdString(); };
    query.status = field("status");
    query.service = field("service");
    query.version = field("version");
    query.ticket = field("ticket");
    query.priority = field("priority");
    query.assignee = field("assignee");
    query.reporter = field("reporter");
    query.groupPath = field("group");
    query.tag = field("tags");
    query.scope = field("scope");
    query.sort = field("sort");
    query.quickView = field("view");
    const auto conclusion = field("conclusion");
    if (conclusion == "present") query.hasConclusion = true;
    else if (conclusion == "missing") query.hasConclusion = false;
    query.staleDays = query.quickView == "stale" ? 7 : 0;
    query.exactFields = filters.value("exactFields").toBool();
    query.minimumTrackedMinutes = std::max(0, filters.value("minimum").toInt());
    query.maximumTrackedMinutes = std::max(0, filters.value("maximum").toInt());
    query.createdRange = filters.value("dateField").toString() == "created";
    managementDays_ = filters.value("days").toInt();
    const auto text = filters.value("text").toString().trimmed();
    static const QRegularExpression pattern(R"rx("([^"]+)"|(\S+))rx");
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (query.terms.size() == 15) {
            query.terms.push_back(text.mid(match.capturedStart()).toStdString());
            break;
        }
        query.terms.push_back(match.captured(match.capturedLength(1) > 0 ? 1 : 2).toStdString());
    }
    try {
        activeQuery_ = std::move(query);
        ++searchGeneration_;
        searchPending_ = false;
        if (calendarIssues_.size() >= 250) {
            if (searchJob_) searchPending_ = true;
            else startSearch();
            return;
        }
        refreshManagementList();
        setStatus(QStringLiteral("已找到 %1 个事件").arg(managementModel_.rowCount()));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("检索失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::startSearch() {
    struct Result {
        std::vector<issuetrace::StoredIssue> rows;
        QString error;
    };
    const auto result = std::make_shared<Result>();
    const auto generation = searchGeneration_;
    auto* thread = QThread::create([result, path = store_->workspaceRoot(), query = managementQuery()] {
        try {
            result->rows = issuetrace::IssueStore::searchReadOnly(path, query);
        } catch (const std::exception& e) {
            result->error = QString::fromUtf8(e.what());
        }
    });
    thread->setParent(this);
    searchJob_ = thread;
    connect(thread, &QThread::finished, this, [this, thread, generation, result] {
        thread->wait();
        thread->deleteLater();
        searchJob_ = nullptr;
        // Only one reader at a time. Skip obsolete intermediate keystrokes.
        if (searchPending_ && store_) {
            searchPending_ = false;
            startSearch();
            return;
        }
        if (generation == searchGeneration_ && store_) {
            if (result->error.isEmpty()) {
                publishManagement(issueRows(result->rows));
                setStatus(QStringLiteral("已找到 %1 个事件").arg(managementModel_.rowCount()));
            } else setStatus(QStringLiteral("检索失败：") + result->error);
        }
        emit searchingChanged();
    });
    thread->start();
    emit searchingChanged();
}

void AppController::filterEditorIssues(const QString& priority,
                                       const QString& sort,
                                       const QString& text) {
    editorQuery_ = {};
    editorQuery_.priority = priority.toUtf8().toStdString();
    editorQuery_.sort = sort.isEmpty() ? "updated_desc" : sort.toUtf8().toStdString();
    editorQuery_.text = text.trimmed().toUtf8().toStdString();
    refreshEditorIssues();
}

void AppController::exportMarkdown(const QUrl& destination) {
    try {
        if (!store_ || selectedIssue_.isEmpty() || !destination.isLocalFile()) {
            throw std::runtime_error("请选择导出目录和事件");
        }
        const auto issueId = toUtf8(selectedIssue_, "id");
        const auto issue = store_->findIssue(issueId);
        if (!issue) throw std::runtime_error("事件不存在或已删除");
        QFile templateFile(
            QStringLiteral(":/issuetrace/resources/templates/summaries/default-summary.md"));
        if (!templateFile.open(QIODevice::ReadOnly)) {
            throw std::runtime_error("无法读取内置总结模板");
        }
        const auto target = IssueExportService::exportMarkdown(
            *store_, *issue, activeTemplate_, templateFile.readAll(),
            nativePath(destination.toLocalFile()));
#ifdef _WIN32
        const auto display = QString::fromStdWString(target.wstring());
#else
        const auto display = QString::fromUtf8(target.string());
#endif
        setStatus(QStringLiteral("Markdown 已导出：") + QDir::toNativeSeparators(display));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("导出失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::exportMarkdownToDefault() {
    if (defaultExportPath_.isEmpty()) {
        setStatus(QStringLiteral("请先设置默认导出目录"));
        return;
    }
    exportMarkdown(QUrl::fromLocalFile(defaultExportPath_));
}

bool AppController::setDefaultExportPath(const QUrl& destination) {
    try {
        if (!destination.isLocalFile()) throw std::runtime_error("请选择本地目录");
        const QFileInfo info(destination.toLocalFile());
        if (!info.exists() || !info.isDir()) {
            throw std::runtime_error("默认导出位置必须是已存在的目录");
        }
        const auto path = QDir::cleanPath(info.absoluteFilePath());
        if (path == defaultExportPath_) {
            setStatus(QStringLiteral("默认导出目录未变化"));
            return true;
        }
        defaultExportPath_ = path;
        QSettings{}.setValue(QStringLiteral("export/defaultPath"), path);
        emit defaultExportPathChanged();
        setStatus(QStringLiteral("默认导出目录已设置：") +
                  QDir::toNativeSeparators(path));
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("设置默认导出目录失败：") +
                  QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::clearDefaultExportPath() {
    if (defaultExportPath_.isEmpty()) return;
    defaultExportPath_.clear();
    QSettings{}.remove(QStringLiteral("export/defaultPath"));
    emit defaultExportPathChanged();
    setStatus(QStringLiteral("已清除默认导出目录"));
}

void AppController::exportHtml(const QUrl& destination, bool includeContent) {
    try {
        if (!store_ || !destination.isLocalFile()) throw std::runtime_error("请选择本地报告路径");
        if (searching()) throw std::runtime_error("请等待检索完成");
        const auto path = destination.toLocalFile();
        const auto events = store_->searchIssues(managementQuery());
        const auto& shown = managementModel_.rows();
        if (!std::equal(events.begin(), events.end(), shown.begin(), shown.end(),
                [](const auto& issue, const QVariant& row) {
                    return fromUtf8(issue.id) == row.toMap().value("id").toString();
                })) {
            refreshIssues();
            throw std::runtime_error("事件列表有变化，请核对刷新后的结果再导出");
        }
        html_report::write(*store_, events, path, includeContent);
        setStatus(QStringLiteral("已导出 HTML 报告（%1 项）：%2")
                      .arg(events.size()).arg(QDir::toNativeSeparators(path)));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("导出失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::exportXlsx(const QUrl& destination) {
    try {
        if (!store_ || !destination.isLocalFile()) {
            throw std::runtime_error("请选择 XLSX 保存位置");
        }
        const auto result = IssueExportService::exportXlsx(
            *store_, managementQuery(), activeTemplate_, nativePath(destination.toLocalFile()));
#ifdef _WIN32
        const auto display = QString::fromStdWString(result.path.wstring());
#else
        const auto display = QString::fromUtf8(result.path.string());
#endif
        setStatus(QStringLiteral("已导出当前筛选结果（%1 项）：%2")
                      .arg(result.issueCount)
                      .arg(QDir::toNativeSeparators(display)));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("导出失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::verifyWorkspace() {
    try {
        if (!store_) throw std::runtime_error("工作区尚未打开");
        const auto result = store_->verifyWorkspace();
        if (!result.ok) {
            throw std::runtime_error(result.errors.empty()
                ? "未知完整性错误" : result.errors.front());
        }
        setStatus(QStringLiteral("工作区完整：%1 个事件、%2 条记录、%3 个附件")
                      .arg(result.issueCount)
                      .arg(result.timelineCount)
                      .arg(result.attachmentCount));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("工作区验证失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::backupWorkspace(const QUrl& destination) {
    try {
        if (!store_ || !destination.isLocalFile()) {
            throw std::runtime_error("请选择备份保存位置");
        }
        if (!flushDrafts()) return;
        const auto path = store_->createBackup(nativePath(destination.toLocalFile()));
#ifdef _WIN32
        const auto display = QString::fromStdWString(path.wstring());
#else
        const auto display = QString::fromUtf8(path.string());
#endif
        setStatus(QStringLiteral("工作区备份已创建并验证：") +
                  QDir::toNativeSeparators(display));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("备份失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::restoreWorkspace(const QUrl& backupFolder) {
    const auto originalPath = workspacePath_;
    try {
        if (materialJob_) throw std::runtime_error("请等待材料操作完成后再恢复工作区");
        if (!store_ || !backupFolder.isLocalFile()) {
            throw std::runtime_error("请选择 IssueTrace 备份目录");
        }
        if (!flushDrafts()) return;
        const auto backup = nativePath(backupFolder.toLocalFile());
        const auto workspace = nativePath(workspacePath_);
        store_.reset();
        if (searchJob_) searchJob_->wait();
        const auto safetyBackup = issuetrace::IssueStore::restoreBackup(backup, workspace, true);
        openWorkspace(originalPath);
        if (!safetyBackup) {
            setStatus(QStringLiteral("工作区已恢复"));
            return;
        }
#ifdef _WIN32
        const auto safety = QString::fromStdWString(safetyBackup->wstring());
#else
        const auto safety = QString::fromUtf8(safetyBackup->string());
#endif
        setStatus(QStringLiteral("工作区已恢复；恢复前快照保存在：") +
                  QDir::toNativeSeparators(safety));
    } catch (const std::exception& error) {
        if (!store_ && !originalPath.isEmpty()) {
            try {
                store_ = std::make_unique<issuetrace::IssueStore>(nativePath(originalPath));
                refreshExternalChanges();
            } catch (const std::exception&) {
                // Keep the restore error and recovery location visible.
            }
        }
        setStatus(QStringLiteral("恢复失败：") + QString::fromUtf8(error.what()));
    }
}

void AppController::applyUpdate(const QUrl& archiveFile) {
    try {
        if (materialJob_) throw std::runtime_error("请等待材料操作完成后再升级");
        if (!store_ || !archiveFile.isLocalFile()) {
            throw std::runtime_error("请选择完整的 IssueTrace 发布压缩包");
        }
        const auto verification = store_->verifyWorkspace();
        if (!verification.ok) {
            throw std::runtime_error("工作区验证失败，已取消升级：" +
                                     verification.errors.front());
        }
        const auto packageRootPath = portablePackageRoot();
        if (packageRootPath.isEmpty()) {
            throw std::runtime_error(
                "当前是开发构建或便携目录不完整，不能执行目录内升级");
        }
        QDir packageRoot(packageRootPath);
#ifdef _WIN32
        const auto updaterSource = packageRoot.filePath(
            QStringLiteral("IssueTraceUpdater.exe"));
        const auto updaterName = QStringLiteral("IssueTraceUpdater-%1-%2.exe");
#else
        const auto updaterSource = packageRoot.filePath(
            QStringLiteral("bin/IssueTraceUpdater"));
        const auto updaterName = QStringLiteral("IssueTraceUpdater-%1-%2");
#endif
        if (!QFileInfo::exists(updaterSource)) {
            throw std::runtime_error("便携包缺少 IssueTraceUpdater");
        }
        const auto temporaryRoot = QStandardPaths::writableLocation(
            QStandardPaths::TempLocation);
        if (temporaryRoot.isEmpty()) throw std::runtime_error("无法定位临时目录");
        const auto updaterCopy = QDir(temporaryRoot).filePath(
            updaterName.arg(QCoreApplication::applicationPid())
                .arg(QUuid::createUuid().toString(QUuid::Id128).left(8)));
        if (!QFile::copy(updaterSource, updaterCopy)) {
            throw std::runtime_error("无法把升级帮助程序复制到临时目录");
        }
        QFile::setPermissions(updaterCopy, QFileDevice::ReadOwner |
            QFileDevice::WriteOwner | QFileDevice::ExeOwner |
            QFileDevice::ReadGroup | QFileDevice::ExeGroup |
            QFileDevice::ReadOther | QFileDevice::ExeOther);
        if (!flushDrafts()) return;
        const auto safetyBackup = store_->createBackup(
            nativePath(workspacePath_) / "backups");
        store_.reset();
        const auto executableRelative = packageRoot.relativeFilePath(
            QCoreApplication::applicationFilePath());
        const QStringList arguments{
            QStringLiteral("--archive"), archiveFile.toLocalFile(),
            QStringLiteral("--install-root"), packageRoot.absolutePath(),
            QStringLiteral("--executable"), executableRelative,
            QStringLiteral("--wait-pid"),
            QString::number(QCoreApplication::applicationPid())};
        qint64 updaterPid = 0;
        if (!QProcess::startDetached(updaterCopy, arguments, temporaryRoot,
                                     &updaterPid)) {
            store_ = std::make_unique<issuetrace::IssueStore>(nativePath(workspacePath_));
            QFile::remove(updaterCopy);
            throw std::runtime_error("无法启动升级帮助程序");
        }
#ifdef _WIN32
        const auto backupDisplay = QString::fromStdWString(safetyBackup.wstring());
#else
        const auto backupDisplay = QString::fromUtf8(safetyBackup.string());
#endif
        setStatus(QStringLiteral("升级已开始；工作区快照：") +
                  QDir::toNativeSeparators(backupDisplay));
        QTimer::singleShot(0, QCoreApplication::instance(), &QCoreApplication::quit);
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("升级未开始：") + QString::fromUtf8(error.what()));
    }
}

void AppController::openWorkspace(const QString& path) {
    try {
        if (materialJob_) throw std::runtime_error("请等待材料操作完成后再切换工作区");
        const auto packageRoot = portablePackageRoot();
        if (!packageRoot.isEmpty() && localPathIsWithin(path, packageRoot)) {
            throw std::runtime_error("工作区不能位于 IssueTrace 便携程序目录中");
        }
        if (!flushDrafts()) return;
        auto replacement = std::make_unique<issuetrace::IssueStore>(nativePath(path));
        workspaceDataVersion_ = replacement->dataVersion();
        store_ = std::move(replacement);
        clearQuickDescriptionImages();
        listProgress_.clear();
        activateFormTemplate(defaultTemplate_);
        workspacePath_ = QDir::toNativeSeparators(path);
        if (!qEnvironmentVariableIsSet("ISSUETRACE_WORKSPACE")) {
            QSettings{}.setValue(QStringLiteral("workspace/path"), workspacePath_);
        }
        selectedIssue_.clear();
        timelineView_ = {};
        selectedTimeSessions_.clear();
        descriptionAttachments_.clear();
        editorIssues_.clear();
        editorQuery_ = {};
        notifiedReminders_.clear();
        issueGroups_.clear();
        trashIssues_.clear();
        trashTimelineEntries_.clear();
        emit workspacePathChanged();
        emit selectedTimeSessionsChanged();
        emit selectedIssueChanged();
        emit timelineChanged();
        emit descriptionAttachmentsChanged();
        emit editorIssuesChanged();
        emit issueGroupsChanged();
        emit trashChanged();
        refreshIssues();
        refreshTrash();
        refreshFieldOptions();
        setStatus(QStringLiteral("工作区已就绪"));
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("无法打开工作区：") + QString::fromUtf8(error.what()));
    }
}

void AppController::setStatus(QString value) {
    if (status_ == value) return;
    status_ = std::move(value);
    emit statusChanged();
}

void AppController::setSelected(const issuetrace::StoredIssue& issue) {
    selectedIssue_ = toVariantMap(issue);
    if (const auto link = store_->relayLink(issue.id)) {
        selectedIssue_.insert("relayInstance", fromUtf8(link->instanceId));
        selectedIssue_.insert("relayEventId", QString::number(link->eventId));
        selectedIssue_.insert("relayRevision", qint64(link->revision));
        selectedIssue_.insert(QStringLiteral("relaySource"),
            QStringLiteral("Relay #%1 · r%2").arg(link->eventId).arg(link->revision));
    }
    selectedIssue_.insert(QStringLiteral("progress"), fromUtf8(store_->currentProgress(issue.id)));
    selectedIssue_.insert(QStringLiteral("formToken"), formToken(issue));
    emit selectedIssueChanged();
    refreshDescriptionAttachments();
    refreshSelectedTimeSessions();
}

void AppController::refreshAfterTimelineChange() {
    refreshTimeline();
    refreshIssues();
    refreshSelectedIssue();
}

void AppController::refreshSelectedIssue() {
    if (!store_ || selectedIssue_.isEmpty()) return;
    const auto id = toUtf8(selectedIssue_, "id");
    if (const auto issue = store_->findIssue(id)) setSelected(*issue);
}

void AppController::refreshDescriptionAttachments() {
    QVariantList values;
    if (store_ && !selectedIssue_.isEmpty()) {
        for (const auto& attachment : store_->listDescriptionAttachments(toUtf8(selectedIssue_, "id"))) {
            const auto absolute = nativePath(workspacePath_) / std::filesystem::path(attachment.relativePath);
#ifdef _WIN32
            const auto localPath = QString::fromStdWString(absolute.wstring());
#else
            const auto localPath = QString::fromUtf8(absolute.string());
#endif
            values.push_back(QVariantMap{{QStringLiteral("id"), fromUtf8(attachment.id)},
                {QStringLiteral("name"), fromUtf8(attachment.originalName)},
                {QStringLiteral("size"), qint64(attachment.byteSize)},
                {QStringLiteral("url"), QUrl::fromLocalFile(localPath)}});
        }
    }
    if (descriptionAttachments_ == values) return;
    descriptionAttachments_ = std::move(values);
    emit descriptionAttachmentsChanged();
}

void AppController::refreshSelectedTimeSessions() {
    QVariantList sessions;
    if (store_ && !selectedIssue_.isEmpty()) {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (const auto& session : store_->listIssueTimeSessions(
                 toUtf8(selectedIssue_, "id"))) {
            const auto end = session.endedAt.value_or(now);
            sessions.push_back(QVariantMap{
                {QStringLiteral("id"), fromUtf8(session.id)},
                {QStringLiteral("startedAt"),
                 QDateTime::fromMSecsSinceEpoch(session.startedAt).toString(
                     QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
                {QStringLiteral("startedAtMs"),
                 static_cast<qlonglong>(session.startedAt)},
                {QStringLiteral("endedAt"), session.endedAt
                    ? QDateTime::fromMSecsSinceEpoch(*session.endedAt).toString(
                          QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                    : QStringLiteral("计时中")},
                {QStringLiteral("endedAtMs"), session.endedAt
                    ? QVariant::fromValue(static_cast<qlonglong>(*session.endedAt))
                    : QVariant{}},
                {QStringLiteral("durationMilliseconds"),
                 std::max<qint64>(0, end - session.startedAt)},
                {QStringLiteral("running"), !session.endedAt.has_value()}});
        }
    }
    if (selectedTimeSessions_ == sessions) return;
    selectedTimeSessions_ = std::move(sessions);
    emit selectedTimeSessionsChanged();
}

QVariantList AppController::timeline() {
    if (!store_ || timelineView_.issueId() != selectedIssue_.value("id").toString()) return {};
    try {
        return timelineView_.complete(*store_);
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("读取完整时间线失败：") + QString::fromUtf8(error.what()));
        return {};
    }
}

void AppController::filterTimeline(const QString& term, const QString& type) {
    if (!store_ || timelineView_.issueId() != selectedIssue_.value("id").toString()) return;
    try {
        if (timelineView_.filter(*store_, term, type)) emit timelineChanged();
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("筛选时间线失败：") + QString::fromUtf8(error.what()));
    }
}

bool AppController::loadMoreTimeline() {
    if (!store_ || timelineView_.page().size() >= timelineView_.matches()) return false;
    try {
        refreshTimeline(true);
        return true;
    } catch (const std::exception& error) {
        setStatus(QStringLiteral("加载较早记录失败：") + QString::fromUtf8(error.what()));
        return false;
    }
}

void AppController::refreshTimeline(bool append) {
    const auto id = selectedIssue_.value("id").toString();
    if (store_ && !id.isEmpty()) timelineView_.refresh(*store_, id, append);
    else timelineView_ = {};
    emit timelineChanged();
}

QVariantMap AppController::toVariantMap(const issuetrace::StoredIssue& issue) const {
    QVariantMap result;
    result.insert(QStringLiteral("id"), fromUtf8(issue.id));
    if (!issue.searchExcerpt.empty()) result.insert("searchExcerpt", fromUtf8(issue.searchExcerpt));
    if (issue.relayEventId) result.insert("relayEventId", QString::number(*issue.relayEventId));
    result.insert(QStringLiteral("title"), fromUtf8(issue.title));
    result.insert(QStringLiteral("originalProblem"), fromUtf8(issue.originalProblem));
    result.insert(QStringLiteral("original_problem"), fromUtf8(issue.originalProblem));
    result.insert(QStringLiteral("reporter"), fromUtf8(issue.reporter));
    result.insert(QStringLiteral("assignee"), fromUtf8(issue.assignee));
    result.insert(QStringLiteral("service"), fromUtf8(issue.service));
    result.insert(QStringLiteral("version"), fromUtf8(issue.version));
    result.insert(QStringLiteral("ticket"), fromUtf8(issue.ticket));
    result.insert(QStringLiteral("status"), fromUtf8(issue.status));
    result.insert(QStringLiteral("priority"), fromUtf8(issue.priority));
    result.insert(QStringLiteral("group_name"), fromUtf8(issue.groupName));
    result.insert(QStringLiteral("groupDisplay"), issue.groupName.empty()
        ? QStringLiteral("默认分组") : fromUtf8(issue.groupName));
    result.insert(QStringLiteral("tags"), fromUtf8(issue.tags));
    result.insert(QStringLiteral("conclusion"), fromUtf8(issue.conclusion));
    const auto progress = listProgress_.find(issue.id);
    result.insert(QStringLiteral("progress"),
                  progress == listProgress_.end() ? QString{} : fromUtf8(progress->second));
    result.insert(QStringLiteral("resolved_at"),
                  issue.resolvedAt
                      ? QDateTime::fromMSecsSinceEpoch(*issue.resolvedAt).toString(
                            QStringLiteral("yyyy-MM-dd HH:mm"))
                      : QString{});
    result.insert(QStringLiteral("resolvedAtMs"),
                  issue.resolvedAt
                      ? QVariant::fromValue(static_cast<qlonglong>(*issue.resolvedAt))
                      : QVariant{});
    result.insert(QStringLiteral("updatedAt"),
                  QDateTime::fromMSecsSinceEpoch(issue.updatedAt).toString(
                      QStringLiteral("yyyy-MM-dd HH:mm")));
    result.insert(QStringLiteral("createdAt"),
                  QDateTime::fromMSecsSinceEpoch(issue.createdAt).toString(
                      QStringLiteral("yyyy-MM-dd HH:mm")));
    result.insert(QStringLiteral("created_at"), result.value(QStringLiteral("createdAt")));
    result.insert(QStringLiteral("createdAtMs"),
                  static_cast<qlonglong>(issue.createdAt));
    result.insert(QStringLiteral("updatedAtMs"),
                  static_cast<qlonglong>(issue.updatedAt));
    const auto now = QDateTime::currentMSecsSinceEpoch();
    result.insert(QStringLiteral("ageText"), elapsedText(issue.createdAt, now));
    result.insert(QStringLiteral("statusDurationText"), elapsedText(
        issue.statusChangedAt ? issue.statusChangedAt : issue.updatedAt, now));
    result.insert(QStringLiteral("inactiveText"), elapsedText(issue.updatedAt, now));
    result.insert(QStringLiteral("remindAt"), issue.remindAt
        ? QDateTime::fromMSecsSinceEpoch(*issue.remindAt).toString(
              QStringLiteral("yyyy-MM-dd HH:mm")) : QString{});
    if (issue.remindAt) result.insert(QStringLiteral("remindAtMs"), qlonglong(*issue.remindAt));
    result.insert(QStringLiteral("reminderDue"), issue.remindAt && *issue.remindAt <= now);
    result.insert(QStringLiteral("trackedMilliseconds"),
                  static_cast<qlonglong>(issue.trackedMilliseconds));
    result.insert(QStringLiteral("timerRunning"), issue.timerStartedAt.has_value());
    result.insert(QStringLiteral("timerStartedAtMs"),
                  static_cast<qlonglong>(issue.timerStartedAt.value_or(0)));
    result.insert(QStringLiteral("trackedTotalMilliseconds"),
        static_cast<qlonglong>(issue.trackedAt(now)));
    result.insert(QStringLiteral("deletedAt"), issue.deletedAt
        ? QDateTime::fromMSecsSinceEpoch(*issue.deletedAt).toString(
              QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString{});
    return result;
}

void AppController::refreshFieldOptions() {
    if (!store_) return;
    serviceOptions_.clear();
    versionOptions_.clear();
    reporterOptions_.clear();
    assigneeOptions_.clear();
    groupOptions_.clear();
    for (const auto& value : store_->distinctServices()) serviceOptions_.push_back(fromUtf8(value));
    for (const auto& value : store_->distinctVersions()) versionOptions_.push_back(fromUtf8(value));
    for (const auto& value : store_->distinctReporters()) reporterOptions_.push_back(fromUtf8(value));
    for (const auto& value : store_->distinctAssignees()) assigneeOptions_.push_back(fromUtf8(value));
    for (const auto& value : store_->distinctGroups()) groupOptions_.push_back(fromUtf8(value));
    emit fieldOptionsChanged();
}
