#include <arpa/inet.h>

#include <array>
#include <charconv>
#include <sstream>
#include <stdexcept>

#include "bounded_json.h"
#include "registration.h"
#include "observation_limits.h"

namespace registration {
namespace {
using namespace fortis::codec;
void Require(bool ok) {
  if (!ok) throw std::runtime_error("invalid registration facts");
}
template <class T>
bool Integer(string_view v, T& n) {
  if (v.empty() || (v.size() > 1 && v.front() == '0')) return false;
  auto end = v.data() + v.size();
  auto r = std::from_chars(v.data(), end, n);
  return r.ec == std::errc{} && r.ptr == end;
}
using Version = std::array<uint16_t, 3>;
std::optional<Version> ParseVersion(string_view s) {
  Version parts{};
  for (size_t i = 0; i < 3; ++i) {
    auto dot = s.find('.');
    if ((i == 2) != (dot == s.npos) || !Integer(s.substr(0, dot), parts[i]))
      return {};
    if (i < 2) s.remove_prefix(dot + 1);
  }
  return parts;
}
string_view Field(string_view data, string_view name) {
  while (!data.empty()) {
    auto end = data.find('\n');
    auto line = data.substr(0, end);
    if (line.starts_with(name)) {
      line.remove_prefix(name.size());
      if (line.starts_with('v')) line.remove_prefix(1);
      return line;
    }
    if (end == data.npos) break;
    data.remove_prefix(end + 1);
  }
  return {};
}
class Object {
  BoundedJsonDocument doc;
  BoundedJsonToken tokens[32]{};

 public:
  Object(string_view input, size_t fields, bool health = false) {
    BoundedJsonError error;
    Require(doc.Parse(reinterpret_cast<const unsigned char*>(input.data()),
                      input.size(), tokens, 32, &error) &&
            tokens[doc.root()].type == BoundedJsonType::kObject);
    if (health) {
      if (has("probeRttMs")) fields += 2;
      if (has("connectedClients")) ++fields;
    }
    Require(doc.token_count() == 1 + fields * 2);
  }
  bool has(const char* key) const {
    return doc.token(doc.FindObjectValue(doc.root(), key)) != nullptr;
  }
  string Text(const char* key) const {
    char out[128];
    size_t n = 0;
    Require(doc.DecodeString(doc.FindObjectValue(doc.root(), key), out,
                             sizeof out, &n));
    return {out, n};
  }
  bool True(const char* key) const {
    auto t = doc.token(doc.FindObjectValue(doc.root(), key));
    return t && t->type == BoundedJsonType::kTrue;
  }
  int64_t Count(const char* key) const {
    auto t = doc.token(doc.FindObjectValue(doc.root(), key));
    int64_t n = 0;
    Require(t && t->type == BoundedJsonType::kNumber &&
            Integer(string_view(
                        reinterpret_cast<const char*>(doc.input() + t->start),
                        t->length),
                    n) &&
            n >= 0);
    return n;
  }
};
struct Health {
  int64_t checked = 0, available = 0, latency = 0, lost = 0, connected = -1;
};
Health Evidence(string_view raw, int slots, int64_t now) {
  try {
    Object o(raw, 6, true);
    auto connected = o.has("connectedClients") ? o.Count("connectedClients") : -1;
    // A 32-listener gateway may multiplex app clients onto extra local routes.
    Require(connected <= (slots == 32 ? 255 : slots));
    int64_t latency = 0, lost = 0;
    if (o.has("probeRttMs")) {
      latency = o.Count("probeRttMs");
      lost = o.Count("probeLost");
      Require(latency >= 1 && latency <= 500 && lost <= 3 &&
              (lost != 3 || latency == 500));
    }
    auto checked = o.Count("checkedAt"), available = o.Count("availableSlots");
    if (checked > now - 20 && checked <= now && available <= slots &&
        o.True("gateway") && o.True("forwarding") && o.True("dns") &&
        o.True("exit"))
      return {checked, available, latency, lost, connected};
  } catch (const std::runtime_error&) {
  }
  return {};
}
// Only emit strings requiring no JSON escapes. The directory additionally
// checks Unicode categories before accepting a report.
bool Text(string_view s, size_t max = 96) {
  if (s.empty() || s.size() > max || s.front() == ' ' || s.back() == ' ')
    return false;
  for (unsigned char c : s)
    if (c < 128 && !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') ||
                     string_view(" .,'()@+/_:-").find(c) != s.npos))
      return false;
  return s.find("\xe2\x80\xa8") == s.npos && s.find("\xe2\x80\xa9") == s.npos;
}
bool Public(const string& ip) {
  in_addr a{};
  if (inet_pton(AF_INET, ip.c_str(), &a) != 1) return false;
  auto x = ntohl(a.s_addr);
  return (x >> 24) != 0 && (x >> 24) != 10 && (x >> 24) != 127 &&
         (x >> 16) != 0xa9fe && (x >> 12) != 0xac1 && (x >> 16) != 0xc0a8 &&
         (x >> 22) != 0x191 && x < 0xe0000000;
}
}  // namespace
bool Supported(string_view version) {
  auto v = ParseVersion(version), floor = ParseVersion(minimumVPNOS);
  return v && floor && *v >= *floor;
}
bool Hex(string_view v, size_t n) {
  return v.size() == n && v.find_first_not_of("0123456789abcdef") == v.npos;
}
Times Cpu(string_view line) {
  std::istringstream in{string(line)};
  string field;
  if (!(in >> field) || field != "cpu") return {};
  Times result;
  for (int i = 0; i < 8; ++i) {
    uint64_t n = 0;
    if (!(in >> field) || !Integer(field, n) || n > UINT64_MAX - result.total)
      return {};
    result.total += n;
    if (i == 3 || i == 4) result.idle += n;
  }
  return result;
}
std::optional<int> Load(Times a, Times b) {
  if (!a.total || b.total <= a.total || b.idle < a.idle) return {};
  auto total = b.total - a.total, idle = b.idle - a.idle;
  if (idle > total) return {};
  return static_cast<int>(100.0 * (total - idle) / total + 0.5);
}
// These fields are optional. A broken metrics producer must not suppress
// a valid registration or make a stale sample appear current.
static string Observation(const string& text, int64_t now) {
  std::istringstream input(text);
  int64_t tick = 0;
  if (!(input >> tick) || tick > now || tick <= now - 20) return {};
  constexpr auto& bounds = observation_limits;
  string result;
  std::array<int64_t, std::size(bounds)> fields{};
  size_t index = 0;
  for (auto bound : bounds) {
    if (index == 28 && (input >> std::ws).eof()) break;
    int64_t v = 0;
    if (!(input >> v) || v < -1 || v > bound) return {};
    fields[index++] = v;
    if (result.empty() && v != now - now % 300 - 300) return {};
    if (!result.empty()) result += ',';
    result += std::to_string(v);
  }
  string extra;
  if (input >> extra) return {};
  // Match the directory's cross-field checks. A broken optional report
  // must not invalidate the independently measured service registration.
  if (index > 28 && (fields[30] > fields[31] || fields[31] > fields[19] * 5 || fields[32] > fields[19] * 5)) return {};
  const auto bursts = fields[20], misses = fields[21];
  if (fields[19] < 1 || bursts > fields[19] || ((bursts == -1) != (misses == -1)) ||
      (bursts >= 0 && misses > 3 * bursts))
    return {};
  return ",\"hostMetrics\":[" + result + "]";
}

