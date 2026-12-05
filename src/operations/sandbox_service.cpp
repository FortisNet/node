#include "sandbox_service.h"

#include "device_auth.h"
#include "log.h"
#include "ownership.h"
#include "query_string.h"
#include "sandbox_app.h"
#include "sandbox_socket.h"
#include "threading.h"
#include "token_json.h"

#include <mbedtls/sha256.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <optional>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace fortis::operations {
namespace sandbox {
namespace {
constexpr std::string_view kTypes[] = {"application/json", "text/html",       "text/plain", "text/css",
                                       "text/javascript",  "application/xml", "image/png",  "image/jpeg",
                                       "image/svg+xml",    "image/gif",       "image/webp", "application/pdf"};
// The same types as the node sends them. Text is always UTF-8.
constexpr const char* kSent[] = {"application/json",
                                 "text/html; charset=utf-8",
                                 "text/plain; charset=utf-8",
                                 "text/css; charset=utf-8",
                                 "text/javascript; charset=utf-8",
                                 "application/xml",
                                 "image/png",
                                 "image/jpeg",
                                 "image/svg+xml",
                                 "image/gif",
                                 "image/webp",
                                 "application/pdf"};

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool SameWord(std::string_view a, std::string_view b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return Lower(x) == Lower(y); });
}

std::string_view Trimmed(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
  return value;
}
}  // namespace

bool Name(std::string_view value, size_t limit) {
  return !value.empty() && value.size() <= limit && value.front() >= 'a' && value.front() <= 'z' &&
         std::all_of(value.begin(), value.end(),
                     [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

std::string JobId(std::string_view sandbox, std::string_view app, uint64_t attempt_id) {
  const auto text = std::string(sandbox) + '/' + std::string(app) + '/' + std::to_string(attempt_id);
  std::array<unsigned char, 32> hash{};
  (void)mbedtls_sha256(reinterpret_cast<const unsigned char*>(text.data()), text.size(), hash.data(), 0);
  // A letter first, as a job ID must begin; then 160 bits of the hash.
  std::string out = "a";
  out.reserve(41);
  for (size_t i = 0; i < 20; ++i) {
    out += "0123456789abcdef"[hash[i] >> 4];
    out += "0123456789abcdef"[hash[i] & 15];
  }
  return out;
}

bool ParseAppAnswer(std::string_view raw, AppAnswer* out) {
  const auto end = raw.find("\r\n\r\n");
  if (!out || end == std::string_view::npos || end > 16 * 1024) return false;
  std::string_view head = raw.substr(0, end);
  const std::string_view body = raw.substr(end + 4);
  const auto line_end = head.find("\r\n");
  const std::string_view status_line = head.substr(0, line_end);
  // "HTTP/1.1 200" and anything after it.
  if (status_line.size() < 12 || (status_line.substr(0, 9) != "HTTP/1.1 " && status_line.substr(0, 9) != "HTTP/1.0 "))
    return false;
  int status = 0;
  const auto parsed = std::from_chars(status_line.data() + 9, status_line.data() + 12, status);
  if (parsed.ec != std::errc{} || parsed.ptr != status_line.data() + 12 || status < 200 || status > 599 ||
      (status_line.size() > 12 && status_line[12] != ' '))
    return false;
  AppAnswer answer;
  answer.status = status;
  bool sized = false;
  head = line_end == std::string_view::npos ? std::string_view() : head.substr(line_end + 2);
  while (!head.empty()) {
    const auto next = head.find("\r\n");
    const std::string_view line = head.substr(0, next);
    head = next == std::string_view::npos ? std::string_view() : head.substr(next + 2);
    const auto colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    const std::string_view name = line.substr(0, colon), value = Trimmed(line.substr(colon + 1));
    if (std::any_of(line.begin(), line.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 && c != '\t'; }))
      return false;
    if (SameWord(name, "transfer-encoding")) return false;
    if (SameWord(name, "content-length")) {
      size_t length = 0;
      const auto number = std::from_chars(value.data(), value.data() + value.size(), length);
      if (sized || number.ec != std::errc{} || number.ptr != value.data() + value.size() || length != body.size())
        return false;
      sized = true;
    } else if (SameWord(name, "content-type")) {
      const std::string_view type = Trimmed(value.substr(0, value.find(';')));
      for (size_t i = 0; i < std::size(kTypes); ++i)
        if (SameWord(type, kTypes[i])) answer.content_type = kSent[i];
    } else if (SameWord(name, "location")) {
      // Only a place in the same application: a path, or relative to the request.
      if (!value.empty() && value.size() <= 150 && value.find("//") == std::string_view::npos &&
          value.find(':') == std::string_view::npos && value.find('\\') == std::string_view::npos)
        answer.location = std::string(value);
    }
  }
  answer.body = std::string(body);
  *out = std::move(answer);
  return true;
}
}  // namespace sandbox

namespace {
namespace wire = codec::sandbox;
using sandbox::Name;

constexpr size_t kWorkers = 4;
constexpr size_t kJobs = 8;
constexpr uint32_t kHandoffTimeoutMs = 30000;
constexpr size_t kMaxApplications = 4;
constexpr size_t kMutationLocks = 32;
constexpr char kRetirementPrefix[] = "sandbox/retire/v1/";
constexpr size_t kProgramBytes = 512 * 1024;
constexpr size_t kAnswerBytes = 512 * 1024 + 16 * 1024;
constexpr int kCallSeconds = 10;
constexpr uint64_t kMinSeconds = 60, kMaxSeconds = 86400;
// An answer from an application is shown as data, never as one of the node's
// own pages: in a browser it gets an origin of its own, so its scripts cannot
// act as the node. (The server already forbids guessing types on every answer.)
constexpr char kIsolation[] = "Content-Security-Policy: sandbox\r\n";
constexpr char kJson[] = "application/json";

class UnixJobBroker final : public sandbox::JobBroker {
 public:
  explicit UnixJobBroker(std::string_view socket) : socket_(socket) {}

  sandbox::Reply Request(wire::Operation operation, std::string_view payload) override {
    return sandbox::Request(socket_, operation, payload);
  }

 private:
  std::string_view socket_;
};

std::string Hex(const unsigned char* bytes, size_t size) {
  std::string out;
  out.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out += "0123456789abcdef"[bytes[i] >> 4];
    out += "0123456789abcdef"[bytes[i] & 15];
  }
  return out;
}

std::string Sha256Hex(std::string_view bytes) {
  std::array<unsigned char, 32> hash{};
  (void)mbedtls_sha256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), hash.data(), 0);
  return Hex(hash.data(), hash.size());
}

