#include <httplib.h>

#include "local_queries.hpp"
#include "local_materials.hpp"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <deque>
#include <limits>
#include <stdexcept>

namespace local_queries {
namespace {

struct EventNotFound : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void send(httplib::Response& response, const QJsonObject& object, int status = 200) {
    response.status = status;
    response.set_content(QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString(),
                         "application/json; charset=utf-8");
}

Parameters queryParameters(const httplib::Request& request) {
    Parameters params;
    for (const auto& [key, value] : request.params)
        params.insert(QString::fromStdString(key), QString::fromStdString(value));
    return params;
}

QJsonObject jsonBody(const httplib::Request& request) {
    if (!request.get_header_value("Content-Type").starts_with("application/json"))
        throw std::invalid_argument("Content-Type must be application/json");
    const auto data = QJsonDocument::fromJson(QByteArray::fromStdString(request.body));
    if (!data.isObject()) throw std::invalid_argument("Expected a JSON object");
    return data.object();
}

template <typename Write>
void sendWrite(issuetrace::IssueStore& store, const httplib::Request& request,
               httplib::Response& response, Write write) {
    const auto body = jsonBody(request);
    if (!request.has_header("Idempotency-Key")) {
        send(response, write(body), 201);
        return;
    }
    const auto key = request.get_header_value("Idempotency-Key");
    if (request.get_header_value_count("Idempotency-Key") != 1 || key.empty() || key.size() > 128 ||
        !std::ranges::all_of(key, [](unsigned char byte) { return byte >= 33 && byte <= 126; }))
        throw std::invalid_argument("Idempotency-Key must contain 1 to 128 visible ASCII characters");
    auto input = QByteArray::fromStdString(request.path);
    input += '\0';
    input += QJsonDocument(body).toJson(QJsonDocument::Compact);
    const auto fingerprint = QCryptographicHash::hash(input, QCryptographicHash::Sha256).toHex().toStdString();
    const auto result = store.replayableWrite(key, fingerprint, [&] {
        const auto data = write(body);
        const auto eventId = data.contains("event") ? data.value("event").toObject().value("id") : data.value("eventId");
        return issuetrace::WriteReceipt{eventId.toString().toStdString(),
            data.value("entryId").toString().toStdString(), QJsonDocument(data).toJson(QJsonDocument::Compact).toStdString()};
    });
    if (!result) {
        send(response, {{"ok", false}, {"error", "The original result was permanently deleted"}}, 410);
        return;
    }
    response.status = 201;
    response.set_content(*result, "application/json; charset=utf-8");
}

int pageValue(const Parameters& params, const QString& key, int fallback, int minimum, int maximum) {
    bool ok = false;
    const int number = params.value(key, QString::number(fallback)).toInt(&ok);
    if (!ok || number < minimum || number > maximum) throw std::invalid_argument("Invalid pagination");
    return number;
}

// The local server has one worker. Pin only membership/order, never deleted event bodies.
struct Listing {
    QString key;
    Parameters filters;
    std::vector<std::string> ids;
    std::chrono::steady_clock::time_point expires;
};

void listPage(const issuetrace::IssueStore& store, std::deque<Listing>& listings,
              Parameters params, httplib::Response& response) {
    const auto limit = pageValue(params, "limit", 100, 1, 500);
    const auto cursor = params.take("cursor");
    params.remove("limit");
    const auto now = std::chrono::steady_clock::now();
    while (!listings.empty() && listings.front().expires <= now) listings.pop_front();
    const auto asOf = QDateTime::currentMSecsSinceEpoch();
    QJsonArray page;
    QString key;
    std::size_t index = 0, total = 0;
    if (cursor.isEmpty()) {
        index = pageValue(params, "offset", 0, 0, std::numeric_limits<int>::max());
        params.remove("offset");
        auto events = select(store, params);
        total = events.size();
        while (index < total && page.size() < limit) page.append(issueFields(events[index++], asOf));
        if (index < total) {
            key = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Listing listing{key, params, {}, now + std::chrono::minutes(10)};
            listing.ids.reserve(total);
            for (auto& event : events) listing.ids.push_back(std::move(event.id));
            if (listings.size() >= 8) listings.pop_front();
            listings.push_back(std::move(listing));
        }
    } else {
        const auto parts = cursor.split(':');
        bool ok = false;
        index = parts.last().toUInt(&ok);
        if (parts.size() != 2 || !ok || !index || params.contains("offset"))
            throw std::invalid_argument("Invalid cursor or conflicting offset");
        key = parts.first();
        const auto listing = std::ranges::find(listings, key, &Listing::key);
        if (listing == listings.end()) {
            send(response, {{"ok", false}, {"error", "Cursor expired. Restart from the first page."}}, 410);
            return;
        }
        total = listing->ids.size();
        if (index >= total || listing->filters != params)
            throw std::invalid_argument("Cursor does not match query");
        while (index < total && page.size() < limit) {
            if (const auto event = store.findIssue(listing->ids[index++]))
                page.append(issueFields(*event, asOf));
        }
    }
    send(response, {{"ok", true}, {"events", page}, {"total", static_cast<qint64>(total)},
        {"nextCursor", index < total ? QJsonValue(key + ":" + QString::number(static_cast<qulonglong>(index))) : QJsonValue()},
        {"nextOffset", index < total ? QJsonValue(static_cast<qint64>(index)) : QJsonValue()}});
}

bool matchesToken(const httplib::Request& request, const QByteArray& token) {
    const auto header = request.get_header_value("Authorization");
    const auto input = std::string_view(header);
    if (!input.starts_with("Bearer ") || input.size() != static_cast<std::size_t>(token.size()) + 7) return false;
    volatile unsigned int difference = 0;
    for (std::size_t index = 0; index < static_cast<std::size_t>(token.size()); ++index)
        difference = difference | (static_cast<unsigned char>(input[index + 7]) ^ static_cast<unsigned char>(token[index]));
    return difference == 0;
}

}

int serve(issuetrace::IssueStore& store, int port, bool allowCreate, bool allowRecord) {
    const auto token = qgetenv("ISSUETRACE_DESK_TOKEN");
    if (token.size() < 32 || token.size() > 256 ||
        !std::ranges::all_of(token, [](unsigned char value) { return value > 32 && value < 127; }))
        throw std::invalid_argument("Set ISSUETRACE_DESK_TOKEN to a high-entropy token of 32–256 ASCII characters");
    std::deque<Listing> listings;
    httplib::Server server;
    server.new_task_queue = [] { return new httplib::ThreadPool(1, 1, 16); };
    server.set_default_headers({{"Cache-Control", "no-store"}, {"X-Content-Type-Options", "nosniff"}});
    server.set_read_timeout(5).set_write_timeout(15).set_payload_max_length(65536);
    server.set_pre_routing_handler([&](const auto& request, auto& response) {
        if (matchesToken(request, token)) return httplib::Server::HandlerResponse::Unhandled;
        response.set_header("WWW-Authenticate", "Bearer");
        send(response, {{"ok", false}, {"error", "A valid Bearer token is required"}}, 401);
        return httplib::Server::HandlerResponse::Handled;
    });
    server.set_exception_handler([](const auto&, auto& response, std::exception_ptr error) {
        try {
            std::rethrow_exception(error);
        } catch (const std::invalid_argument& e) {
            send(response, {{"ok", false}, {"error", QString::fromUtf8(e.what())}}, 400);
        } catch (const issuetrace::IdempotencyConflict& e) {
            send(response, {{"ok", false}, {"error", QString::fromUtf8(e.what())}}, 409);
        } catch (const EventNotFound& e) {
            send(response, {{"ok", false}, {"error", QString::fromUtf8(e.what())}}, 404);
        } catch (...) {
            send(response, {{"ok", false}, {"error", "Unable to access the workspace"}}, 500);
        }
    });
    server.Get("/api/v1/capabilities", [&](const auto&, auto& response) {
        send(response, {
            {"target", "desk"}, {"apiVersion", 1}, {"productVersion", ISSUETRACE_APP_VERSION},
            {"identity", QJsonObject{{"role", "local"}}},
            {"permissions", QJsonObject{{"createEvent", allowCreate}, {"appendRecord", allowRecord}}},
            {"writeIdempotency", true},
            {"createFields", QJsonArray{"title", "reporter", "description", "group", "tags",
                                        "owner", "version", "service", "ticket", "priority"}},
            {"filters", QJsonArray{"q", "owner", "status", "group", "tag", "dateField", "from", "until"}},
            {"statuses", QJsonArray{"pending", "investigating", "waiting", "completed"}},
            {"groupFilter", "pathWithDescendants"},
            {"page", QJsonObject{{"parameter", "cursor"}, {"responseField", "nextCursor"}}},
            {"timeUnits", QJsonObject{{"rangeQuery", "unixSeconds"}, {"event", "unixMilliseconds"}}}
        });
    });
    server.Get("/api/v1/events", [&](const auto& request, auto& response) {
        listPage(store, listings, queryParameters(request), response);
    });
    server.Get("/api/v1/events/report", [&](const auto& request, auto& response) {
        const auto params = queryParameters(request);
        send(response, report(select(store, params), params));
    });
    server.Get("/api/v1/events/export", [&](const auto& request, auto& response) {
        QJsonArray events;
        const auto asOf = QDateTime::currentMSecsSinceEpoch();
        for (const auto& event : select(store, queryParameters(request))) events.append(issueFields(event, asOf));
        send(response, {{"ok", true}, {"total", static_cast<qint64>(events.size())}, {"events", events}});
    });
    server.Post("/api/v1/events", [&](const auto& request, auto& response) {
        if (!allowCreate) {
            send(response, {{"ok", false}, {"error", "Event creation requires --allow-create"}}, 403);
            return;
        }
        sendWrite(store, request, response, [&](const auto& data) { return create(store, data); });
    });
    server.Post(R"(/api/v1/events/([A-Za-z0-9_-]+)/records)", [&](const auto& request, auto& response) {
        if (!allowRecord) {
            send(response, {{"ok", false}, {"error", "Appending records requires --allow-record"}}, 403);
            return;
        }
        sendWrite(store, request, response, [&](const auto& data) {
            const auto type = data.value("type").toString();
            const auto content = data.value("content").toString();
            if (content.trimmed().isEmpty() || content.contains(QChar::Null) || content.toUtf8().size() > 16384)
                throw std::invalid_argument("content must be non-empty text of at most 16384 UTF-8 bytes");
            const auto id = request.matches[1].str();
            if (!store.findIssue(id)) throw EventNotFound("Event not found");
            const auto record = local_materials::importRecord(store, QString::fromStdString(id), type, content, {});
            return QJsonObject{{"ok", true}, {"eventId", QString::fromStdString(id)},
                {"entryId", QString::fromStdString(record.id)}, {"type", QString::fromStdString(record.type)},
                {"occurredAtMs", static_cast<qint64>(record.occurredAt)}};
        });
    });
    server.Get(R"(/api/v1/events/([A-Za-z0-9_-]+))", [&](const auto& request, auto& response) {
        const auto data = detail(store, QString::fromStdString(request.matches[1].str()),
                                 request.get_param_value("includeContent") == "1");
        if (data.isEmpty()) send(response, {{"ok", false}, {"error", "Event not found"}}, 404);
        else send(response, data);
    });
    if (!server.bind_to_port("127.0.0.1", port)) throw std::runtime_error("Unable to bind Desk API to loopback");
    std::fprintf(stderr, "Desk API listening on http://127.0.0.1:%d\n", port);
    if (!server.listen_after_bind()) throw std::runtime_error("Desk API stopped unexpectedly");
    return 0;
}

}
