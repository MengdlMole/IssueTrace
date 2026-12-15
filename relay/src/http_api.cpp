// SPDX-License-Identifier: GPL-3.0-or-later
#include "http_api.hpp"

#include <httplib.h>
#include <charconv>
#include <regex>

namespace issuetrace::relay::http {

using Json = nlohmann::json;
using Request = httplib::Request;
using Response = httplib::Response;

bool validId(const std::string& id) {
    static const std::regex pattern("[A-Za-z0-9][A-Za-z0-9_.-]{0,63}");
    return std::regex_match(id, pattern);
}

bool validText(const std::string& text, std::size_t limit) {
    return text.size() <= limit && text.find('\0') == std::string::npos &&
        text.find_first_not_of(" \t\r\n") != std::string::npos;
}

void send(Response& response, Json body, int status) {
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

static EventTime timeField(std::string_view field, EventTime fallback) {
    if (field.empty()) return fallback;
    if (field == "created") return EventTime::created;
    if (field == "updated") return EventTime::updated;
    if (field == "completed") return EventTime::completed;
    throw std::invalid_argument("Unknown time field");
}

static std::int64_t timeNumber(std::string_view value) {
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

static EventView reportView(std::string_view by) {
    if (by == "group") return EventView::group;
    if (by == "tag") return EventView::tag;
    if (by == "status") return EventView::status;
    if (by == "day") return EventView::day;
    if (by == "month") return EventView::month;
    throw std::invalid_argument("Invalid report dimension");
}

static void appendCsvCell(std::string& csv, std::string_view value) {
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
    if (request.has_param("inbox")) throw std::invalid_argument("Inbox views are only available on the event list");
    const auto query = listQuery(request);
    if (query.cursor) throw std::invalid_argument("Reports use filters without pagination");
    const auto format = request.get_param_value("format");
    auto by = request.get_param_value("by");
    if (by.empty()) by = "group";
    if (!format.empty() && format != "json" && format != "csv")
        throw std::invalid_argument("Invalid report format");
    auto report = store.list(query, exportRows ? EventView::exportRows : reportView(by));
    auto& rows = report.at(exportRows ? "events" : "buckets");
    if (format != "csv") {
        if (exportRows) send(response, {{"total", rows.size()}, {"events", std::move(rows)}});
        else {
            report["by"] = by;
            report["dateField"] = query.range == EventTime::updated ? "updated" :
                query.range == EventTime::completed ? "completed" : "created";
            send(response, std::move(report));
        }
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


}  // namespace issuetrace::relay::http