/// Equal, in time that depends only on the lengths.
bool SameSecret(std::string_view a, std::string_view b) {
  unsigned difference = a.size() == b.size() ? 0U : 1U;
  for (size_t i = 0; i < a.size(); ++i)
    difference |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i % (b.empty() ? 1 : b.size())]);
  return difference == 0 && !b.empty();
}

std::string Bearer(const char* authorization) {
  const std::string_view value = authorization ? authorization : "";
  return value.size() > 7 && value.size() <= 7 + 128 && value.substr(0, 7) == "Bearer " ? std::string(value.substr(7))
                                                                                        : std::string();
}

std::string Quoted(std::string_view value) {
  std::string out = "\"";
  out.reserve(value.size() + 2);
  for (const unsigned char c : value) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c >= 0x20 && c < 0x7f) out += static_cast<char>(c);
  }
  return out + '"';
}

/// Printable ASCII without what a stored record uses as separators, cut to `limit`.
std::string Plain(std::string_view value, size_t limit) {
  std::string out;
  out.reserve(std::min(value.size(), limit));
  for (const char c : value)
    if (out.size() < limit && c >= 0x20 && c < 0x7f && c != '=') out += c;
  return out;
}

/// A stored record is lines of `key=value`.
std::string Field(std::string_view record, std::string_view key) {
  while (!record.empty()) {
    const auto end = record.find('\n');
    const std::string_view line = record.substr(0, end);
    if (line.size() > key.size() && line.substr(0, key.size()) == key && line[key.size()] == '=')
      return std::string(line.substr(key.size() + 1));
    record = end == std::string_view::npos ? std::string_view() : record.substr(end + 1);
  }
  return {};
}

uint64_t Number(std::string_view text) {
  uint64_t value = 0;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() ? value : 0;
}

std::string QueryValue(const char* target, const char* name, size_t limit) {
  const auto query = http::query_string::Query::FromTarget(target);
  http::query_string::Component component;
  if (!query.Valid() || !query.First(name, &component)) return {};
  std::string out(limit, '\0');
  const size_t length = component.Decode(out.data(), out.size());
  if (length == SIZE_MAX || length > limit) return {};
  out.resize(length);
  return out;
}

const char* Reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 303: return "See Other";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 410: return "Gone";
    case 413: return "Payload Too Large";
    case 422: return "Unprocessable Content";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return status < 300 ? "OK" : status < 400 ? "Redirect" : status < 500 ? "Client Error" : "Server Error";
  }
}

/// What a worker answers with.
struct Answer {
  int status = 500;
  const char* content_type = kJson;
  std::string body;
  std::string location;
  bool from_application = false;
};

Answer Refusal(int status, const char* code) {
  return {status, kJson, std::string("{\"error\":\"") + code + "\"}", {}, false};
}

std::string State(std::string_view record) {
  const auto at = record.find("\"state\":\"");
  if (at == std::string_view::npos) return "unknown";
  const auto begin = at + 9, end = record.find('"', begin);
  return end == std::string_view::npos ? "unknown" : std::string(record.substr(begin, end - begin));
}

bool Running(std::string_view state) { return state == "starting" || state == "running"; }
}  // namespace

struct SandboxService::Impl {
  enum class Kind : uint8_t { kCreate, kPage, kPut, kDelete, kCall };
  struct Job {
    bool used = false;
    Kind kind = Kind::kPage;
    uint64_t token = 0;
    std::string sandbox, app, method, target, body, bearer;
    bool json_body = false;
  };

  Impl(const SandboxServiceConfig& settings, SandboxServiceDeps deps)
      : config(settings), unix_broker(config.socket), broker(deps.broker ? *deps.broker : unix_broker),
        clock(deps.clock), kv(&deps.kv),
        app_listening(deps.app_listening ? deps.app_listening : sandbox::AppListening) {}

