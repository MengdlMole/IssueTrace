// SPDX-License-Identifier: GPL-3.0-or-later
#include "material_export.hpp"

#include <array>
#include <cstdint>
#include <ctime>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace issuetrace::relay {
namespace {

using Json = nlohmann::json;

std::string utc(const Json& value) {
    if (value.is_null()) return "—";
    const auto seconds = value.get<std::time_t>();
    std::tm time{};
#ifdef _WIN32
    if (gmtime_s(&time, &seconds) != 0) throw std::runtime_error("Invalid export timestamp");
#else
    if (!gmtime_r(&seconds, &time)) throw std::runtime_error("Invalid export timestamp");
#endif
    char text[32];
    if (!std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%SZ", &time))
        throw std::runtime_error("Invalid export timestamp");
    return text;
}

std::string oneLine(std::string value) {
    for (auto& character : value) {
        if (character == '\r' || character == '\n') character = ' ';
    }
    return value;
}

struct File {
    std::string_view path;
    std::string contents;
};

void put16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value));
    out.push_back(static_cast<char>(value >> 8));
}

void put32(std::string& out, std::uint32_t value) {
    put16(out, static_cast<std::uint16_t>(value));
    put16(out, static_cast<std::uint16_t>(value >> 16));
}

std::uint32_t crc32(std::string_view data) {
    std::uint32_t crc = 0xffffffff;
    for (const unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return crc ^ 0xffffffff;
}

std::string storedZip(const std::array<File, 5>& files) {
    // ZIP 2.0 stored entries with known CRCs and sizes. Names are fixed, relative paths.
    std::string bytes, directory;
    constexpr std::uint16_t dosDate = 0x21;
    for (const auto& file : files) {
        if (file.contents.size() > std::numeric_limits<std::uint32_t>::max() ||
            bytes.size() + 30 + file.path.size() + file.contents.size() >
                std::numeric_limits<std::uint32_t>::max())
            throw std::length_error("Material export exceeds ZIP size limit");
        const auto offset = static_cast<std::uint32_t>(bytes.size());
        const auto size = static_cast<std::uint32_t>(file.contents.size());
        const auto nameLength = static_cast<std::uint16_t>(file.path.size());
        const auto crc = crc32(file.contents);
        // Shared local and directory header fields, from extraction version through name length.
        std::string metadata;
        put16(metadata, 20);
        put16(metadata, 0x0800);  // UTF-8 names.
        put16(metadata, 0);       // Store without compression.
        put16(metadata, 0);
        put16(metadata, dosDate);
        put32(metadata, crc);
        put32(metadata, size);
        put32(metadata, size);
        put16(metadata, nameLength);
        put16(metadata, 0);
        put32(bytes, 0x04034b50);
        bytes += metadata;
        bytes += file.path;
        bytes += file.contents;

        put32(directory, 0x02014b50);
        put16(directory, 20);
        directory += metadata;
        put16(directory, 0);  // Comment length.
        put16(directory, 0);  // Disk number.
        put16(directory, 0);  // Internal attributes.
        put32(directory, file.path.ends_with('/') ? 0x10 : 0);
        put32(directory, offset);
        directory += file.path;
    }
    const auto start = static_cast<std::uint32_t>(bytes.size());
    bytes += directory;
    put32(bytes, 0x06054b50);
    put16(bytes, 0);
    put16(bytes, 0);
    put16(bytes, files.size());
    put16(bytes, files.size());
    put32(bytes, static_cast<std::uint32_t>(directory.size()));
    put32(bytes, start);
    put16(bytes, 0);
    return bytes;
}

}

