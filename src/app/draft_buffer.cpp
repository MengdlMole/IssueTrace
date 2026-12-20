#include "draft_buffer.hpp"

#include <QJsonDocument>
#include <QJsonObject>

namespace {
QByteArray encoded(const QVariant& value) {
    if (value.metaType().id() == QMetaType::QVariantMap)
        return QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact);
    return value.toString().toUtf8();
}
}  // namespace

DraftBuffer::DraftBuffer() {
    timer.setSingleShot(true);
    timer.setInterval(400);
}

void DraftBuffer::queue(const QString& key, const QString& text) {
    pending_[key.toStdString()] = text;
    if (!timer.isActive()) timer.start();
}

void DraftBuffer::queueForm(const QString& key, const QVariantMap& form) {
    // Share the Qt values while typing. Serialize only the last version at flush.
    pending_[key.toStdString()] = form;
    if (!timer.isActive()) timer.start();
}

void DraftBuffer::forget(const QString& key) {
    pending_.erase(key.toStdString());
}

void DraftBuffer::flush(issuetrace::IssueStore* store, issuetrace::IssueStore::DraftWrite mode) {
    timer.stop();
    if (pending_.empty()) return;
    if (!store) throw std::runtime_error("工作区尚未打开");
    std::unordered_map<std::string, std::string> batch;
    for (const auto& [key, value] : pending_) batch.emplace(key, encoded(value).toStdString());
    if (!store->saveDraftBatch(batch, mode)) {
        timer.start();
        return;
    }
    pending_.clear();
}

QString DraftBuffer::read(const issuetrace::IssueStore& store, const QString& key) const {
    const auto name = key.toStdString();
    if (auto it = pending_.find(name); it != pending_.end()) return QString::fromUtf8(encoded(it->second));
    return QString::fromStdString(store.workspaceValue(name).value_or(""));
}

bool DraftBuffer::hasText(const QString& key, bool stored) const {
    const auto it = pending_.find(key.toStdString());
    return it == pending_.end() ? stored : !QString::fromUtf8(encoded(it->second)).trimmed().isEmpty();
}

QVariantMap DraftBuffer::entries(const issuetrace::IssueStore& store) const {
    auto entries = store.entryDrafts();
    constexpr std::string_view prefix = "entry_edit.";
    for (const auto& [key, value] : pending_)
        if (key.starts_with(prefix)) entries[key.substr(prefix.size())] = encoded(value).toStdString();
    QVariantMap result;
    for (const auto& [id, json] : entries) {
        const auto obj = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
        if (obj.contains("content")) result.insert(QString::fromStdString(id), obj.toVariantMap());
    }
    return result;
}

QString DraftBuffer::returnKey(const QString& id, const QString& operation) {
    if (id.isEmpty() || (operation != "progress" && operation != "propose" && operation != "complete"))
        return {};
    return "return." + operation + "." + id;
}