  SandboxServiceConfig config;
  UnixJobBroker unix_broker;
  sandbox::JobBroker& broker;
  base::Clock& clock;
  storage::KvStore* kv;
  decltype(SandboxServiceDeps::app_listening) app_listening;
  http::HttpResponseHandoff* handoff = nullptr;
  base::Mutex mutex;
  // A sandbox's app limit and its broker/KV transitions share one lock.
  // A bounded striped table avoids allocating locks for client-supplied IDs.
  base::Mutex mutation_locks[kMutationLocks];
  base::ConditionVariable changed;
  base::Thread workers[kWorkers];
  size_t started_workers = 0;
  bool stopping = false;
  Job jobs[kJobs]{};
  Job* queue[kJobs]{};
  size_t queue_head = 0, queue_count = 0;

  // ---- storage ---------------------------------------------------------------

  static std::string BoxKey(std::string_view sandbox) { return "sandbox/box/v1/" + std::string(sandbox); }
  static std::string AppPrefix(std::string_view sandbox) { return "sandbox/app/v1/" + std::string(sandbox) + '/'; }
  static std::string RetirementKey(std::string_view sandbox, std::string_view app) {
    return kRetirementPrefix + std::string(sandbox) + '/' + std::string(app);
  }
  base::Mutex& MutationLock(std::string_view sandbox) {
    return mutation_locks[std::hash<std::string_view>{}(sandbox) % kMutationLocks];
  }

  std::optional<std::string> Load(const std::string& key, bool* readable = nullptr) const {
    std::string value(2048, '\0');
    size_t size = 0;
    const auto status = kv->GetStatus(key.c_str(), clock.NowMs(), value.data(), value.size(), &size);
    const bool found = status == storage::KvReadStatus::Found && size <= value.size();
    if (readable) *readable = found || status == storage::KvReadStatus::Missing;
    if (!found) return std::nullopt;
    value.resize(size);
    return value;
  }
  bool Save(const std::string& key, const std::string& value) const {
    const storage::KvMutation mutation{key.c_str(), value.data(), static_cast<uint32_t>(value.size()), 0, false};
    return kv->Write(&mutation, 1);
  }
  bool Erase(const std::string& key) const {
    const storage::KvMutation mutation{key.c_str(), nullptr, 0, 0, true};
    return kv->Write(&mutation, 1);
  }
  /// The applications of a sandbox: (ID, record).
  std::optional<std::vector<std::pair<std::string, std::string>>> Applications(std::string_view sandbox) const {
    std::vector<std::pair<std::string, std::string>> found;
    found.reserve(kMaxApplications);
    const auto prefix = AppPrefix(sandbox);
    if (!kv->Scan(prefix.c_str(), nullptr, kMaxApplications + 1, clock.NowMs(),
                   [&](const char* key, const void* value, size_t size) {
                     if (found.size() <= kMaxApplications)
                       found.emplace_back(std::string(key).substr(prefix.size()),
                                          std::string(static_cast<const char*>(value), size));
                     return true;
                   })) return std::nullopt;
    return found;
  }

  // ---- the broker --------------------------------------------------------------

  /// One request to the broker; nullopt when it cannot be reached.
  std::optional<sandbox::Reply> Broker(wire::Operation operation, std::string_view payload) const {
    try {
      return broker.Request(operation, payload);
    } catch (const std::exception& error) {
      base::LogWarn("sandbox", "sandbox: broker unavailable (%s)", error.what());
      return std::nullopt;
    }
  }
  /// Stop a job, wait a moment for it to end, and delete its record on the host.
  bool Retire(const std::string& job) const {
    auto reply = Broker(wire::Operation::Stop, job);
    for (unsigned attempt = 0;
         reply && reply->code == wire::ReplyCode::Ok && Running(State(reply->payload)) && attempt < 40; ++attempt) {
      clock.SleepMs(100);
      reply = Broker(wire::Operation::Status, job);
    }
    if (!reply) return false;
    if (reply->code == wire::ReplyCode::NotFound) return true;
    if (reply->code != wire::ReplyCode::Ok || Running(State(reply->payload))) return false;
    reply = Broker(wire::Operation::Remove, job);
    return reply && (reply->code == wire::ReplyCode::Ok || reply->code == wire::ReplyCode::NotFound);
  }
  std::string SpoolPath(const std::string& job) const { return std::string(config.spool) + '/' + job; }

  bool ClearRetirement(const std::string& key, const std::string& job) const {
    if (unlink(SpoolPath(job).c_str()) != 0 && errno != ENOENT) return false;
    return Erase(key);
  }

  // The journal always names a job that must not be serving. Before a swap
  // it names the candidate, and the atomic swap replaces it with the old job.
  // A read error leaves the intent intact, including after ambiguous commits.
  bool FinishRetirement(const std::string& key, const std::string& app_key) const {
    bool readable = false;
    const auto pending = Load(key, &readable);
    if (!pending) return readable;
    const auto active = Load(app_key, &readable);
    if (!readable || !Name(*pending, wire::kIdLimit) || (active && Field(*active, "job") == *pending))
      return false;
    return Retire(*pending) && ClearRetirement(key, *pending);
  }

