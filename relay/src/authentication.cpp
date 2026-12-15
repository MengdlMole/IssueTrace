// SPDX-License-Identifier: GPL-3.0-or-later
#include "team_access.hpp"

#include <httplib.h>
#if defined(_WIN32)
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/evp.h>
#include <openssl/rand.h>
#endif

#include <cstdlib>

namespace issuetrace::relay {

using Request = httplib::Request;
using Response = httplib::Response;

static std::string hexEncode(const unsigned char (&bytes)[32]) {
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

static bool sameHash(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    volatile unsigned int difference = 0;
    for (std::size_t index = 0; index < left.size(); ++index) {
        difference = difference | (static_cast<unsigned char>(left[index]) ^
                                   static_cast<unsigned char>(right[index]));
    }
    return difference == 0;
}

const Member& BrowserSessions::bearer(const Config& config, const Request& request) {
    const auto header = request.get_header_value("Authorization");
    if (!header.starts_with("Bearer ") || header.size() < 39 || header.size() > 263) {
        throw Unauthorized("A valid bearer token is required");
    }
    const auto token = std::string_view(header).substr(7);
    const auto digest = sha256(token);
    for (const auto& [id, member] : config.members) {
        if (sameHash(member.tokenHash, digest)) return member;
    }
    throw Unauthorized("A valid bearer token is required");
}

BrowserSessions::BrowserSessions(int port, bool secure)
    : cookieName_("issuetrace_relay_" + std::to_string(port)), secure_(secure) {}

const Member& BrowserSessions::authenticate(const Config& config, const Request& request) {
    if (request.has_header("Authorization")) return bearer(config, request);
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

void BrowserSessions::start(const Member& member, const Request& request, Response& response) {
    const auto id = randomToken();
    const auto previous = cookie(request);
    const auto now = Clock::now();
    std::scoped_lock guard(mutex_);
    std::erase_if(sessions_, [now](const auto& item) { return item.second.expires <= now; });
    sessions_.erase(previous);
    sessions_.emplace(id, Session{member.key(), member.tokenHash, now + std::chrono::hours(12)});
    setCookie(response, id);
}

void BrowserSessions::end(const Request& request, Response& response) {
    const auto id = cookie(request);
    std::scoped_lock guard(mutex_);
    sessions_.erase(id);
    setCookie(response, "");
}

std::string BrowserSessions::cookie(const Request& request) const {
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

void BrowserSessions::setCookie(Response& response, const std::string& id) const {
    response.set_header("Set-Cookie", cookieName_ + '=' + id +
        "; Path=/api/v1/; HttpOnly; SameSite=Strict" + (secure_ ? "; Secure" : "") +
        (id.empty() ? "; Max-Age=0" : ""));
}

}  // namespace issuetrace::relay
