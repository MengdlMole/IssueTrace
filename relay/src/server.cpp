// SPDX-License-Identifier: GPL-3.0-or-later
#include "event_store.hpp"
#include "material_export.hpp"

#include <httplib.h>
#if defined(_WIN32)
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#include <openssl/rand.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <shared_mutex>
#include <tuple>
#include <utility>

namespace {

using issuetrace::relay::EventStore;
using issuetrace::relay::EventListQuery;
using issuetrace::relay::EventTime;
using Json = nlohmann::json;
using Request = httplib::Request;
using Response = httplib::Response;

struct Unauthorized final : std::runtime_error { using std::runtime_error::runtime_error; };
using issuetrace::relay::Forbidden;

std::string hexEncode(const unsigned char (&bytes)[32]) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

std::string randomToken() {
    unsigned char bytes[32];
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, bytes, sizeof bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw std::runtime_error("Cannot generate a token");
#elif defined(__APPLE__)
    arc4random_buf(bytes, sizeof bytes);
#else
    if (RAND_bytes(bytes, sizeof bytes) != 1) throw std::runtime_error("Cannot generate a token");
#endif
    return hexEncode(bytes);
}

std::string sha256(std::string_view input) {
    unsigned char digest[32];
#if defined(_WIN32)
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        throw std::runtime_error("Cannot open SHA-256 provider");
    }
    const auto status = BCryptHash(algorithm, nullptr, 0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
        static_cast<ULONG>(input.size()), digest, sizeof digest);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status != 0) throw std::runtime_error("SHA-256 failed");
#elif defined(__APPLE__)
    if (!CC_SHA256(input.data(), static_cast<CC_LONG>(input.size()), digest)) {
        throw std::runtime_error("SHA-256 failed");
    }
#else
    if (!EVP_Digest(input.data(), input.size(), digest, nullptr, EVP_sha256(), nullptr)) {
        throw std::runtime_error("SHA-256 failed");
    }
#endif
    return hexEncode(digest);
}

bool sameHash(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    volatile unsigned int difference = 0;
    for (std::size_t index = 0; index < left.size(); ++index) {
        difference = difference | (static_cast<unsigned char>(left[index]) ^
                                   static_cast<unsigned char>(right[index]));
    }
    return difference == 0;
}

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

bool validId(const std::string& id) {
    static const std::regex pattern("[A-Za-z0-9][A-Za-z0-9_.-]{0,63}");
    return std::regex_match(id, pattern);
}

bool validText(const std::string& text, std::size_t limit) {
    return text.size() <= limit && text.find('\0') == std::string::npos &&
        text.find_first_not_of(" \t\r\n") != std::string::npos;
}