  bool CommitApplication(const std::string& app_key, const std::string& record,
                         const std::string& retire_key, const std::string& retire_job) const {
    const storage::KvMutation mutations[] = {
        {app_key.c_str(), record.empty() ? nullptr : record.data(), static_cast<uint32_t>(record.size()), 0, record.empty()},
        {retire_key.c_str(), retire_job.empty() ? nullptr : retire_job.data(), static_cast<uint32_t>(retire_job.size()), 0,
         retire_job.empty()},
    };
    return kv->Write(mutations, 2);
  }

  std::string AppEndpoints() const {
    const auto slash = std::string_view(config.socket).rfind('/');
    return std::string(config.socket, slash) + '/' + std::string(sandbox::kEndpointDirectory);
  }

  bool WaitForReplacement(const std::string& job, std::string& state) const {
    const auto endpoints = AppEndpoints();
    const uint64_t started_at = clock.MonotonicMs();
    for (unsigned attempt = 0; attempt < 40 && Running(state) && clock.MonotonicMs() - started_at < 4000;
         ++attempt) {
      if (state == "running" &&
          app_listening(endpoints, job, std::chrono::steady_clock::now() + std::chrono::milliseconds(100)))
        return true;
      clock.SleepMs(100);
      const auto status = Broker(wire::Operation::Status, job);
      if (!status || status->code != wire::ReplyCode::Ok) return false;
      state = State(status->payload);
    }
    return false;
  }
  /// Leave a program in the spool for the broker, named after its job.
  bool Spool(const std::string& job, std::string_view program) const {
    const auto path = SpoolPath(job);
    (void)unlink(path.c_str());
    const base::FileDescriptor file(open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (file.get() < 0) return false;
    size_t done = 0;
    while (done < program.size()) {
      const ssize_t count = write(file.get(), program.data() + done, program.size() - done);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) return false;
      done += static_cast<size_t>(count);
    }
    return fsync(file.get()) == 0;
  }

  // ---- what a worker does ----------------------------------------------------------

  /// The sandbox's record if it exists; `owner` says whether the request carries its owner's token.
  std::optional<std::string> Box(const Job& job, bool* owner) const {
    auto record = Load(BoxKey(job.sandbox));
    if (record && owner) *owner = !job.bearer.empty() && SameSecret(Sha256Hex(job.bearer), Field(*record, "token"));
    return record;
  }

  Answer Create(const Job& job) const {
    if (!config.grant_token[0]) return Refusal(403, "SANDBOX_GRANTS_DISABLED");
    if (!SameSecret(job.bearer, config.grant_token)) return Refusal(401, "SANDBOX_GRANT_REQUIRED");
    std::array<uint8_t, 2048> memory{};
    codec::tj::Arena arena{memory.data(), memory.size()};
    const auto* body = codec::tj::Parse(arena, reinterpret_cast<const uint8_t*>(job.body.data()), job.body.size());
    const auto* owner = codec::tj::Get(body, "owner");
    const auto* seconds = codec::tj::Get(body, "seconds");
    if (!job.json_body || !codec::tj::IsObject(body) || !codec::tj::IsString(owner) || !codec::tj::IsNumber(seconds))
      return Refusal(400, "INVALID_SANDBOX_REQUEST");
    const auto label = Plain({owner->text, owner->length}, 64);
    if (label.empty() || label.size() != owner->length || seconds->number < static_cast<double>(kMinSeconds) ||
        seconds->number > static_cast<double>(kMaxSeconds))
      return Refusal(400, "INVALID_SANDBOX_REQUEST");
    std::array<unsigned char, 42> random{};
    if (!auth::SecureRandomBytes(random.data(), random.size())) return Refusal(503, "SANDBOX_UNAVAILABLE");
    const auto id = "s-" + Hex(random.data(), 10);
    const auto token = Hex(random.data() + 10, 32);
    const int64_t now = clock.NowMs();
    const int64_t until = now + static_cast<int64_t>(seconds->number) * 1000;
    if (!Save(BoxKey(id), "owner=" + label + "\ntoken=" + Sha256Hex(token) + "\ncreated=" + std::to_string(now) +
                              "\npaidUntil=" + std::to_string(until) + "\n"))
      return Refusal(503, "SANDBOX_UNAVAILABLE");
    return {201,
            kJson,
            "{\"sandbox\":" + Quoted(id) + ",\"ownerToken\":" + Quoted(token) + ",\"owner\":" + Quoted(label) +
                ",\"paidUntilMs\":" + std::to_string(until) + ",\"url\":" + Quoted("/sandbox/" + id) + "}",
            {},
            false};
  }

