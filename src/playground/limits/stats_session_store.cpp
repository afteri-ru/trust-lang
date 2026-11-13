// trust-playground: реализация StatsSessionStore (см. include/playground/limits/stats_session_store.h).

#include "playground/limits/stats_session_store.h"

#include "playground/server/util.h"
#include "utils/strings.hpp"

namespace trust {
namespace playground {

bool StatsSessionStore::ok(const std::string& sessionId, int ttlSec, int maxSec) {
    if (sessionId.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) {
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    const int ttl = ttlSec > 0 ? ttlSec : 600;
    if (now - it->second.lastAccess >= std::chrono::seconds(ttl) || (maxSec > 0 && now - it->second.created >= std::chrono::seconds(maxSec))) {
        sessions_.erase(it);
        return false;
    }
    it->second.lastAccess = now; // sliding refresh
    return true;
}

std::string StatsSessionStore::create() {
    const std::string bytes = randomBytes(16);
    const std::string id = utils::hexEncode(std::string_view(bytes));
    Session s;
    s.created = std::chrono::steady_clock::now();
    s.lastAccess = s.created;
    std::lock_guard<std::mutex> lock(mu_);
    sessions_[id] = s;
    return id;
}

void StatsSessionStore::destroy(const std::string& sessionId) {
    if (sessionId.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    sessions_.erase(sessionId);
}

} // namespace playground
} // namespace trust
