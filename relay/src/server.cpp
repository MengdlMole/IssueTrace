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

struct Member {
    std::string id;
    std::string label;
    std::string tokenHash;
    bool automation;
    bool admin;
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
            Member member{person.at("id").get<std::string>(), person.at("label").get<std::string>(),
                person.at("tokenSha256").get<std::string>(), person.value("automation", false), role == "admin"};
            human |= !member.automation;
            if ((role != "user" && role != "admin") || (member.automation && member.admin) ||
                !validId(member.id) || !std::regex_match(member.tokenHash, hash) ||
                !validText(member.label, 128) || !hashes.insert(member.tokenHash).second ||
                !members.emplace(member.id, member).second) {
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
        for (const auto& [id, member] : members) {
            Json person{{"id", id}, {"label", member.label}, {"automation", member.automation},
                        {"role", member.admin ? "admin" : "user"}};
            if (includeHashes) person["tokenSha256"] = member.tokenHash;
            result.push_back(std::move(person));
        }
        return result;
    }

    Json tagList() const { return tags ? Json(*tags) : Json(nullptr); }

    Json stored() const {
        return {{"groups", groups}, {"archivedGroups", archivedGroups}, {"tags", tagList()},
                {"members", people(true)}};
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
                if (!members.emplace(id, Member{id, label, sha256(token), false, role == "admin"}).second)
                    throw issuetrace::relay::Conflict("Member ID already exists");
            } else {
                if (id == actor.id) throw std::invalid_argument("Another administrator must rotate your token");
                if (!members.contains(id)) throw issuetrace::relay::NotFound("Member not found");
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
        sessions_.emplace(id, Session{member.id, member.tokenHash, now + std::chrono::hours(12)});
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

void serve(EventStore& store, Config& config, const std::filesystem::path& assets,
           const std::string& address, int port) {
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
        return {{"actor", actor.id}, {"automation", actor.automation},
                        {"role", actor.admin ? "admin" : "user"}, {"members", config.people()},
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
    server.Get("/api/v1/admin", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        if (!sessions.authenticate(config, request).admin) throw Forbidden("Administrator access required");
        send(response, {{"members", config.people()}, {"groups", config.groups},
                        {"archivedGroups", config.archivedGroups}, {"tags", config.tagList()}});
    });
    server.Post("/api/v1/admin", [&](const Request& request, Response& response) {
        std::unique_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        if (!actor.admin) throw Forbidden("Administrator access required");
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
    server.Post("/api/v1/events", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        auto input = readObject(request);
        config.normalizeGroup(input);
        if (config.tags) {
            const auto tags = input.value("tags", Json::array());
            if (!tags.is_array()) throw std::invalid_argument("Invalid tags");
            for (const auto& tag : tags) {
                if (!config.tags->contains(tag.get<std::string>())) throw std::invalid_argument("Unknown or retired tag");
            }
        }
        send(response, store.submit(actor.id, input), 201);
    });
    server.Get(R"(/api/v1/events/(\d+))", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        sessions.authenticate(config, request);
        send(response, store.show(positiveNumber(request.matches[1].str())));
    });
    server.Post(R"(/api/v1/events/(\d+)/classification)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        if (!actor.admin) throw Forbidden("Administrator access required");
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
        send(response, store.classify(id, actor.id, input, !config.archivedGroups.contains(group)));
    });
    server.Post(R"(/api/v1/events/(\d+)/attachments)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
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
        auto material = store.material(id, actor.id);
        const auto group = material.event.at("group").get<std::string>();
        const auto revision = material.event.at("revision").get<std::int64_t>();
        const auto label = config.groups.find(group);
        auto archive = issuetrace::relay::materialArchive(std::move(material),
            label == config.groups.end() ? group : label->second, [&](const std::string& memberId) {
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
        const auto id = positiveNumber(request.matches[1].str());
        auto input = normalizedAction(readObject(request));
        const auto type = input.at("type").get<std::string>();
        if (type == "return") config.normalizeGroup(input);
        input.erase("group");
        if (type == "propose") {
            const auto recipient = config.members.find(input.at("recipient").get<std::string>());
            if (recipient == config.members.end() || (actor.automation && recipient->second.automation)) {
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
    Config config(stored.is_null() ? readConfig(argv[2]) : stored);
    serve(store, config, argv[3], address, static_cast<int>(port));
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