  Answer Page(const Job& job) const {
    const auto box = Box(job, nullptr);
    if (!box) return Refusal(404, "NO_SUCH_SANDBOX");
    const auto apps = Applications(job.sandbox);
    if (!apps) return Refusal(503, "SANDBOX_UNAVAILABLE");
    std::string list;
    for (const auto& [id, record] : *apps) {
      const auto status = Broker(wire::Operation::Status, Field(record, "job"));
      if (!list.empty()) list += ',';
      list += "{\"id\":" + Quoted(id) + ",\"state\":" +
              Quoted(status && status->code == wire::ReplyCode::Ok ? State(status->payload) : "unknown") +
              ",\"url\":" + Quoted("/sandbox/" + job.sandbox + '/' + id + '/') +
              ",\"access\":" + Quoted(Field(record, "access")) + ",\"image\":" + Quoted(Field(record, "image")) +
              ",\"title\":" + Quoted(Field(record, "title")) + ",\"sha256\":" + Quoted(Field(record, "sha256")) + "}";
    }
    return {200,
            kJson,
            "{\"sandbox\":" + Quoted(job.sandbox) + ",\"owner\":" + Quoted(Field(*box, "owner")) +
                ",\"paidUntilMs\":" + Field(*box, "paidUntil") + ",\"expired\":" +
                (static_cast<int64_t>(Number(Field(*box, "paidUntil"))) <= clock.NowMs() ? "true" : "false") +
                ",\"applications\":[" + list + "]}",
            {},
            false};
  }

  Answer Put(const Job& job) {
    bool owner = false;
    const auto box = Box(job, &owner);
    if (!box) return Refusal(404, "NO_SUCH_SANDBOX");
    if (!owner) return Refusal(401, "SANDBOX_OWNER_REQUIRED");
    base::LockGuard mutation(MutationLock(job.sandbox));
    if (!mutation.locked()) return Refusal(503, "SANDBOX_UNAVAILABLE");
    const int64_t left = (static_cast<int64_t>(Number(Field(*box, "paidUntil"))) - clock.NowMs()) / 1000;
    if (left < 1) return Refusal(410, "SANDBOX_EXPIRED");
    if (job.body.empty() || job.body.size() > kProgramBytes) return Refusal(400, "INVALID_PROGRAM");
    auto image = QueryValue(job.target.c_str(), "image", 48);
    if (image.empty()) image = "python-v1";
    auto access = QueryValue(job.target.c_str(), "access", 16);
    if (access.empty()) access = "public";
    if (!Name(image, 48) || (access != "public" && access != "owner"))
      return Refusal(400, "INVALID_APPLICATION_SETTINGS");
    const auto title = Plain(QueryValue(job.target.c_str(), "title", 120), 120);
    const auto key = AppPrefix(job.sandbox) + job.app;
    const auto retire_key = RetirementKey(job.sandbox, job.app);
    if (!FinishRetirement(retire_key, key)) return Refusal(503, "SANDBOX_UNAVAILABLE");
    bool readable = false;
    const auto existing = Load(key, &readable);
    if (!readable) return Refusal(503, "SANDBOX_UNAVAILABLE");
    if (!existing) {
      const auto apps = Applications(job.sandbox);
      if (!apps) return Refusal(503, "SANDBOX_UNAVAILABLE");
      if (apps->size() >= kMaxApplications) return Refusal(409, "TOO_MANY_APPLICATIONS");
    }
    const std::string previous = existing ? Field(*existing, "job") : std::string{};
    if (existing && !Name(previous, wire::kIdLimit)) return Refusal(503, "SANDBOX_UNAVAILABLE");
    const uint64_t generation = existing ? Number(Field(*existing, "generation")) + 1 : 1;
    // A new host ID for each attempt avoids reusing runtime state left by a
    // failed candidate, even when the broker has removed its durable record.
    uint64_t attempt_id = 0;
    if (!auth::SecureRandomBytes(reinterpret_cast<uint8_t*>(&attempt_id), sizeof(attempt_id)))
      return Refusal(503, "SANDBOX_UNAVAILABLE");
    const auto name = sandbox::JobId(job.sandbox, job.app, attempt_id);
    const auto hash = Sha256Hex(job.body);
    if (name == previous || !Save(retire_key, name)) return Refusal(503, "SANDBOX_UNAVAILABLE");
    if (!Spool(name, job.body)) {
      (void)ClearRetirement(retire_key, name);
      return Refusal(503, "SANDBOX_UNAVAILABLE");
    }
    // The smallest tier. The job's time limit is what is left of the sandbox's paid time.
    // The limit on processes counts gVisor's own threads too: 32 is too few for it to start.
    const bool python = image.starts_with("python");
    const auto spec = "{\"schemaVersion\":2,\"id\":" + Quoted(name) + ",\"image\":" + Quoted(image) +
                      ",\"args\":" + (python ? "[\"/usr/bin/python3\",\"/bundle\"]" : "[\"/bundle\"]") +
                      ",\"cpuLimitMillicores\":200,\"memoryLimitMiB\":128,\"maxProcesses\":64,\"timeoutSeconds\":" +
                      std::to_string(std::min<int64_t>(left, 3600)) +
                      ",\"scratchLimitMiB\":16,\"outputLimitBytes\":65536,\"bundleSha256\":" + Quoted(hash) +
                      ",\"bundleMiB\":1,\"outputMode\":\"rolling\",\"outputRateBytesPerSecond\":65536,"
                      "\"httpEndpoint\":true}";
    const auto started = Broker(wire::Operation::Start, spec);
    if (!started) {
      (void)FinishRetirement(retire_key, key);
      return Refusal(503, "SANDBOX_UNAVAILABLE");
    }
    if (started->code == wire::ReplyCode::Busy || started->code == wire::ReplyCode::BadRequest) {
      (void)ClearRetirement(retire_key, name);
      if (started->code == wire::ReplyCode::Busy) return Refusal(503, "SANDBOX_BUSY");
      return Refusal(400, "APPLICATION_NOT_STARTED");
    }
    if (started->code != wire::ReplyCode::Ok && started->code != wire::ReplyCode::Accepted) {
      (void)FinishRetirement(retire_key, key);
      return Refusal(503, "APPLICATION_NOT_STARTED");
    }
    std::string state = State(started->payload);
    if (existing && !WaitForReplacement(name, state)) {
      (void)FinishRetirement(retire_key, key);
      return Refusal(503, "APPLICATION_NOT_STARTED");
    }
    const auto record = "job=" + name + "\nsha256=" + hash + "\nimage=" + image + "\naccess=" + access +
                        "\ntitle=" + title + "\ngeneration=" + std::to_string(generation) + "\n";
    if (!CommitApplication(key, record, retire_key, previous)) {
      (void)FinishRetirement(retire_key, key);
      return Refusal(503, "SANDBOX_UNAVAILABLE");
    }
    if (existing) (void)FinishRetirement(retire_key, key);
    return {201,
            kJson,
            "{\"application\":" + Quoted(job.app) + ",\"sha256\":" + Quoted(hash) + ",\"access\":" + Quoted(access) +
                ",\"state\":" + Quoted(state) +
                ",\"url\":" + Quoted("/sandbox/" + job.sandbox + '/' + job.app + '/') + "}",
            {},
            false};
  }