Json readConfig(const std::filesystem::path& path) {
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

struct Config {
    std::map<std::string, Member> members;
    std::map<std::string, std::string> groups;
    std::set<std::string> archivedGroups;
    std::optional<std::set<std::string>> tags;

    explicit Config(const Json& config) {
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

    Json people(bool includeHashes = false) const {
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

    Json tagList() const { return tags ? Json(*tags) : Json(nullptr); }

    Json stored() const {
        return {{"groups", groups}, {"archivedGroups", archivedGroups}, {"tags", tagList()},
                {"members", people(true)}, {"bootstrapComplete", true}};
    }

    const Member& authenticate(const Request& request) const {
        const auto header = request.get_header_value("Authorization");
        if (!header.starts_with("Bearer ") || header.size() < 39 || header.size() > 263) {
            throw Unauthorized("A valid bearer token is required");
        }
        const auto token = std::string_view(header).substr(7);
        const auto digest = sha256(token);
        for (const auto& [id, member] : members) {
            if (sameHash(member.tokenHash, digest)) return member;
        }
        throw Unauthorized("A valid bearer token is required");
    }

    void normalizeGroup(Json& input) const {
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

    Json manage(const Member& actor, const Json& input) {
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
};

class BrowserSessions {
public:
    BrowserSessions(int port, bool secure)
        : cookieName_("issuetrace_relay_" + std::to_string(port)), secure_(secure) {}

    const Member& authenticate(const Config& config, const Request& request) {
        if (request.has_header("Authorization")) return config.authenticate(request);
        const auto id = cookie(request);
        std::scoped_lock guard(mutex_);
        const auto session = sessions_.find(id);
        if (session != sessions_.end() && session->second.expires > Clock::now()) {
            const auto member = config.members.find(session->second.memberId);
            if (member != config.members.end() && sameHash(member->second.tokenHash, session->second.tokenHash))
                return member->second;
        }
        throw Unauthorized("Browser session expired. Sign in again.");
    }

    void start(const Member& member, const Request& request, Response& response) {
        const auto id = randomToken();
        const auto previous = cookie(request);
        const auto now = Clock::now();
        std::scoped_lock guard(mutex_);
        std::erase_if(sessions_, [now](const auto& item) { return item.second.expires <= now; });
        sessions_.erase(previous);
        sessions_.emplace(id, Session{member.key(), member.tokenHash, now + std::chrono::hours(12)});
        setCookie(response, id);
    }

    void end(const Request& request, Response& response) {
        const auto id = cookie(request);
        std::scoped_lock guard(mutex_);
        sessions_.erase(id);
        setCookie(response, "");
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        std::string memberId;
        std::string tokenHash;
        Clock::time_point expires;
    };

    std::string cookie(const Request& request) const {
        const auto header = request.get_header_value("Cookie");
        const auto prefix = cookieName_ + '=';
        auto remaining = std::string_view(header);
        while (!remaining.empty()) {
            const auto separator = remaining.find(';');
            auto field = remaining.substr(0, separator);
            const auto start = field.find_first_not_of(" \t");
            if (start != std::string_view::npos) {
                field.remove_prefix(start);
                if (field.starts_with(prefix)) {
                    const auto value = field.substr(prefix.size());
                    return value.size() == 64 ? std::string(value) : std::string{};
                }
            }
            if (separator == std::string_view::npos) break;
            remaining.remove_prefix(separator + 1);
        }
        return {};
    }

    void setCookie(Response& response, const std::string& id) const {
        response.set_header("Set-Cookie", cookieName_ + '=' + id +
            "; Path=/api/v1/; HttpOnly; SameSite=Strict" + (secure_ ? "; Secure" : "") +
            (id.empty() ? "; Max-Age=0" : ""));
    }

    std::string cookieName_;
    bool secure_;
    std::mutex mutex_;
    std::map<std::string, Session> sessions_;
};

void send(Response& response, Json body, int status = 200) {
    response.status = status;
    response.set_content(body.dump(), "application/json; charset=utf-8");
}

std::int64_t positiveNumber(std::string_view value) {
    std::int64_t number{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc{} || end != value.data() + value.size() || number <= 0) {
        throw std::invalid_argument("Expected a positive integer");
    }
    return number;
}

Json readObject(const Request& request) {
    if (!request.get_header_value("Content-Type").starts_with("application/json")) {
        throw std::invalid_argument("Content-Type must be application/json");
    }
    if (request.body.size() > 65536) throw std::invalid_argument("JSON body exceeds 64 KiB");
    const auto result = Json::parse(request.body);
    if (!result.is_object()) throw std::invalid_argument("Expected a JSON object");
    return result;
}

EventTime timeField(std::string_view field, EventTime fallback) {
    if (field.empty()) return fallback;
    if (field == "created") return EventTime::created;
    if (field == "updated") return EventTime::updated;
    if (field == "completed") return EventTime::completed;
    throw std::invalid_argument("Unknown time field");
}

std::int64_t timeNumber(std::string_view value) {
    return value == "0" ? 0 : positiveNumber(value);
}

EventListQuery listQuery(const Request& request) {
    EventListQuery query;
    query.status = request.get_param_value("status");
    query.group = request.get_param_value("group");
    query.owner = request.get_param_value("owner");
    query.tag = request.get_param_value("tag");
    query.title = request.get_param_value("q");
    query.sort = timeField(request.get_param_value("sort"), EventTime::id);
    query.range = timeField(request.get_param_value("dateField"), EventTime::created);
    const auto order = request.get_param_value("order");
    const auto followup = request.get_param_value("followup");
    if ((!query.status.empty() && query.status != "queued" && query.status != "inProgress" && query.status != "completed") ||
        (!query.group.empty() && !validId(query.group)) || (!query.owner.empty() && !validId(query.owner)) ||
        (!query.tag.empty() && !validText(query.tag, 80)) || (!query.title.empty() && !validText(query.title, 512)) ||
        (!order.empty() && order != "asc" && order != "desc") || (!followup.empty() && followup != "1"))
        throw std::invalid_argument("Invalid filter");
    query.ascending = order == "asc";
    query.followup = followup == "1";
    if (request.has_param("from")) query.from = timeNumber(request.get_param_value("from"));
    if (request.has_param("until")) query.until = timeNumber(request.get_param_value("until"));
    if (query.from && query.until && *query.from >= *query.until)
        throw std::invalid_argument("Invalid time range");
    if (request.has_param("cursor")) {
        const auto token = request.get_param_value("cursor");
        const auto split = token.find(':');
        if (split == std::string::npos || request.has_param("before"))
            throw std::invalid_argument("Invalid cursor");
        const auto key = std::string_view(token).substr(0, split);
        const auto id = positiveNumber(std::string_view(token).substr(split + 1));
        const auto value = key == "-1" && query.sort == EventTime::completed && !query.ascending ? -1 : timeNumber(key);
        query.cursor = std::pair{value, id};
    } else if (request.has_param("before")) {
        if (query.sort != EventTime::id || query.ascending)
            throw std::invalid_argument("Use a cursor with time sorting");
        const auto id = positiveNumber(request.get_param_value("before"));
        query.cursor = std::pair{id, id};
    }
    return query;
}

Json normalizedAction(const Json& input) {
    const auto type = input.at("type").get<std::string>();
    Json command{{"type", type}, {"revision", input.at("revision")}};
    for (const auto* key : {"group", "queue", "recipient", "offerMinutes", "checkpointMinutes", "minutes", "text"}) {
        if (input.contains(key)) command[key] = input.at(key);
    }
    return command;
}

std::string timeBucket(const Json& value, bool monthly) {
    if (value.is_null()) return "";
    const auto seconds = value.get<std::time_t>();
    std::tm date{};
#ifdef _WIN32
    if (gmtime_s(&date, &seconds)) return "";
#else
    if (!gmtime_r(&seconds, &date)) return "";
#endif
    char result[32]{};
    std::strftime(result, sizeof result, monthly ? "%Y-%m" : "%Y-%m-%d", &date);
    return result;
}

void appendCsvCell(std::string& csv, std::string_view value) {
    csv += '"';
    const auto first = value.find_first_not_of(" \t\r\n");
    if (!value.empty() && (value.starts_with('\t') || value.starts_with('\r') || value.starts_with('\n') ||
        (first != std::string_view::npos && std::string_view("=+-@").find(value[first]) != std::string_view::npos)))
        csv += '\'';
    for (const auto ch : value) {
        if (ch == '"') csv += '"';
        csv += ch;
    }
    csv += '"';
}

void sendEventReport(Response& response, const Request& request, EventStore& store, bool exportRows) {
    const auto query = listQuery(request);
    if (query.cursor) throw std::invalid_argument("Reports use filters without pagination");
    const auto format = request.get_param_value("format");
    auto by = request.get_param_value("by");
    if (by.empty()) by = "group";
    if ((!format.empty() && format != "json" && format != "csv") ||
        (!exportRows && by != "group" && by != "tag" && by != "status" && by != "day" && by != "month"))
        throw std::invalid_argument("Invalid report format or dimension");
    auto events = store.list(query, true).at("events");
    const auto total = events.size();
    const auto dateField = query.range == EventTime::updated ? "updated" :
        query.range == EventTime::completed ? "completed" : "created";
    const auto timeField = std::string(dateField) + "At";
    Json rows = Json::array();
    if (exportRows) {
        for (auto& event : events) {
            rows.push_back({{"id", event.at("id")}, {"title", event.at("title")}, {"status", event.at("status")},
                {"group", event.at("group")}, {"tags", event.at("tags")}, {"owner", event.at("owner")},
                {"reporter", event.at("reporter")}, {"createdAt", event.at("createdAt")},
                {"updatedAt", event.at("updatedAt")}, {"completedAt", event.at("completedAt")},
                {"effortMinutes", event.at("effortMinutes")}});
        }
    } else {
        std::map<std::string, std::size_t> buckets;
        for (const auto& event : events) {
            if (by == "tag") {
                const auto tags = event.at("tags").get<std::set<std::string>>();
                if (tags.empty()) ++buckets[""];
                for (const auto& tag : tags) ++buckets[tag];
            } else if (by == "day" || by == "month") {
                ++buckets[timeBucket(event.at(timeField), by == "month")];
            } else {
                ++buckets[event.at(by).get<std::string>()];
            }
        }
        for (const auto& [key, count] : buckets) rows.push_back({{"key", key}, {"count", count}});
    }
    if (format != "csv") {
        if (exportRows) send(response, {{"total", total}, {"events", std::move(rows)}});
        else send(response, {{"total", total}, {"by", by}, {"dateField", dateField}, {"buckets", std::move(rows)}});
        return;
    }
    const auto columns = exportRows
        ? std::vector<std::string_view>{"id","title","status","group","tags","owner","reporter","createdAt","updatedAt","completedAt","effortMinutes"}
        : std::vector<std::string_view>{"key","count"};
    std::string csv = "\xef\xbb\xbf";
    const auto appendRow = [&](const auto& get) {
        for (std::size_t index = 0; index < columns.size(); ++index) {
            if (index > 0) csv += ',';
            appendCsvCell(csv, get(columns[index]));
        }
        csv += "\r\n";
    };
    appendRow([](std::string_view name) { return name; });
    for (const auto& row : rows) appendRow([&](std::string_view name) -> std::string {
        const auto& value = row.at(name);
        return value.is_null() ? "" : value.is_string() ? value.get<std::string>() : value.dump();
    });
    response.set_header("Content-Disposition", exportRows ? "attachment; filename=events.csv" : "attachment; filename=summary.csv");
    response.set_content(std::move(csv), "text/csv; charset=utf-8");
}

void serve(EventStore& store, Config& config, const std::filesystem::path& assets,
           const std::string& address, int port, const Json* bootstrapFrom) {
    std::shared_mutex configMutex;
    const bool loopback = address == "127.0.0.1" || address == "::1";
    BrowserSessions sessions(port, loopback);
    httplib::Server server;
    server.new_task_queue = [] { return new httplib::ThreadPool(4, 8, 64); };
    server.set_address_family(address.find(':') == std::string::npos ? AF_INET : AF_INET6)
        .set_payload_max_length(issuetrace::relay::maxAttachmentBytes).set_read_timeout(10).set_write_timeout(10);
    server.set_default_headers({
        {"Cache-Control", "no-store"},
        {"X-Content-Type-Options", "nosniff"},
        {"Referrer-Policy", "no-referrer"},
        {"Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; "
                                   "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'"}
    });
    server.set_exception_handler([](const Request&, Response& response, std::exception_ptr error) {
        try {
            std::rethrow_exception(error);
        } catch (const Unauthorized& exception) {
            response.set_header("WWW-Authenticate", "Bearer");
            send(response, {{"error", exception.what()}}, 401);
        } catch (const Forbidden& exception) {
            send(response, {{"error", exception.what()}}, 403);
        } catch (const issuetrace::relay::NotFound& exception) {
            send(response, {{"error", exception.what()}}, 404);
        } catch (const issuetrace::relay::Conflict& exception) {
            send(response, {{"error", exception.what()}}, 409);
        } catch (const nlohmann::json::exception&) {
            send(response, {{"error", "Malformed JSON or invalid field type"}}, 400);
        } catch (const std::invalid_argument& exception) {
            send(response, {{"error", exception.what()}}, 400);
        } catch (const std::exception& exception) {
            std::cerr << "Relay request failed: " << exception.what() << '\n';
            send(response, {{"error", "Internal server error"}}, 500);
        } catch (...) {
            send(response, {{"error", "Internal server error"}}, 500);
        }
    });
    // Serve only known files. The database and member configuration are never mounted.
    for (const auto& [route, name, mime] : {
            std::tuple{"/", "index.html", "text/html; charset=utf-8"},
            std::tuple{"/relay.css", "relay.css", "text/css; charset=utf-8"},
            std::tuple{"/markdown-it.min.js", "markdown-it.min.js", "text/javascript; charset=utf-8"},
            std::tuple{"/relay.js", "relay.js", "text/javascript; charset=utf-8"}}) {
        std::ifstream file(assets / name, std::ios::binary);
        if (!file) throw std::runtime_error(std::string("Missing web asset: ") + name);
        std::string content(std::istreambuf_iterator<char>{file}, {});
        server.Get(route, [content = std::move(content), mime](const Request&, Response& response) {
            response.set_content(content, mime);
        });
    }
    server.Get("/health", [](const Request&, Response& response) {
        send(response, {{"ok", true}, {"version", ISSUETRACE_RELAY_VERSION}});
    });
    const auto contextFor = [&](const Member& actor) -> Json {
        auto groups = config.groups;
        for (const auto& id : config.archivedGroups) groups.erase(id);
        return {{"actor", actor.id}, {"actorLabel", actor.label}, {"automation", actor.automation},
                        {"role", actor.roleName()}, {"members", config.people()},
                        {"groups", groups}, {"queues", groups}, {"groupLabels", config.groups},
                        {"tags", config.tagList()}};
    };
    server.Post("/api/v1/session", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = config.authenticate(request);
        sessions.start(actor, request, response);
        send(response, {{"ok", true}});
    });
    server.Post("/api/v1/session/logout", [&](const Request& request, Response& response) {
        static_cast<void>(readObject(request));
        sessions.end(request, response);
        send(response, {{"ok", true}});
    });
    server.Get("/api/v1/context", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        send(response, contextFor(sessions.authenticate(config, request)));
    });
    server.Get("/api/v1/capabilities", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        send(response, {
            {"target", "relay"}, {"apiVersion", 1}, {"productVersion", ISSUETRACE_RELAY_VERSION},
            {"identity", {{"id", actor.id}, {"label", actor.label}, {"role", actor.roleName()},
                          {"automation", actor.automation}}},
            {"permissions", {{"createEvent", !actor.hidden()}, {"appendRecord", false}}},
            {"writeIdempotency", true},
            {"filters", {"q", "owner", "status", "group", "tag", "dateField", "from", "until", "followup"}},
            {"statuses", {"queued", "inProgress", "completed"}},
            {"groupFilter", "exactId"},
            {"page", {{"parameter", "cursor"}, {"responseField", "nextCursor"}}},
            {"timeUnits", {{"rangeQuery", "unixSeconds"}, {"event", "unixSeconds"}}}
        });
    });
    server.Get("/api/v1/admin", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        if (!sessions.authenticate(config, request).managesTeam()) throw Forbidden("Administrator access required");
        send(response, {{"members", config.people()}, {"groups", config.groups},
                        {"archivedGroups", config.archivedGroups}, {"tags", config.tagList()}});
    });
    server.Post("/api/v1/admin", [&](const Request& request, Response& response) {
        std::unique_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        if (!actor.managesTeam()) throw Forbidden("Administrator access required");
        auto updated = config;
        const auto input = readObject(request);
        if (input.at("type") == "deleteGroup" && store.usesGroup(input.at("id").get<std::string>()))
            throw issuetrace::relay::Conflict("Move the events in this group before deleting it");
        auto result = updated.manage(actor, input);
        store.saveTeamSettings(updated.stored());
        config = std::move(updated);
        send(response, std::move(result));
    });
    server.Get("/api/v1/events", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        sessions.authenticate(config, request);
        send(response, store.list(listQuery(request)));
    });
    for (const auto* path : {"/api/v1/events/export", "/api/v1/events/report"}) {
        const bool exportRows = std::string_view(path).ends_with("/export");
        server.Get(path, [&, exportRows](const Request& request, Response& response) {
            std::shared_lock guard(configMutex);
            sessions.authenticate(config, request);
            sendEventReport(response, request, store, exportRows);
        });
    }
    server.Post("/api/v1/events", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        requireParticipant(actor);
        auto input = readObject(request);
        const auto requestKey = request.get_header_value("Idempotency-Key");
        if (request.has_header("Idempotency-Key") &&
            (request.get_header_value_count("Idempotency-Key") != 1 || requestKey.empty() || requestKey.size() > 128 ||
             !std::ranges::all_of(requestKey, [](unsigned char byte) { return byte >= 33 && byte <= 126; }))) {
            throw std::invalid_argument("Idempotency-Key must contain 1 to 128 visible ASCII characters");
        }
        const auto fingerprint = requestKey.empty() ? std::string{} : sha256(input.dump());
        send(response, store.submit(actor.id, requestKey, fingerprint, [&] {
            config.normalizeGroup(input);
            if (config.tags) {
                const auto tags = input.value("tags", Json::array());
                if (!tags.is_array()) throw std::invalid_argument("Invalid tags");
                for (const auto& tag : tags) {
                    if (!config.tags->contains(tag.get<std::string>())) throw std::invalid_argument("Unknown or retired tag");
                }
            }
            return std::move(input);
        }), 201);
    });
    server.Get(R"(/api/v1/events/(\d+))", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        sessions.authenticate(config, request);
        send(response, store.show(positiveNumber(request.matches[1].str())));
    });
    server.Post(R"(/api/v1/events/(\d+)/classification)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        if (!actor.managesTeam()) throw Forbidden("Administrator access required");
        const auto id = positiveNumber(request.matches[1].str());
        const auto input = readObject(request);
        const auto group = input.at("group").get<std::string>();
        if (!config.groups.contains(group)) throw std::invalid_argument("Unknown group");
        if (config.tags) {
            const auto& tags = input.at("tags");
            if (!tags.is_array()) throw std::invalid_argument("Invalid tags");
            const auto previous = store.show(id).at("tags");
            for (const auto& tag : tags) {
                if (!config.tags->contains(tag.get<std::string>()) &&
                    std::ranges::find(previous, tag) == previous.end())
                    throw std::invalid_argument("Unknown or retired tag");
            }
        }
        send(response, store.classify(id, actor.hidden() ? "@system" : actor.id,
                                     input, !config.archivedGroups.contains(group)));
    });
    server.Post(R"(/api/v1/events/(\d+)/attachments)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        requireParticipant(actor);
        if (request.get_header_value("Content-Type") != "application/octet-stream")
            throw std::invalid_argument("Content-Type must be application/octet-stream");
        const auto id = positiveNumber(request.matches[1].str());
        send(response, store.attach(id, actor.id, request.get_param_value("kind"),
                                   request.get_param_value("name"), request.body), 201);
    });
    server.Get(R"(/api/v1/events/(\d+)/attachments/(\d+))", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        sessions.authenticate(config, request);
        const auto id = positiveNumber(request.matches[2].str());
        auto file = store.attachment(positiveNumber(request.matches[1].str()), id);
        response.set_header("Content-Disposition", "attachment; filename=material-" + std::to_string(id) +
            "; filename*=UTF-8''" + issuetrace::relay::encodeMaterialPath(file.metadata.at("name").get<std::string>()));
        response.set_content(std::move(file.contents), "application/octet-stream");
    });
    server.Get(R"(/api/v1/events/(\d+)/material)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        const auto id = positiveNumber(request.matches[1].str());
        requireParticipant(actor);
        auto material = store.material(id, actor.id);
        const auto group = material.event.at("group").get<std::string>();
        const auto revision = material.event.at("revision").get<std::int64_t>();
        const auto label = config.groups.find(group);
        auto archive = issuetrace::relay::materialArchive(std::move(material),
            label == config.groups.end() ? group : label->second, [&](const std::string& memberId) {
                if (memberId == "@system") return std::string("系统");
                const auto member = config.members.find(memberId);
                return member == config.members.end() ? memberId : member->second.label;
            });
        response.set_header("Content-Disposition", "attachment; filename=IssueTrace-Relay-" +
            std::to_string(id) + "-r" + std::to_string(revision) + ".zip");
        response.set_content(std::move(archive), "application/zip");
    });
    server.Post(R"(/api/v1/events/(\d+)/actions)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        requireParticipant(actor);
        const auto id = positiveNumber(request.matches[1].str());
        auto input = normalizedAction(readObject(request));
        const auto type = input.at("type").get<std::string>();
        if (type == "return") config.normalizeGroup(input);
        input.erase("group");
        if (type == "propose") {
            const auto recipient = config.members.find(input.at("recipient").get<std::string>());
            if (recipient == config.members.end() || recipient->second.hidden() ||
                (actor.automation && recipient->second.automation)) {
                throw std::invalid_argument("Invalid recipient");
            }
        }
        if (actor.automation && type != "propose" && type != "accept" && type != "cancelOffer" &&
            type != "progress" && type != "complete" && type != "checkpoint" && type != "effort") {
            throw Forbidden("Automation cannot claim unassigned team work");
        }
        send(response, store.act(id, actor.id, actor.automation, input));
    });
    if (!server.bind_to_port(address, port)) throw std::runtime_error("Unable to bind Relay address or port");
    if (bootstrapFrom) store.saveTeamSettings(config.stored(), bootstrapFrom);
    std::cout << "IssueTrace Relay " << ISSUETRACE_RELAY_VERSION
              << " http://" << (address.find(':') == std::string::npos ? address : "[" + address + "]")
              << ':' << port << '\n' << std::flush;
    if (!server.listen_after_bind()) throw std::runtime_error("HTTP listener stopped unexpectedly");
}

