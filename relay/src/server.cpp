// SPDX-License-Identifier: GPL-3.0-or-later
#include "event_store.hpp"

#include <httplib.h>
#if defined(_WIN32)
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#endif

#include <charconv>
#include <climits>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <tuple>
#include <utility>

namespace {

using issuetrace::relay::EventStore;
using Json = nlohmann::json;
using Request = httplib::Request;
using Response = httplib::Response;

struct Unauthorized final : std::runtime_error { using std::runtime_error::runtime_error; };
using issuetrace::relay::Forbidden;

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
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto byte : digest) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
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
};

struct Config {
    std::map<std::string, Member> members;
    std::map<std::string, std::string> queues;

    explicit Config(const std::filesystem::path& path) {
        std::ifstream input(path);
        if (!input) throw std::runtime_error("Cannot open member configuration");
        const auto config = Json::parse(input);
        const auto& people = config.at("members");
        const auto& groups = config.at("queues");
        if (!people.is_array() || people.empty() || !groups.is_object() || groups.empty()) {
            throw std::invalid_argument("Configure at least one member and one queue");
        }
        const std::regex identity("[A-Za-z0-9][A-Za-z0-9_.-]{0,63}");
        const std::regex hash("[a-f0-9]{64}");
        std::set<std::string> hashes;
        bool human = false;
        for (const auto& person : people) {
            Member member{person.at("id").get<std::string>(), person.at("label").get<std::string>(),
                person.at("tokenSha256").get<std::string>(), person.value("automation", false)};
            human |= !member.automation;
            if (!std::regex_match(member.id, identity) || !std::regex_match(member.tokenHash, hash) ||
                member.label.empty() || member.label.size() > 128 || !hashes.insert(member.tokenHash).second ||
                !members.emplace(member.id, member).second) {
                throw std::invalid_argument("Invalid or duplicate member configuration");
            }
        }
        if (!human) throw std::invalid_argument("Configure at least one human member");
        for (const auto& [id, description] : groups.items()) {
            const auto text = description.get<std::string>();
            if (!std::regex_match(id, identity) || text.empty() || text.size() > 512) {
                throw std::invalid_argument("Invalid queue or queue description");
            }
            queues.emplace(id, text);
        }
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

    void requireQueue(const Json& input) const {
        if (!queues.contains(input.at("queue").get<std::string>())) {
            throw std::invalid_argument("Unknown queue");
        }
    }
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
    const auto result = Json::parse(request.body);
    if (!result.is_object()) throw std::invalid_argument("Expected a JSON object");
    return result;
}

Json normalizedAction(const Json& input) {
    const auto type = input.at("type").get<std::string>();
    Json command{{"type", type}, {"revision", input.at("revision")}};
    for (const auto* key : {"queue", "recipient", "offerMinutes", "checkpointMinutes", "minutes", "text"}) {
        if (input.contains(key)) command[key] = input.at(key);
    }
    return command;
}

void serve(EventStore& store, const Config& config, const std::filesystem::path& assets, int port) {
    httplib::Server server;
    server.new_task_queue = [] { return new httplib::ThreadPool(4, 8, 64); };
    server.set_payload_max_length(65536).set_read_timeout(10).set_write_timeout(10);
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
    server.Get("/api/v1/context", [&](const Request& request, Response& response) {
        const auto& actor = config.authenticate(request);
        Json members = Json::array();
        for (const auto& [id, member] : config.members) {
            members.push_back({{"id", id}, {"label", member.label}, {"automation", member.automation}});
        }
        send(response, {{"actor", actor.id}, {"automation", actor.automation},
                        {"members", std::move(members)}, {"queues", config.queues}});
    });
    server.Get("/api/v1/events", [&](const Request& request, Response& response) {
        config.authenticate(request);
        const auto before = request.has_param("before")
            ? positiveNumber(request.get_param_value("before")) : INT64_MAX;
        const auto status = request.get_param_value("status");
        const auto followup = request.get_param_value("followup");
        if ((!status.empty() && status != "queued" && status != "inProgress" && status != "completed") ||
            (!followup.empty() && followup != "1")) throw std::invalid_argument("Invalid filter");
        send(response, store.list(before, status, followup == "1"));
    });
    server.Post("/api/v1/events", [&](const Request& request, Response& response) {
        const auto& actor = config.authenticate(request);
        const auto input = readObject(request);
        config.requireQueue(input);
        send(response, store.submit(actor.id, input), 201);
    });
    server.Get(R"(/api/v1/events/(\d+))", [&](const Request& request, Response& response) {
        config.authenticate(request);
        send(response, store.show(positiveNumber(request.matches[1].str())));
    });
    server.Post(R"(/api/v1/events/(\d+)/actions)", [&](const Request& request, Response& response) {
        const auto& actor = config.authenticate(request);
        const auto id = positiveNumber(request.matches[1].str());
        const auto input = normalizedAction(readObject(request));
        const auto type = input.at("type").get<std::string>();
        if (type == "return") config.requireQueue(input);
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
    if (!server.bind_to_port("127.0.0.1", port)) throw std::runtime_error("Unable to bind Relay port");
    std::cout << "IssueTrace Relay " << ISSUETRACE_RELAY_VERSION
              << " http://127.0.0.1:" << port << '\n' << std::flush;
    if (!server.listen_after_bind()) throw std::runtime_error("HTTP listener stopped unexpectedly");
}

template<typename Char>
int run(int argc, Char** argv) try {
    if (argc == 2 && std::filesystem::path(argv[1]) == "--version") {
        std::cout << "issuetrace-relay " << ISSUETRACE_RELAY_VERSION << '\n';
        return 0;
    }
    if (argc < 4 || argc > 5) {
        std::cerr << "Usage: issuetrace-relay DATABASE MEMBERS_JSON WEB_DIRECTORY [PORT]\n";
        return 2;
    }
    const auto port = argc == 5 ? positiveNumber(std::filesystem::path(argv[4]).string()) : 8400;
    if (port > 65535) throw std::invalid_argument("Invalid port");
    const Config config(argv[2]);
    EventStore store(argv[1]);
    serve(store, config, argv[3], static_cast<int>(port));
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