  Answer Delete(const Job& job) {
    bool owner = false;
    const auto box = Box(job, &owner);
    if (!box) return Refusal(404, "NO_SUCH_SANDBOX");
    if (!owner) return Refusal(401, "SANDBOX_OWNER_REQUIRED");
    base::LockGuard mutation(MutationLock(job.sandbox));
    if (!mutation.locked()) return Refusal(503, "SANDBOX_UNAVAILABLE");
    const auto key = AppPrefix(job.sandbox) + job.app;
    const auto retire_key = RetirementKey(job.sandbox, job.app);
    if (!FinishRetirement(retire_key, key)) return Refusal(503, "SANDBOX_UNAVAILABLE");
    bool readable = false;
    const auto record = Load(key, &readable);
    if (!readable) return Refusal(503, "SANDBOX_UNAVAILABLE");
    if (!record) return Refusal(404, "NO_SUCH_APPLICATION");
    const auto previous = Field(*record, "job");
    if (!Name(previous, wire::kIdLimit) || !CommitApplication(key, {}, retire_key, previous))
      return Refusal(503, "SANDBOX_UNAVAILABLE");
    (void)FinishRetirement(retire_key, key);
    return {200, kJson, "{\"removed\":true}", {}, false};
  }

  Answer Call(const Job& job) const {
    bool owner = false;
    const auto box = Box(job, &owner);
    const auto record = box ? Load(AppPrefix(job.sandbox) + job.app) : std::nullopt;
    if (!box || !record) return Refusal(404, "NO_SUCH_APPLICATION");
    if (static_cast<int64_t>(Number(Field(*box, "paidUntil"))) <= clock.NowMs()) return Refusal(410, "SANDBOX_EXPIRED");
    if (Field(*record, "access") == "owner" && !owner) return Refusal(401, "SANDBOX_OWNER_REQUIRED");
    // The application sees its own paths: the prefix is removed and passed in a header.
    const auto prefix = "/sandbox/" + job.sandbox + '/' + job.app;
    std::string_view rest = job.target;
    size_t slashes = 0, at = 0;
    for (; at < rest.size() && rest[at] != '?'; ++at)
      if (rest[at] == '/' && ++slashes == 4) break;
    rest = rest.substr(at);
    if (std::any_of(rest.begin(), rest.end(),
                    [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7f; }))
      return Refusal(400, "INVALID_PATH");
    std::string request = job.method + ' ' + (rest.empty() || rest.front() != '/' ? "/" : "") + std::string(rest) +
                          " HTTP/1.1\r\nHost: sandbox\r\nConnection: close\r\nFortis-Prefix: " + prefix +
                          "\r\nFortis-Sandbox: " + job.sandbox + "\r\nFortis-App: " + job.app +
                          "\r\nFortis-Caller: " + (owner ? Field(*box, "owner") : std::string("anonymous")) + "\r\n";
    if (!job.body.empty() || job.method == "POST" || job.method == "PUT" || job.method == "PATCH")
      request += std::string("Content-Type: ") + (job.json_body ? kJson : "application/octet-stream") +
                 "\r\nContent-Length: " + std::to_string(job.body.size()) + "\r\n";
    request += "\r\n" + job.body;
    std::string raw;
    try {
      raw = sandbox::AppExchange(AppEndpoints(), Field(*record, "job"), request, kAnswerBytes,
                                 std::chrono::steady_clock::now() + std::chrono::seconds(kCallSeconds));
    } catch (const std::exception&) { return Refusal(502, "APPLICATION_UNAVAILABLE"); }
    sandbox::AppAnswer parsed;
    if (!sandbox::ParseAppAnswer(raw, &parsed)) return Refusal(502, "APPLICATION_ANSWER_INVALID");
    Answer answer{parsed.status, parsed.content_type, std::move(parsed.body), {}, true};
    // A path of the application becomes a path of the node again.
    if (!parsed.location.empty())
      answer.location = parsed.location.front() == '/' ? prefix + parsed.location : parsed.location;
    return answer;
  }