template<typename Char>
int run(int argc, Char** argv) try {
    if (argc == 2 && std::filesystem::path(argv[1]) == "--version") {
        std::cout << "issuetrace-relay " << ISSUETRACE_RELAY_VERSION << '\n';
        return 0;
    }
    if (argc < 4 || argc > 7) {
        std::cerr << "Usage: issuetrace-relay DATABASE MEMBERS_JSON WEB_DIRECTORY [PORT] [--listen IP]\n";
        return 2;
    }
    std::string address = "127.0.0.1";
    int position = 4;
    std::int64_t port = 8400;
    if (position < argc && std::filesystem::path(argv[position]) != "--listen")
        port = positiveNumber(std::filesystem::path(argv[position++]).string());
    if (port > 65535) throw std::invalid_argument("Invalid port");
    if (position < argc) {
        if (argc - position != 2 || std::filesystem::path(argv[position]) != "--listen")
            throw std::invalid_argument("Expected --listen followed by an IP address");
        address = std::filesystem::path(argv[position + 1]).string();
        in_addr ipv4{};
        in6_addr ipv6{};
        if (inet_pton(AF_INET, address.c_str(), &ipv4) != 1 && inet_pton(AF_INET6, address.c_str(), &ipv6) != 1)
            throw std::invalid_argument("--listen must be an IPv4 or IPv6 address");
    }
    EventStore store(argv[1]);
    const auto stored = store.teamSettings();
    const bool initialized = !stored.is_null() && stored.value("bootstrapComplete", false);
    Config config(initialConfig(stored, argv[2]));
    serve(store, config, argv[3], address, static_cast<int>(port), initialized ? nullptr : &stored);
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Relay startup failed: " << error.what() << '\n';
    return 1;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) { return run(argc, argv); }
#else
int main(int argc, char** argv) { return run(argc, argv); }
#endif
