#include "release_routes.h"
#include "metrics_auth.h"
#include "bounded_json.h"
#include "file_descriptor.h"
#include "query_string.h"
#include "threading.h"
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <charconv>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace fortis::operations {
namespace {
constexpr size_t kCapacity = 64 * 1024;
constexpr size_t kHostPageCapacity = 512 * 1024;
constexpr int64_t kHealthFreshMs = 60 * 1000;
base::Mutex release_mutex;
std::array<char, 1024> release_directory{};
std::array<char, kMetricsTokenMaxBytes + 1> observation_token{};
std::array<char, kCapacity> snapshot{};
std::array<codec::BoundedJsonToken, 8192> release_tokens{};
size_t snapshot_length = 0;
int snapshot_status = 503;
uint64_t cached_page = UINT64_MAX;
bool cached_history = false;
int64_t cached_second = -1;
const char kReleasePage[] =
#include "release_page.inc"
    ;

void Reply(int client, bool head, int status, const char* type, const char* data, size_t length) {
  http::HttpResponse response{status,
                              status == 200   ? "OK"
                              : status == 400 ? "Bad Request"
                              : status == 404 ? "Not Found"
                                              : "Service Unavailable",
                              type, reinterpret_cast<const uint8_t*>(data), length};
  response.cache_control = "no-store";
  WriteHttpResponse(client, response, head);
}
void HandlePage(int client, const http::HttpRequest&, bool head, void*) {
  Reply(client, head, 200, "text/html; charset=utf-8", kReleasePage, sizeof(kReleasePage) - 1);
}
void HandleSnapshot(int client, const http::HttpRequest& request, bool head, void*) {
  const bool history = std::strcmp(request.path, "/releasesz/history") == 0;
  uint64_t page = 0;
  const auto query = http::query_string::Query::FromTarget(request.raw_target ? request.raw_target : request.path);
  http::query_string::Component value;
  const bool has_page = query.First("page", &value);
  if (!query.Valid() || (has_page && (!history || !value.Unsigned(360287970189639ULL, &page))) ||
      (history && !has_page)) {
    constexpr char error[] = "{\"error\":\"invalid_query\"}";
    Reply(client, head, 400, "application/json; charset=utf-8", error, sizeof(error) - 1);
    return;
  }
  base::LockGuard guard(release_mutex);
  timespec now{};
  const bool clock_ok = clock_gettime(CLOCK_MONOTONIC, &now) == 0;
  const int64_t second = clock_ok ? static_cast<int64_t>(now.tv_sec) : -1;
  if (second < 0 || second != cached_second || history != cached_history || page != cached_page) {
    snapshot_length = 0;
    snapshot_status = 503;
    char path[1200];
    const int length = history ? std::snprintf(path, sizeof(path), "%s/history-%llu.json", release_directory.data(),
                                               static_cast<unsigned long long>(page))
                               : std::snprintf(path, sizeof(path), "%s/current.json", release_directory.data());
    if (length > 0 && static_cast<size_t>(length) < sizeof(path)) {
      base::FileDescriptor file(::open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
      if (file.get() < 0 && errno == ENOENT) snapshot_status = history ? 404 : 200;
      if (file.get() >= 0) {
        struct stat info {};
        bool ok = fstat(file.get(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 &&
                  static_cast<uint64_t>(info.st_size) < snapshot.size();
        while (ok && snapshot_length < snapshot.size()) {
          const ssize_t count =
              ::read(file.get(), snapshot.data() + snapshot_length, snapshot.size() - snapshot_length);
          if (count < 0 && errno == EINTR) continue;
          if (count < 0) {
            ok = false;
            break;
          }
          if (!count) break;
          snapshot_length += static_cast<size_t>(count);
        }
        codec::BoundedJsonDocument document;
        codec::BoundedJsonError error{};
        ok = ok && snapshot_length < snapshot.size() &&
             document.Parse(reinterpret_cast<const unsigned char*>(snapshot.data()), snapshot_length,
                            release_tokens.data(), release_tokens.size(), &error);
        double schema = 0;
        ok = ok && document.Number(document.FindObjectValue(document.root(), "schemaVersion"), &schema) && schema == 1;
        if (ok) snapshot_status = 200;
        else snapshot_length = 0;
      }
    }
    cached_second = second;
    cached_history = history;
    cached_page = page;
  }
  if (snapshot_status == 200 && !snapshot_length) {
    constexpr char absent[] =
        "{\"schemaVersion\":1,\"managed\":false,\"current\":null,\"candidate\":null,\"latestPage\":null,"
        "\"observedAtMs\":null}";
    Reply(client, head, 200, "application/json; charset=utf-8", absent, sizeof(absent) - 1);
  } else if (snapshot_status == 200)
    Reply(client, head, 200, "application/json; charset=utf-8", snapshot.data(), snapshot_length);
  else {
    constexpr char missing[] = "{\"error\":\"history_not_found\"}";
    constexpr char failed[] = "{\"error\":\"release_metadata_unavailable\"}";
    Reply(client, head, snapshot_status, "application/json; charset=utf-8", snapshot_status == 404 ? missing : failed,
          snapshot_status == 404 ? sizeof(missing) - 1 : sizeof(failed) - 1);
  }
}
/** One regular file of the status directory, at most `limit` bytes. The
 * directory is fixed at registration, before any worker runs. */
bool ReadHostFile(const char* name, std::string* out, size_t limit, const char* directory = release_directory.data()) {
  char path[1200];
  const int length = std::snprintf(path, sizeof(path), "%s/%s", directory, name);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(path)) return false;
  base::FileDescriptor file(::open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  struct stat info {};
  if (file.get() < 0 || fstat(file.get(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0 ||
      static_cast<uint64_t>(info.st_size) > limit)
    return false;
  out->assign(static_cast<size_t>(info.st_size), '\0');
  size_t have = 0;
  while (have < out->size()) {
    const ssize_t count = ::read(file.get(), out->data() + have, out->size() - have);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return false;
    have += static_cast<size_t>(count);
  }
  return true;
}
// Select a fixed file from the read-only OS mount. The URL never supplies
// path components. Generation checks prevent old ring pages looking fresh.
void HandleObservations(int client, const http::HttpRequest& request, bool head, void*) {
  // Protect the data and both HTML routes with the existing metrics
  // policy. Never accept query parameters, forwarding headers or cookies.
  if (!MatchesMetricsBearer(request.authorization, observation_token.data())) {
    auto denied = http::JsonResponse(401, "Unauthorized", R"({"error":"UNAUTHORIZED"})");
    std::snprintf(denied.www_authenticate, sizeof(denied.www_authenticate), "Bearer realm=\"fortis-metrics\"");
    WriteHttpResponse(client, denied, head);
    return;
  }
  if (std::strcmp(request.path, "/observations.json") != 0) {
    static constexpr char page[] =
#include "observations_page.inc"
        ;
    Reply(client, head, 200, "text/html; charset=utf-8", page, sizeof(page) - 1);
    return;
  }
  const auto query = http::query_string::Query::FromTarget(request.raw_target ? request.raw_target : request.path);
  http::query_string::Component field;
  // Recorder health lives in volatile storage. Never use a query value
  // as a filename, or fall back to a public health route on an old image.
  if (query.Valid() && query.First("health", &field)) {
    const auto* runtime =
        std::string_view(release_directory.data()) == "/deployment" ? "/observations" : release_directory.data();
    std::string health;
    if (!ReadHostFile("recorder-health.json", &health, 2048, runtime)) health = R"({"version":0})";
    Reply(client, head, 200, "application/json", health.data(), health.size());
    return;
  }
  uint64_t step = 5, age = 0;
  const bool valid = query.Valid() && (!query.First("step", &field) || field.Unsigned(86400, &step)) &&
                     (!query.First("page", &field) || field.Unsigned(365, &age));
  uint64_t count = 0;
  for (const auto& level :
       std::array<std::array<uint64_t, 2>, 5>{{{5, 13}, {60, 49}, {300, 217}, {3600, 147}, {86400, 32}}})
    if (step == level[0]) count = level[1];
  // Keep the original on-disk slot moduli during rolling upgrades. Only
  // page ages intersecting the 30-day history are valid for operators.
  const auto width = step == 60 ? 60u : 120u;
  constexpr uint64_t horizon = 30 * 86400;
  if (!valid || age >= count || age > horizon / (step * width) + (horizon % (step * width) != 0)) {
    constexpr char invalid[] = R"({"error":"invalid_range"})";
    Reply(client, head, 400, "application/json", invalid, sizeof(invalid) - 1);
    return;
  }
  const auto now = time(nullptr);
  const auto current = now > 0 ? static_cast<uint64_t>(now) / ((step == 60 ? 60 : 120) * step) : 0;
  const auto generation = current >= age ? current - age : 0;
  auto name = "metrics-" + std::to_string(step) + "-" + std::to_string(generation % count) + ".json";
  std::string data;
  const auto prefix = "{\"version\":1,\"step\":" + std::to_string(step) +
                      ",\"generation\":" + std::to_string(generation) + ",\"points\":[";
  // Managed images mount the memory ring separately from persistent pages.
  const auto* directory = step == 5 && std::string_view(release_directory.data()) == "/deployment"
                              ? "/observations"
                              : release_directory.data();
  if (!ReadHostFile(name.c_str(), &data, kHostPageCapacity, directory) || !data.starts_with(prefix))
    data = prefix + "]}";
  // Enforce expiry even when the recorder is stopped or still upgrading.
  // The producer encodes flat integer/null rows in chronological order.
  std::string result = prefix;
  auto pos = prefix.size();
  const auto wall = now > 0 ? static_cast<uint64_t>(now) : 0;
  while (pos < data.size() && data[pos] == '[') {
    const auto end = data.find(']', pos);
    if (end == std::string::npos) break;
    uint64_t stamp{};
    const auto parsed = std::from_chars(data.data() + pos + 1, data.data() + end, stamp);
    if (parsed.ec != std::errc{} || parsed.ptr == data.data() + end || *parsed.ptr != ',') break;
    if (stamp <= wall && wall - stamp <= horizon && stamp / (step * width) == generation) {
      if (result.size() > prefix.size()) result += ',';
      result.append(data, pos, end - pos + 1);
    }
    pos = end + 2;
  }
  result += "]}";
  Reply(client, head, 200, "application/json", result.data(), result.size());
}

void HandleHealth(int client, const http::HttpRequest& request, bool head, void*) {
  const bool json = std::strcmp(request.path, "/health.json") == 0;
  std::string body;
  if (!CopyHostPage(json ? "health.json" : "health.html", &body)) {
    // No orchestrator writes a report on this host: say so, as a failure,
    // without guessing at health this node cannot judge.
    constexpr char absent[] = "{\"error\":\"health_report_unavailable\"}";
    Reply(client, head, 503, "application/json; charset=utf-8", absent, sizeof(absent) - 1);
    return;
  }
  Reply(client, head, HostHealthStatus(), json ? "application/json; charset=utf-8" : "text/html; charset=utf-8",
        body.data(), body.size());
}
/** The host's report about this node: which release runs, which is coming
 * and when. Handed out as the host wrote it. */
void HandleNodeReport(int client, const http::HttpRequest&, bool head, void*) {
  std::string body;
  if (!CopyHostPage("node.json", &body)) {
    // No orchestrator writes a report on this host.
    constexpr char absent[] = "{\"error\":\"node_report_unavailable\"}";
    Reply(client, head, 404, "application/json; charset=utf-8", absent, sizeof(absent) - 1);
    return;
  }
  Reply(client, head, 200, "application/json; charset=utf-8", body.data(), body.size());
}
void HandleFirewall(int client, const http::HttpRequest& request, bool head, void*) {
  const bool html = std::strcmp(request.path, "/firewall") == 0;
  const bool traffic = std::strcmp(request.path, "/firewall.json") == 0;
  const char* file = html ? "firewall.html" : (traffic ? "firewall.json" : "firewall-kernel.json");
  std::string body;
  if (!ReadHostFile(file, &body, 32 * 1024)) {
    constexpr char absent[] = "{\"error\":\"firewall_report_unavailable\"}";
    Reply(client, head, 503, "application/json; charset=utf-8", absent, sizeof(absent) - 1);
    return;
  }
  Reply(client, head, 200, html ? "text/html; charset=utf-8" : "application/json; charset=utf-8", body.data(),
        body.size());
}
void HandleCache(int client, const http::HttpRequest&, bool head, void*) {
  std::string body;
  if (!CopyHostPage("cache.html", &body)) {
    constexpr char absent[] = "{\"error\":\"cache_report_unavailable\"}";
    Reply(client, head, 503, "application/json; charset=utf-8", absent, sizeof(absent) - 1);
    return;
  }
  Reply(client, head, 200, "text/html; charset=utf-8", body.data(), body.size());
}
/** The host's report about its sandbox: limits, what is reserved, and how
 * many jobs are in each state. It names no job. Handed out as the host wrote it. */
void HandleSandboxHost(int client, const http::HttpRequest&, bool head, void*) {
  std::string body;
  if (!CopyHostPage("sandbox.json", &body)) {
    constexpr char absent[] = R"({"error":"sandbox_report_unavailable"})";
    Reply(client, head, 503, "application/json; charset=utf-8", absent, sizeof(absent) - 1);
    return;
  }
  Reply(client, head, 200, "application/json; charset=utf-8", body.data(), body.size());
}
}  // namespace
bool CopyHostPage(const char* name, std::string* out) {
  return name && out && release_directory[0] == '/' && ReadHostFile(name, out, kHostPageCapacity);
}
int HostHealthStatus() {
  std::string line;
  if (release_directory[0] != '/' || !ReadHostFile("health.status", &line, 64) || line.back() != '\n') return 503;
  const auto space = line.find(' ');
  if (space == std::string::npos) return 503;
  int status = 0;
  int64_t written = 0;
  const char* begin = line.data();
  const auto first = std::from_chars(begin, begin + space, status);
  const auto second = std::from_chars(begin + space + 1, begin + line.size() - 1, written);
  if (first.ec != std::errc{} || first.ptr != begin + space || second.ec != std::errc{} ||
      second.ptr != begin + line.size() - 1)
    return 503;
  timespec now{};
  if (clock_gettime(CLOCK_REALTIME, &now) != 0) return 503;
  const int64_t now_ms = static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
  return status == 200 && now_ms >= written && now_ms - written <= kHealthFreshMs ? 200 : 503;
}
bool RegisterReleaseRoutes(http::HttpRouter& router, std::string_view directory, const char* metrics_token) {
  observation_token.fill(0);
  if (metrics_token && std::strlen(metrics_token) <= kMetricsTokenMaxBytes)
    std::memcpy(observation_token.data(), metrics_token, std::strlen(metrics_token));
  if (directory.empty() || directory.front() != '/' || directory.find('\0') != std::string_view::npos ||
      directory.size() >= release_directory.size())
    return false;
  std::memcpy(release_directory.data(), directory.data(), directory.size());
  release_directory[directory.size()] = '\0';
  cached_second = -1;
  return router.Add("GET", "/dashboard/host", HandleObservations) &&
         router.Add("GET", "/dashboard/vpn", HandleObservations) &&
         router.Add("GET", "/observations.json", HandleObservations) && router.Add("GET", "/releases", HandlePage) &&
         router.Add("GET", "/releasesz", HandleSnapshot) && router.Add("GET", "/releasesz/history", HandleSnapshot) &&
         router.Add("GET", "/health", HandleHealth) && router.Add("GET", "/health.json", HandleHealth) &&
         router.Add("GET", "/node.json", HandleNodeReport) && router.Add("GET", "/firewall", HandleFirewall) &&
         router.Add("GET", "/firewall.json", HandleFirewall) &&
         router.Add("GET", "/firewall-kernel.json", HandleFirewall) && router.Add("GET", "/cache", HandleCache) &&
         router.Add("GET", "/sandbox.json", HandleSandboxHost);
}
}  // namespace fortis::operations