  void Run(Job* job) {
    base::UniqueLock lock(mutex);
    const bool shutting_down = stopping;
    lock.Unlock();
    Answer answer = Refusal(503, "SANDBOX_UNAVAILABLE");
    if (!shutting_down) {
      try {
        switch (job->kind) {
          case Kind::kCreate: answer = Create(*job); break;
          case Kind::kPage: answer = Page(*job); break;
          case Kind::kPut: answer = Put(*job); break;
          case Kind::kDelete: answer = Delete(*job); break;
          case Kind::kCall: answer = Call(*job); break;
        }
      } catch (const std::exception& error) {
        base::LogWarn("sandbox", "sandbox: request failed (%s)", error.what());
        answer = Refusal(503, "SANDBOX_UNAVAILABLE");
      }
    }
    http::HttpResponse response{answer.status, Reason(answer.status), answer.content_type,
                                reinterpret_cast<const uint8_t*>(answer.body.data()), answer.body.size()};
    response.cache_control = "no-store";
    if (answer.from_application) response.extra_headers = kIsolation;
    if (!answer.location.empty() && answer.location.size() < sizeof(response.location))
      memcpy(response.location, answer.location.c_str(), answer.location.size() + 1);
    handoff->Complete(job->token, response);
  }

  // ---- the queue -------------------------------------------------------------------

  // Retry interrupted cleanup on one existing worker. Take a small page at
  // a time and release the KV scan lock before making broker calls.
  void ReconcileRetirements(std::string& cursor) {
    constexpr size_t page_size = 8;
    std::vector<std::string> keys;
    keys.reserve(page_size);
    if (!kv->Scan(kRetirementPrefix, cursor.empty() ? nullptr : cursor.c_str(), page_size, clock.NowMs(),
                  [&](const char* key, const void*, size_t) { keys.emplace_back(key); return true; })) return;
    cursor = keys.size() == page_size ? keys.back() : std::string{};
    for (const auto& key : keys) {
      {
        base::LockGuard lock(mutex);
        if (stopping) return;
      }
      const std::string_view suffix = std::string_view(key).substr(sizeof(kRetirementPrefix) - 1);
      const size_t slash = suffix.find('/');
      if (slash == std::string_view::npos) continue;
      const auto sandbox = suffix.substr(0, slash), app = suffix.substr(slash + 1);
      if (!Name(sandbox, 24) || !Name(app, 24)) continue;
      base::UniqueLock lock(MutationLock(sandbox), base::kTryToLock);
      if (lock.locked()) (void)FinishRetirement(key, AppPrefix(sandbox) + std::string(app));
    }
  }

  static void WorkerMain(Impl* self) { self->WorkerLoop(false); }
  static void ReconcileWorkerMain(Impl* self) { self->WorkerLoop(true); }
  void WorkerLoop(bool reconcile) {
    constexpr uint64_t kReconcileIntervalMs = 30'000;
    uint64_t reconcile_at = 0;
    std::string retire_cursor;
    for (;;) {
      if (reconcile && clock.MonotonicMs() >= reconcile_at) {
        try {
          ReconcileRetirements(retire_cursor);
        } catch (const std::exception&) {
          base::LogWarn("sandbox", "sandbox: retirement reconciliation failed");
        }
        reconcile_at = clock.MonotonicMs() + kReconcileIntervalMs;
      }
      base::UniqueLock lock(mutex);
      while (!queue_count && !stopping) {
        if (!reconcile) {
          changed.WaitLocked(mutex);
        } else {
          timespec wake{};
          clock_gettime(CLOCK_REALTIME, &wake);
          ++wake.tv_sec;
          changed.WaitUntilLocked(mutex, wake);
          break;
        }
      }
      if (!queue_count) {
        if (stopping) return;
        continue;
      }
      Job* job = queue[queue_head];
      queue_head = (queue_head + 1) % kJobs;
      --queue_count;
      lock.Unlock();
      Run(job);
      lock.Lock();
      *job = Job{};
    }
  }
  Job* Take() {
    base::LockGuard lock(mutex);
    if (stopping) return nullptr;
    for (Job& candidate : jobs)
      if (!candidate.used) {
        candidate.used = true;
        return &candidate;
      }
    return nullptr;
  }
  /// Hand a request to a worker, or refuse it when none is free.
  void Enqueue(Kind kind, const http::HttpRequest& request, http::HttpReply& reply) {
    const char* sandbox = http::HttpPathParamValue(request, "sandbox");
    const char* app = http::HttpPathParamValue(request, "app");
    // IDs are checked here, before anything is looked up or forwarded.
    if ((kind != Kind::kCreate && (!sandbox || !Name(sandbox, 24))) ||
        ((kind == Kind::kPut || kind == Kind::kDelete || kind == Kind::kCall) && (!app || !Name(app, 24)))) {
      reply.Send(http::JsonResponse(404, "Not Found", "{\"error\":\"NO_SUCH_SANDBOX\"}"));
      return;
    }
    Job* job = Take();
    if (!job) {
      reply.Send(http::JsonResponse(503, "Service Unavailable", "{\"error\":\"SANDBOX_BUSY\"}"));
      return;
    }
    job->kind = kind;
    job->sandbox = sandbox ? sandbox : "";
    job->app = app ? app : "";
    job->method = request.method ? request.method : "GET";
    job->target = request.raw_target ? request.raw_target : "";
    job->body.assign(request.body ? request.body : "", request.body ? request.body_length : 0);
    job->bearer = Bearer(request.authorization);
    job->json_body = request.json_content_type;
    uint64_t token = 0;
    if (!reply.Reserve(kHandoffTimeoutMs, &token)) {
      reply.Send(http::JsonResponse(503, "Service Unavailable", "{\"error\":\"SANDBOX_BUSY\"}"));
      base::LockGuard lock(mutex);
      *job = Job{};
      return;
    }
    job->token = token;
    base::LockGuard lock(mutex);
    queue[(queue_head + queue_count) % kJobs] = job;
    ++queue_count;
    changed.Broadcast();
  }

