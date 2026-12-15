// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace httplib { struct Request; struct Response; }

namespace issuetrace::relay {

struct Unauthorized final : std::runtime_error { using std::runtime_error::runtime_error; };

enum class Role { user, admin, superAdmin };

struct Member {
    std::string id;
    std::string label;
    std::string tokenHash;
    bool automation;
    Role role;

    bool managesTeam() const { return role != Role::user; }
    bool hidden() const { return role == Role::superAdmin; }
    std::string key() const { return hidden() ? "_" + id : id; }
    const char* roleName() const { return hidden() ? "super_admin" : managesTeam() ? "admin" : "user"; }
};

nlohmann::json initialConfig(const nlohmann::json& stored, const std::filesystem::path& path);
void requireParticipant(const Member& actor);
std::string sha256(std::string_view input);
std::string randomToken();

struct Config {
    std::map<std::string, Member> members;
    std::map<std::string, std::string> groups;
    std::set<std::string> archivedGroups;
    std::optional<std::set<std::string>> tags;

    explicit Config(const nlohmann::json& config);
    void validateRecipient(const Member& actor, const nlohmann::json& input) const;
    nlohmann::json people() const;
    nlohmann::json tagList() const;
    nlohmann::json stored() const;
    nlohmann::json contextFor(const Member& actor) const;
    void normalizeGroup(nlohmann::json& input) const;
    nlohmann::json manage(const Member& actor, const nlohmann::json& input);

private:
    nlohmann::json serializeMembers(bool includeHashes) const;
};

class BrowserSessions {
public:
    BrowserSessions(int port, bool secure);
    static const Member& bearer(const Config& config, const httplib::Request& request);
    const Member& authenticate(const Config& config, const httplib::Request& request);
    void start(const Member& member, const httplib::Request& request, httplib::Response& response);
    void end(const httplib::Request& request, httplib::Response& response);

private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        std::string memberId;
        std::string tokenHash;
        Clock::time_point expires;
    };

    std::string cookie(const httplib::Request& request) const;
    void setCookie(httplib::Response& response, const std::string& id) const;

    std::string cookieName_;
    bool secure_;
    std::mutex mutex_;
    std::map<std::string, Session> sessions_;
};

}  // namespace issuetrace::relay