Report Compose(const Facts& f, string_view did, string_view epoch, int64_t now, std::optional<int> cpu) {
  Object conf(f.config, 4);
  auto id = conf.Text("id"), city = conf.Text("city"),
       region = conf.Text("region"), country = conf.Text("country");
  Require(id.size() >= 2 && id.size() <= 32 && id.front() >= 'a' &&
          id.front() <= 'z' &&
          id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") ==
              id.npos);
  Require(country.size() == 2 &&
          country.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") ==
              country.npos &&
          Text(city, 60) && Text(region));
  constexpr string_view prefix = "did:fortis:pq2:";
  Require(did.starts_with(prefix) && Hex(did.substr(prefix.size()), 128) &&
          Hex(epoch, 32) && now > 20 && (!cpu || (*cpu >= 0 && *cpu <= 100)));
  auto os = Field(f.image, "orchestrator="),
       node = Field(f.manifest, "version=");
  auto v = ParseVersion(node);
  Require(f.driver && f.image.starts_with("image=fortis-node-os\n") &&
          Supported(os) && v && *v != Version{});
  std::istringstream gw(f.gateway);
  string mode, ip, peer;
  Require((gw >> mode >> ip) && (mode == "paid-exit" || mode == "token-exit") && Public(ip));
  int slots = 0;
  while (gw >> peer) ++slots;
  Require(slots > 0 && slots <= 32);
  const auto& h = f.hardware;
  Require((h.architecture == "amd64" || h.architecture == "arm64") && h.cpus &&
          h.cpus <= 65536 && h.memory && h.memory < (1ULL << 42) && h.storage &&
          h.storage < (1ULL << 52));
  Require(!f.kernel.empty() && f.kernel.size() <= 80 &&
          f.kernel.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNO"
                                     "PQRSTUVWXYZ0123456789._+-") ==
              f.kernel.npos);
  const auto health = Evidence(f.health, slots, now);
  std::ostringstream out;
  out << R"({"version":1,"audience":"https://vpn.fortisnet.io/api/nodes/register","epoch":")"
      << epoch << R"(","id":")" << id << R"(","ipv4":")" << ip
      << R"(","issuedAt":)" << now << R"(,"node":{"did":")" << did
      << R"(","osVersion":")" << os << R"(","nodeVersion":")" << node
      << R"(","kernel":")" << f.kernel << R"(","country":")" << country
      << R"(","region":")" << region << R"(","city":")" << city
      << R"(","hardware":{"architecture":")" << h.architecture
      << R"(","cpuModel":")" << (Text(h.model) ? h.model : h.architecture)
      << R"(","logicalCPUs":)" << h.cpus << R"(,"memoryMiB":)" << h.memory
      << R"(,"storageMiB":)" << h.storage << R"(}},"cpuPercent":)"
      << (cpu ? std::to_string(*cpu) : "null")
      << R"(,"service":{"type":"vpn","protocol":"FortisWire","firstPort":41202,"slots":)"
      << slots << R"(,"availableSlots":)" << health.available
      << R"(,"checkedAt":)" << health.checked << R"(,"ready":)"
      << (health.checked ? "true" : "false");
  if (health.latency)
    out << R"(,"probeRttMs":)" << health.latency << R"(,"probeLost":)"
        << health.lost;
  if (health.connected >= 0) out << R"(,"connectedClients":)" << health.connected;
  auto extra = Observation(f.observation, now);
  if (out.view().size() + extra.size() + 2 <= 2048) out << extra;
  out << "}}";
  Require(out.view().size() <= 2048);
  // Signing and publishing an older sample does not make it newer. Aim
  // to refresh before age 16, leaving four seconds for network latency.
  // Limit a stalled producer to one attempt every five seconds.
  const int age = health.checked ? static_cast<int>(now - health.checked) : 0;
  const int refresh = age <= 6 ? 10 : age >= 11 ? 5 : 16 - age;
  return {out.str(), health.checked != 0, refresh};
}
}  // namespace registration