  void HandleCreate(const http::HttpRequest& request, http::HttpReply& reply) {
    Enqueue(Kind::kCreate, request, reply);
  }
  void HandlePage(const http::HttpRequest& request, http::HttpReply& reply) { Enqueue(Kind::kPage, request, reply); }
  void HandlePut(const http::HttpRequest& request, http::HttpReply& reply) { Enqueue(Kind::kPut, request, reply); }
  void HandleDelete(const http::HttpRequest& request, http::HttpReply& reply) {
    Enqueue(Kind::kDelete, request, reply);
  }
  void HandleCall(const http::HttpRequest& request, http::HttpReply& reply) { Enqueue(Kind::kCall, request, reply); }
};

void SandboxService::ImplDeleter::operator()(Impl* impl) const { base::Delete(impl); }
SandboxService::SandboxService(Impl* impl) : impl_(impl) {}
SandboxService::SandboxService(SandboxService&&) noexcept = default;
SandboxService::~SandboxService() { Stop(); }

base::Result<SandboxService> SandboxService::Create(const SandboxServiceConfig& config, SandboxServiceDeps deps) try {
  Impl* impl = base::New<Impl>(config, deps);
  if (!impl) return base::Status(base::StatusCode::kResourceExhausted, "sandbox allocation");
  SandboxService service(impl);
  // The settings are paths the node was given; a missing broker is not an
  // error at start. Requests are refused until it is there.
  const std::string_view socket(impl->config.socket), spool(impl->config.spool);
  if (socket.size() < 2 || socket.front() != '/' || socket.rfind('/') == 0 || spool.size() < 2 || spool.front() != '/')
    return base::Status(base::StatusCode::kUnavailable, "sandbox paths");
  for (size_t i = 0; i < kWorkers; ++i) {
    if (!impl->workers[i].Start(i == 0 ? Impl::ReconcileWorkerMain : Impl::WorkerMain, impl, 512 * 1024))
      return base::Status(base::StatusCode::kUnavailable, "sandbox initialization");
    ++impl->started_workers;
  }
  return service;
} catch (const std::bad_alloc&) { return base::Status(base::StatusCode::kResourceExhausted, "sandbox allocation"); }

bool SandboxService::Register(http::HttpRouter& router, http::HttpResponseHandoff& handoff) {
  impl_->handoff = &handoff;
  // Managing sandboxes is part of the node's API.
  bool ok = router.Add<&Impl::HandleCreate>("POST", "/api/v1/sandbox/sandboxes", *impl_) &&
            router.Add<&Impl::HandlePage>("GET", "/api/v1/sandbox/sandboxes/:sandbox", *impl_) &&
            router.Add<&Impl::HandlePut>("PUT", "/api/v1/sandbox/sandboxes/:sandbox/applications/:app", *impl_) &&
            router.Add<&Impl::HandleDelete>("DELETE", "/api/v1/sandbox/sandboxes/:sandbox/applications/:app", *impl_) &&
            // The sandbox page again, at the address its applications are below.
            router.Add<&Impl::HandlePage>("GET", "/sandbox/:sandbox", *impl_);
  // At and below its own address an application is its own web server: every path and method is its.
  for (const char* method : {"GET", "POST", "PUT", "PATCH", "DELETE"})
    ok = ok && router.Add<&Impl::HandleCall>(method, "/sandbox/:sandbox/:app", *impl_) &&
         router.Add<&Impl::HandleCall>(method, "/sandbox/:sandbox/:app/*", *impl_);
  return ok;
}

void SandboxService::Stop() {
  if (!impl_) return;
  base::UniqueLock lock(impl_->mutex);
  impl_->stopping = true;
  impl_->changed.Broadcast();
  lock.Unlock();
  for (size_t i = 0; i < impl_->started_workers; ++i) impl_->workers[i].Join();
  impl_.reset();
}

}  // namespace fortis::operations