std::string materialArchive(const Json& event, std::string_view group,
                            const std::function<std::string(const std::string&)>& memberName) {
    const auto title = oneLine(event.at("title").get<std::string>());
    const auto id = std::to_string(event.at("id").get<std::int64_t>());
    const auto& stages = event.at("stages");
    const auto& handler = stages.back().at("owner");
    const auto owner = memberName(handler.get<std::string>());
    const auto reporter = memberName(event.at("reporter").get<std::string>());
    const auto status = event.at("status") == "completed" ? "已结案" : "处理中";
    const auto description = event.at("description").get<std::string>();
    const auto latest = event.at("progress").get<std::string>();
    const auto conclusion = event.at("conclusion").get<std::string>();
    std::string tags;
    for (const auto& tag : event.at("tags")) {
        if (!tags.empty()) tags += "、";
        tags += oneLine(tag.get<std::string>());
    }
    std::string overview = "# " + title + "\n\n"
        "- Relay 事件 ID：" + id + "\n- 状态：" + status + "\n- 分组：" + oneLine(std::string(group)) +
        "\n- 提交人：" + oneLine(reporter) + "\n- 处理人：" + oneLine(owner) +
        "\n- 标签：" + (tags.empty() ? "—" : tags) +
        "\n- 提交时间：" + utc(event.at("createdAt")) + "\n- 结束时间：" + utc(event.at("completedAt")) +
        "\n- 最后更新：" + utc(event.at("updatedAt")) + "\n- 累计实际耗时：" +
        std::to_string(event.at("effortMinutes").get<std::int64_t>()) + " 分钟\n\n"
        "## 事件描述\n\n" + description + "\n\n## 最新进展\n\n" + latest +
        "\n\n## 事件结论\n\n" + conclusion +
        "\n\n## 处理记录\n\n[打开处理时间线](timeline.md)\n\n## 本地补充\n\n";

    std::string timeline = "# " + title + " · 时间线\n\n## 处理阶段\n\n";
    for (const auto& stage : stages) {
        timeline += "- " + oneLine(memberName(stage.at("owner").get<std::string>())) + " · " +
            utc(stage.at("startedAt")) + " → " +
            (stage.at("endedAt").is_null() ? "处理中" : utc(stage.at("endedAt"))) + " · " +
            std::to_string(stage.at("effortMinutes").get<std::int64_t>()) + " 分钟\n";
    }
    timeline += "\n## 操作与进展\n\n";
    const std::map<std::string, std::string> labels{
        {"claim", "认领"}, {"propose", "邀请接手"}, {"accept", "接受接力"}, {"cancelOffer", "取消邀请"},
        {"progress", "记录进展"}, {"checkpoint", "调整更新期限"}, {"effort", "记录实际耗时"},
        {"return", "退回分组"}, {"complete", "结案"}
    };
    for (const auto& entry : event.at("history")) {
        const auto type = entry.at("type").get<std::string>();
        timeline += "### " + utc(entry.at("at")) + " · " +
            oneLine(memberName(entry.at("actor").get<std::string>())) + " · " + labels.at(type) + "\n\n";
        if (entry.contains("text")) timeline += entry.at("text").get<std::string>() + "\n\n";
    }
    const Json manifest{
        {"schema", "issuetrace.relay-material"}, {"version", 1},
        {"eventId", event.at("id")}, {"revision", event.at("revision")}, {"title", event.at("title")},
        {"group", event.at("group")}, {"status", event.at("status")}, {"tags", event.at("tags")},
        {"handler", handler}, {"reporter", event.at("reporter")},
        {"createdAt", event.at("createdAt")}, {"updatedAt", event.at("updatedAt")},
        {"completedAt", event.at("completedAt")}, {"exportedAt", std::time(nullptr)},
        {"files", {{"event", "event.md"}, {"timeline", "timeline.md"},
                   {"attachments", "attachment/"}, {"logs", "logs/"}}}
    };
    return storedZip({{{"event.md", std::move(overview)}, {"timeline.md", std::move(timeline)},
                       {"manifest.json", manifest.dump(2) + "\n"}, {"attachment/", {}}, {"logs/", {}}}});
}

}
