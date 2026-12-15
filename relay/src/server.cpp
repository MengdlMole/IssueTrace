// SPDX-License-Identifier: GPL-3.0-or-later
#include "http_api.hpp"
#include "material_export.hpp"
#include "team_access.hpp"

#include <httplib.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <tuple>
#include <utility>

namespace {

using issuetrace::relay::EventStore;
using issuetrace::relay::http::listQuery;
using issuetrace::relay::http::positiveNumber;
using issuetrace::relay::http::readObject;
using issuetrace::relay::http::send;
using issuetrace::relay::http::sendEventReport;
using Json = nlohmann::json;
using Request = httplib::Request;
using Response = httplib::Response;

using issuetrace::relay::BrowserSessions;
using issuetrace::relay::Config;
using issuetrace::relay::Forbidden;
using issuetrace::relay::Unauthorized;
using issuetrace::relay::initialConfig;
using issuetrace::relay::sha256;

std::string idempotencyKey(const Request& request) {
    const auto requestKey = request.get_header_value("Idempotency-Key");
    if (request.has_header("Idempotency-Key") &&
        (request.get_header_value_count("Idempotency-Key") != 1 || requestKey.empty() || requestKey.size() > 128 ||
         !std::ranges::all_of(requestKey, [](unsigned char byte) { return byte >= 33 && byte <= 126; }))) {
        throw std::invalid_argument("Idempotency-Key must contain 1 to 128 visible ASCII characters");
    }
    return requestKey;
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
    server.Post("/api/v1/session", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = BrowserSessions::bearer(config, request);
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
        send(response, config.contextFor(sessions.authenticate(config, request)));
    });
    server.Get("/api/v1/capabilities", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        send(response, {
            {"target", "relay"}, {"apiVersion", 1}, {"productVersion", ISSUETRACE_RELAY_VERSION},
            {"instanceId", store.instanceId()},
            {"inboxViews", {"available", "incoming"}},
            {"deskReturn", {{"version", 1}, {"receipts", true}, {"onlineActionsV2", {"propose", "complete"}}, {"maxAttachmentBytesTotal", 10485760},
                            {"requiresCurrentHandler", true}, {"requiresRevision", true}}},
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
        const auto& actor = sessions.authenticate(config, request);
        auto query = listQuery(request);
        if (request.has_param("inbox")) {
            requireParticipant(actor);
            const auto view = request.get_param_value("inbox");
            if (view == "available") query.available = true;
            else if (view == "incoming") query.incomingFor = actor.id;
            else throw std::invalid_argument("Unknown inbox view");
        }
        send(response, store.list(query));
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
        const auto requestKey = idempotencyKey(request);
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
    server.Get(R"(/api/v1/events/(\d+)/desk-return/receipt)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        requireParticipant(actor);
        const auto key = idempotencyKey(request);
        if (key.empty()) throw std::invalid_argument("Missing Idempotency-Key");
        response.set_header("Cache-Control", "no-store");
        send(response, store.returnReceipt(positiveNumber(request.matches[1].str()), actor.id, key));
    });
    server.Post(R"(/api/v1/events/(\d+)/desk-return)", [&](const Request& request, Response& response) {
        std::shared_lock guard(configMutex);
        const auto& actor = sessions.authenticate(config, request);
        requireParticipant(actor);
        if (request.get_header_value("Content-Type") != "application/octet-stream")
            throw std::invalid_argument("Content-Type must be application/octet-stream");
        const std::string_view body = request.body;
        const auto end = body.find('\n');
        if (end > 65536) throw std::invalid_argument("Invalid Desk return header");
        const auto desk = Json::parse(body.substr(0, end));
        if (desk.value("operation", "") == "propose") config.validateRecipient(actor, desk);
        const auto key = idempotencyKey(request);
        send(response, store.submitMaterials(positiveNumber(request.matches[1].str()), actor.id,
            body.substr(end + 1), desk.at("attachments"), desk, key, key.empty() ? std::string{} : sha256(body)));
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
        material.event["instanceId"] = store.instanceId();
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
        const auto command = readObject(request);
        if (command.contains("instanceId") && command.at("instanceId") != store.instanceId())
            throw issuetrace::relay::Conflict("Relay instance changed");
        auto input = normalizedAction(command);
        const auto type = input.at("type").get<std::string>();
        if (type == "return") config.normalizeGroup(input);
        input.erase("group");
        if (type == "propose") config.validateRecipient(actor, input);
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
