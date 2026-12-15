#include "local_materials.hpp"
#include "event_service.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QtEndian>
#include <zlib.h>

namespace local_materials {
namespace {

void require(bool valid) {
    if (!valid) throw std::invalid_argument("材料包不完整或格式不符，请使用 Relay 直接下载的 ZIP");
}

// Only accept the stored, single-disk ZIP layout produced by Relay. File names
// are lookup keys, never extraction destinations. Views borrow the input buffer.
QMap<QString, QByteArrayView> readEntries(QByteArrayView bytes) {
    const auto u16 = [&](qsizetype at) { return qFromLittleEndian<quint16>(bytes.data() + at); };
    const auto u32 = [&](qsizetype at) { return qFromLittleEndian<quint32>(bytes.data() + at); };
    const auto end = bytes.size() - 22;
    require(end >= 0 && u32(end) == 0x06054b50 && !u32(end + 4) && !u16(end + 20));
    const auto count = u16(end + 10);
    const qsizetype directory = u32(end + 16);
    require(count >= 5 && count <= 105 && u16(end + 8) == count &&
            directory + u32(end + 12) == end);
    qsizetype central = directory, local = 0;
    QMap<QString, QByteArrayView> entries;
    for (int i = 0; i < count; ++i) {
        require(central + 46 <= end && local + 30 <= directory &&
                u32(central) == 0x02014b50 && u32(local) == 0x04034b50 &&
                u32(central + 42) == local && !u16(central + 32) && !u16(central + 34) &&
                bytes.sliced(central + 6, 26) == bytes.sliced(local + 4, 26));
        const auto nameSize = u16(local + 26);
        const qsizetype size = u32(local + 18);
        require((u16(local + 6) & ~0x0800) == 0 && !u16(local + 8) && !u16(local + 28) &&
                u32(local + 22) == size && nameSize && nameSize <= 512 &&
                central + 46 + nameSize <= end && local + 30 + nameSize + size <= directory);
        const auto raw = bytes.sliced(local + 30, nameSize);
        require(raw == bytes.sliced(central + 46, nameSize) && raw.isValidUtf8());
        const auto name = QString::fromUtf8(raw);
        const auto body = bytes.sliced(local + 30 + nameSize, size);
        require(!entries.contains(name) && u32(local + 14) ==
                crc32(0, reinterpret_cast<const Bytef*>(body.data()), static_cast<uInt>(size)));
        entries.insert(name, body);
        central += 46 + nameSize;
        local += 30 + nameSize + size;
    }
    require(central == end && local == directory);
    return entries;
}
}

issuetrace::RelayImportResult importRelayArchive(issuetrace::IssueStore& store, const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("无法打开 Relay 材料包");
    return importRelayBytes(store, file.read(batchLimitBytes + 1), nullptr, {});
}

issuetrace::RelayImportResult importRelayBytes(issuetrace::IssueStore& store, const QByteArray& bytes,
    const issuetrace::RelayLink* expected, const QString& actor) {
    if (bytes.size() > batchLimitBytes) throw std::invalid_argument("材料包超过 100 MB");
    auto entries = readEntries(bytes);
    for (const auto& dir : {"attachment/", "logs/"})
        require(entries.contains(dir) && entries.take(dir).isEmpty());
    const auto manifest = entries.take("manifest.json");
    require(!manifest.isEmpty() && manifest.size() <= 1024 * 1024);
    const auto data = QJsonDocument::fromJson(manifest.toByteArray()).object();
    require(data["schema"] == "issuetrace.relay-material" && data["version"].toInt() == 1);
    const auto instance = data["instanceId"].toString();
    if (!QRegularExpression("^[a-f0-9]{32}\\z").match(instance).hasMatch())
        throw std::invalid_argument("缺少有效的 Relay 实例标识，请升级 Relay 后重新下载材料");
    const issuetrace::RelayLink source{instance.toStdString(), data["eventId"].toInteger(-1),
                                       data["revision"].toInteger(-1)};
    require(source.eventId > 0 && source.revision >= 0 && data["attachments"].isArray() &&
            data["tags"].isArray() && data["title"].isString());
    if (expected && (expected->instanceId != source.instanceId || expected->eventId != source.eventId ||
                     expected->revision != source.revision || data["handler"].toString() != actor))
        throw std::runtime_error("材料来源、处理人或版本发生变化，请刷新收件箱后重试");
    issuetrace::IssueDraft draft;
    draft.title = data["title"].toString().trimmed().toStdString();
    draft.reporter = data["reporterLabel"].toString(data["reporter"].toString()).toStdString();
    draft.assignee = data["handlerLabel"].toString(data["handler"].toString()).toStdString();
    draft.description = data["description"].toString().toStdString();
    draft.group = event_service::normalizedGroup(data["groupLabel"].toString(data["group"].toString()));
    QStringList tags;
    for (const auto& tag : data["tags"].toArray()) {
        require(tag.isString());
        tags.append(tag.toString());
    }
    draft.tags = event_service::normalizedTags(tags.join(','));
    std::vector<issuetrace::AttachmentInput> files;
    const QMimeDatabase mime;
    const auto add = [&](const QString& key, const QString& name, qint64 expected) {
        const auto body = entries.take(key);
        require(!body.isEmpty() && (expected < 0 || expected == body.size()));
        files.push_back({name.toStdString(), mime.mimeTypeForFile(name, QMimeDatabase::MatchExtension).name().toStdString(),
            QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex().toStdString(),
            {reinterpret_cast<const unsigned char*>(body.data()), static_cast<std::size_t>(body.size())}});
    };
    add("event.md", "event.md", -1);
    add("timeline.md", "timeline.md", -1);
    for (const auto& value : data["attachments"].toArray()) {
        const auto item = value.toObject();
        const auto name = item["name"].toString();
        const auto key = item["path"].toString();
        const auto kind = item["kind"].toString();
        const auto size = item["size"].toInteger(-1);
        require((kind == "log" || kind == "attachment") && size > 0 &&
                key.startsWith(kind == "log" ? "logs/" : "attachment/") && key.count('/') == 1 &&
                !key.contains('\\') && !key.endsWith("/..") && !key.endsWith("/.") &&
                !name.isEmpty() && name != "." && name != ".." && !name.contains('/') &&
                !name.contains('\\') && !name.contains(QChar::Null));
        add(key, name, size);
    }
    require(entries.isEmpty());
    QString note = QStringLiteral("Relay #%1 · r%2 · %3").arg(source.eventId).arg(source.revision)
                       .arg(QString::fromStdString(draft.title));
    for (const auto& key : {"progress", "conclusion"}) {
        const auto content = data[key].toString();
        if (!content.isEmpty()) note += QStringLiteral("\n\n") + content;
    }
    return store.importRelay(source, std::move(draft), note.toStdString(), files);
}

}  // namespace local_materials
