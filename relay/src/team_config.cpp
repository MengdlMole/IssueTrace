// SPDX-License-Identifier: GPL-3.0-or-later
#include "team_access.hpp"
#include "http_api.hpp"

#include <fstream>
#include <regex>
#include <utility>

namespace issuetrace::relay {

using Json = nlohmann::json;
using http::validId;
using http::validText;

static Json readConfig(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot open member configuration");
    return Json::parse(input);
}

Json initialConfig(const Json& stored, const std::filesystem::path& path) {
    if (stored.is_null()) return readConfig(path);
    if (stored.value("bootstrapComplete", false) || !std::filesystem::exists(path)) return stored;

    // An existing team's catalog is authoritative. Its first upgrade can add protected accounts.
    const auto file = readConfig(path);
    auto updated = stored;
    const auto& people = file.at("members");
    if (!people.is_array()) throw std::invalid_argument("members must be an array");
    for (const auto& person : people) {
        if (person.value("role", std::string("user")) == "super_admin") updated["members"].push_back(person);
    }
    return updated;
}

void requireParticipant(const Member& actor) {
    if (actor.hidden()) throw Forbidden("Use a team member account for event processing");
}

Config::Config(const Json& config) {
    const auto& people = config.at("members");
    const auto& taxonomy = config.at(config.contains("groups") ? "groups" : "queues");
    if (!people.is_array() || people.empty() || !taxonomy.is_object() || taxonomy.empty()) {
        throw std::invalid_argument("Configure at least one member and one group");
    }
    const std::regex hash("[a-f0-9]{64}");
    std::set<std::string> hashes;
    bool human = false;
    for (const auto& person : people) {
        const auto role = person.value("role", std::string("user"));
        if (role != "user" && role != "admin" && role != "super_admin")
            throw std::invalid_argument("Invalid member role");
        Member member{person.at("id").get<std::string>(), person.at("label").get<std::string>(),
            person.at("tokenSha256").get<std::string>(), person.value("automation", false),
            role == "super_admin" ? Role::superAdmin : role == "admin" ? Role::admin : Role::user};
        human |= !member.automation;
        if ((member.automation && member.managesTeam()) ||
            !validId(member.id) || !std::regex_match(member.tokenHash, hash) ||
            !validText(member.label, 128) || !hashes.insert(member.tokenHash).second ||
            !members.emplace(member.key(), member).second) {
            throw std::invalid_argument("Invalid or duplicate member configuration");
        }
    }
    if (!human) throw std::invalid_argument("Configure at least one human member");
    for (const auto& [id, label] : taxonomy.items()) {
        const auto text = label.get<std::string>();
        if (!validId(id) || !validText(text, 512)) {
            throw std::invalid_argument("Invalid group ID or name");
        }
        groups.emplace(id, text);
    }
    archivedGroups = config.value("archivedGroups", std::set<std::string>{});
    for (const auto& id : archivedGroups) {
        if (!groups.contains(id)) throw std::invalid_argument("Unknown archived group");
    }
    if (archivedGroups.size() == groups.size()) throw std::invalid_argument("Keep at least one active group");
    if (config.contains("tags") && !config.at("tags").is_null()) {
        tags = config.at("tags").get<std::set<std::string>>();
        for (const auto& tag : *tags) {
            if (!validText(tag, 80)) throw std::invalid_argument("Invalid tag");
        }
    }
}

void Config::validateRecipient(const Member& actor, const Json& input) const {
    const auto recipient = members.find(input.at("recipient").get<std::string>());
    if (recipient == members.end() || recipient->second.hidden() || recipient->first == actor.id ||
        (actor.automation && recipient->second.automation))
        throw std::invalid_argument("Invalid recipient");
}

Json Config::people() const { return serializeMembers(false); }

Json Config::serializeMembers(bool includeHashes) const {
    Json result = Json::array();
    for (const auto& [key, member] : members) {
        if (member.hidden() && !includeHashes) continue;
        Json person{{"id", member.id}, {"label", member.label}, {"automation", member.automation},
                    {"role", member.roleName()}};
        if (includeHashes) person["tokenSha256"] = member.tokenHash;
        result.push_back(std::move(person));
    }
    return result;
}

Json Config::tagList() const { return tags ? Json(*tags) : Json(nullptr); }

Json Config::stored() const {
    return {{"groups", groups}, {"archivedGroups", archivedGroups}, {"tags", tagList()},
            {"members", serializeMembers(true)}, {"bootstrapComplete", true}};
}

void Config::normalizeGroup(Json& input) const {
    if (input.contains("group")) {
        if (input.contains("queue") && input.at("group") != input.at("queue"))
            throw std::invalid_argument("Conflicting group IDs");
        input["queue"] = input.at("group");
    }
    const auto id = input.at("queue").get<std::string>();
    if (!groups.contains(id) || archivedGroups.contains(id)) {
        throw std::invalid_argument("Unknown or archived group");
    }
}

Json Config::manage(const Member& actor, const Json& input) {
    const auto type = input.at("type").get<std::string>();
    if (type == "addMember" || type == "rotateToken") {
        const auto id = input.at("id").get<std::string>();
        const auto token = randomToken();
        if (type == "addMember") {
            const auto label = input.at("label").get<std::string>();
            const auto role = input.at("role").get<std::string>();
            if (!validId(id) || !validText(label, 128) || (role != "admin" && role != "user"))
                throw std::invalid_argument("Invalid member ID, name, or role");
            if (!members.emplace(id, Member{id, label, sha256(token), false,
                    role == "admin" ? Role::admin : Role::user}).second)
                throw issuetrace::relay::Conflict("Member ID already exists");
        } else {
            if (!validId(id) || !members.contains(id)) throw issuetrace::relay::NotFound("Member not found");
            if (!actor.hidden() && id == actor.id)
                throw std::invalid_argument("Another administrator must rotate your token");
            members.at(id).tokenHash = sha256(token);
        }
        return {{"member", id}, {"token", token}};
    }
    if (type == "saveGroup") {
        const auto id = input.at("id").get<std::string>();
        const auto label = input.at("label").get<std::string>();
        if (!validId(id) || !validText(label, 512)) throw std::invalid_argument("Invalid group ID or name");
        if (!input.value("edit", false) && groups.contains(id))
            throw issuetrace::relay::Conflict("Group ID already exists");
        groups[id] = label;
    } else if (type == "archiveGroup" || type == "restoreGroup" || type == "deleteGroup") {
        const auto id = input.at("id").get<std::string>();
        if (!groups.contains(id)) throw issuetrace::relay::NotFound("Group not found");
        if (type != "restoreGroup") {
            if (!archivedGroups.contains(id) && groups.size() - archivedGroups.size() == 1)
                throw std::invalid_argument("Keep at least one active group");
            if (type == "archiveGroup") archivedGroups.insert(id);
            else {
                groups.erase(id);
                archivedGroups.erase(id);
            }
        } else {
            archivedGroups.erase(id);
        }
    } else if (type == "addTag" || type == "removeTag") {
        const auto tag = input.at("tag").get<std::string>();
        if (!validText(tag, 80)) throw std::invalid_argument("Invalid tag");
        if (type == "addTag") {
            if (!tags) tags.emplace();
            tags->insert(tag);
        } else if (tags) {
            tags->erase(tag);
        }
    } else {
        throw std::invalid_argument("Unknown management action");
    }
    return {{"ok", true}};
}

Json Config::contextFor(const Member& actor) const {
    auto active = groups;
    for (const auto& id : archivedGroups) active.erase(id);
    return {{"actor", actor.id}, {"actorLabel", actor.label}, {"automation", actor.automation},
            {"role", actor.roleName()}, {"members", people()}, {"groups", active},
            {"queues", active}, {"groupLabels", groups}, {"tags", tagList()}};
}

}  // namespace issuetrace::relay
