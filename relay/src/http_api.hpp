// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "event_store.hpp"

#include <string_view>

namespace httplib { struct Request; struct Response; }

namespace issuetrace::relay::http {

bool validId(const std::string& id);
bool validText(const std::string& text, std::size_t limit);
std::int64_t positiveNumber(std::string_view value);
nlohmann::json readObject(const httplib::Request& request);
void send(httplib::Response& response, nlohmann::json body, int status = 200);
EventListQuery listQuery(const httplib::Request& request);
void sendEventReport(httplib::Response& response, const httplib::Request& request,
                     EventStore& store, bool exportRows);

}  // namespace issuetrace::relay::http
