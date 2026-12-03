// Sandbox response parsing and API behavior with a temporary KV store.
// Node OS tests the broker and gVisor together.
#include "sandbox_service.h"

#include "file_descriptor.h"
#include "sandbox_socket.h"
#include "test_support.h"
#include "unit_test_support.h"

#include <atomic>
#include <cassert>
#include <mutex>
#include <cstdio>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

using fortis::operations::sandbox::AppAnswer;
using fortis::operations::sandbox::JobId;
using fortis::operations::sandbox::Name;
using fortis::operations::sandbox::ParseAppAnswer;

namespace {
bool Refused(const std::string& raw) {
  AppAnswer answer;
  answer.status = -1;
  return !ParseAppAnswer(raw, &answer) && answer.status == -1;
}
std::string Exchange(fortis::http::HttpRouter& router, const std::string& request) {
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  fortis::base::FileDescriptor server(sockets[0]), peer(sockets[1]);
  const timeval deadline{5, 0};
  assert(setsockopt(peer.get(), SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof(deadline)) == 0);
  assert(send(peer.get(), request.data(), request.size(), 0) == static_cast<ssize_t>(request.size()));
  if (router.Dispatch(server.get())) (void)server.release();
  else server.reset();

  std::string response;
  char buffer[1024];
  ssize_t size;
  while ((size = recv(peer.get(), buffer, sizeof(buffer), 0)) > 0)
    response.append(buffer, static_cast<size_t>(size));
  assert(size == 0);
  return response;
}

namespace wire = fortis::codec::sandbox;

class FakeBroker final : public fortis::operations::sandbox::JobBroker {
 public:
  struct Call {
    wire::Operation operation;
    std::string payload;
  };

  fortis::operations::sandbox::Reply Request(wire::Operation operation, std::string_view payload) override {
    std::lock_guard lock(mutex_);
    calls_.push_back({operation, std::string(payload)});
    switch (operation) {
      case wire::Operation::Start:
        return {start_code_, R"({"state":"starting"})"};
      case wire::Operation::Stop:
        return {wire::ReplyCode::Ok, R"({"state":"running"})"};
      case wire::Operation::Status:
        return {wire::ReplyCode::Ok, R"({"state":"stopped"})"};
      case wire::Operation::Remove:
        return {wire::ReplyCode::Ok, {}};
      default:
        assert(false && "unexpected broker operation");
        return {};
    }
  }

  void AcceptStarts() {
    std::lock_guard lock(mutex_);
    start_code_ = wire::ReplyCode::Accepted;
  }

  std::vector<Call> Calls() {
    std::lock_guard lock(mutex_);
    return calls_;
  }

 private:
  std::mutex mutex_;
  wire::ReplyCode start_code_ = wire::ReplyCode::Busy;
  std::vector<Call> calls_;
};

class FakeClock final : public fortis::base::Clock {
 public:
  int64_t NowMs() override { return now.load(); }
  void SleepMs(uint32_t ms) override {
    slept += ms;
    now += ms;
  }

  std::atomic<int64_t> now{1'700'000'000'000LL};
  std::atomic<uint32_t> slept{0};
};

void CheckSandboxRoutes() {
  using fortis::operations::SandboxService;
  using fortis::operations::SandboxServiceConfig;
  namespace tj = fortis::codec::tj;
  fortis::testing::TemporaryKv storage;
  SandboxServiceConfig config{};
  auto invalid = SandboxService::Create(config, {storage.kv});
  assert(!invalid && invalid.status().code() == fortis::base::StatusCode::kUnavailable);
  snprintf(config.socket, sizeof(config.socket), "%s/broker.sock", storage.directory.path());
  snprintf(config.spool, sizeof(config.spool), "%s", storage.directory.path());
  snprintf(config.grant_token, sizeof(config.grant_token), "%s", "fixture-grant-token");

  fortis::http::HttpResponseHandoff handoff;
  assert(handoff.Start());
  fortis::http::HttpRouter router;
  router.SetResponseHandoff(&handoff);
  FakeBroker broker;
  FakeClock clock;
  auto opened = SandboxService::Create(config, {storage.kv, &broker, clock});
  assert(opened);
  auto service = opened.TakeValue();
  assert(service.Register(router, handoff));

  const std::string post = "POST /api/v1/sandbox/sandboxes HTTP/1.1\r\nHost: local\r\n";
  const std::string grant = "Authorization: Bearer fixture-grant-token\r\n";
  auto submit = [&](const std::string& headers, const std::string& body) {
    return Exchange(router, post + headers + "Content-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n\r\n" + body);
  };
  const std::string request = R"({"owner":"fixture","seconds":120})";
  const auto unauthorized = submit("", request);
  assert(unauthorized.starts_with("HTTP/1.1 401 ") && unauthorized.find("SANDBOX_GRANT_REQUIRED") != std::string::npos);
  const auto malformed = submit(grant, R"({"owner":"fixture","seconds":"120"})");
  assert(malformed.starts_with("HTTP/1.1 400 ") && malformed.find("INVALID_SANDBOX_REQUEST") != std::string::npos);

  const auto created = submit(grant, request);
  assert(created.starts_with("HTTP/1.1 201 ") && created.find("cache-control: no-store\r\n") != std::string::npos);
  const size_t body_offset = created.find("\r\n\r\n");
  assert(body_offset != std::string::npos);
  const std::string body = created.substr(body_offset + 4);
  fortis::testing::JsonArena memory;
  const auto* json = tj::Parse(memory.get(), reinterpret_cast<const uint8_t*>(body.data()), body.size());
  const auto* sandbox = tj::Get(json, "sandbox");
  const auto* owner_token = tj::Get(json, "ownerToken");
  assert(tj::StringEquals(tj::Get(json, "owner"), "fixture") && tj::IsString(sandbox) && tj::IsString(owner_token));
  const std::string id(sandbox->text, sandbox->length);
  assert(id.size() == 22 && Name(id, 24) && owner_token->length == 64);
  const auto page = Exchange(router, "GET /api/v1/sandbox/sandboxes/" + id + " HTTP/1.1\r\nHost: local\r\n\r\n");
  assert(page.starts_with("HTTP/1.1 200 ") && page.find("\"owner\":\"fixture\"") != std::string::npos &&
         page.find("\"applications\":[]") != std::string::npos &&
         page.find(std::string_view(owner_token->text, owner_token->length)) == std::string::npos);
  const std::string put = "PUT /api/v1/sandbox/sandboxes/" + id +
                          "/applications/calc HTTP/1.1\r\nHost: local\r\nContent-Length: 0\r\n";
  const auto owner_required = Exchange(router, put + grant + "\r\n");
  assert(owner_required.starts_with("HTTP/1.1 401 ") &&
         owner_required.find("SANDBOX_OWNER_REQUIRED") != std::string::npos);
  const std::string owner_authorization = "Authorization: Bearer " +
      std::string(owner_token->text, owner_token->length) + "\r\n";
  const auto empty_upload = Exchange(router, put + owner_authorization + "\r\n");
  assert(empty_upload.starts_with("HTTP/1.1 400 ") && empty_upload.find("INVALID_PROGRAM") != std::string::npos);
  const std::string app_path = "/api/v1/sandbox/sandboxes/" + id + "/applications/calc";
  const std::string page_request = "GET /api/v1/sandbox/sandboxes/" + id + " HTTP/1.1\r\nHost: local\r\n\r\n";
  auto upload = [&] {
    return Exchange(router, "PUT " + app_path + " HTTP/1.1\r\nHost: local\r\n" +
                    owner_authorization + "Content-Length: 8\r\n\r\nprint(1)");
  };
  const auto busy = upload();
  assert(busy.starts_with("HTTP/1.1 503 ") && busy.find("SANDBOX_BUSY") != std::string::npos);
  assert(Exchange(router, page_request).find("\"applications\":[]") != std::string::npos);
  broker.AcceptStarts();
  assert(upload().starts_with("HTTP/1.1 201 "));
  auto calls = broker.Calls();
  const auto job = JobId(id, "calc", 1);
  assert(calls.size() == 2 && calls[0].operation == wire::Operation::Start &&
         calls[1].operation == wire::Operation::Start && calls[0].payload == calls[1].payload);
  assert(calls[1].payload.find(job) != std::string::npos &&
         calls[1].payload.find("\"timeoutSeconds\":120") != std::string::npos);

  clock.now += 120'000;
  assert(upload().starts_with("HTTP/1.1 410 "));
  assert(broker.Calls().size() == 2 && clock.slept == 0);
  assert(Exchange(router, "DELETE " + app_path + " HTTP/1.1\r\nHost: local\r\n" +
                  owner_authorization + "\r\n").starts_with("HTTP/1.1 200 "));
  calls = broker.Calls();
  assert(calls.size() == 5 && calls[2].operation == wire::Operation::Stop &&
         calls[3].operation == wire::Operation::Status && calls[4].operation == wire::Operation::Remove);
  assert(calls[2].payload == job && calls[3].payload == job && calls[4].payload == job && clock.slept == 100);
  assert(Exchange(router, page_request).find("\"applications\":[]") != std::string::npos);
  const auto missing = Exchange(router, "GET /sandbox/absent HTTP/1.1\r\nHost: local\r\n\r\n");
  assert(missing.starts_with("HTTP/1.1 404 ") && missing.find("NO_SUCH_SANDBOX") != std::string::npos);
}
}  // namespace

int main() try {
  AppAnswer answer;
  assert(ParseAppAnswer("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 10\r\n\r\n{\"sum\":42}",
                        &answer));
  assert(answer.status == 200 && answer.body == "{\"sum\":42}" &&
         std::string(answer.content_type) == "application/json" && answer.location.empty());
  // Python's server answers HTTP/1.0; a body without a length is everything until the application closes.
  assert(ParseAppAnswer(
      "HTTP/1.0 404 Not Found\r\nServer: x\r\ncontent-type: TEXT/HTML; charset=iso-8859-1\r\n\r\n<p>no</p>", &answer));
  assert(answer.status == 404 && answer.body == "<p>no</p>" &&
         std::string(answer.content_type) == "text/html; charset=utf-8");
  // A type the node does not know is sent as bytes, never under the application's own words.
  assert(ParseAppAnswer("HTTP/1.1 200 OK\r\nContent-Type: text/html\"><script>\r\n\r\nx", &answer));
  assert(std::string(answer.content_type) == "application/octet-stream");
  assert(ParseAppAnswer("HTTP/1.1 204 No Content\r\n\r\n", &answer) && answer.status == 204 && answer.body.empty());
  // A redirect may point into the same application only.
  assert(ParseAppAnswer("HTTP/1.1 302 Found\r\nLocation: /sum?a=1\r\nContent-Length: 0\r\n\r\n", &answer));
  assert(answer.status == 302 && answer.location == "/sum?a=1");
  assert(ParseAppAnswer("HTTP/1.1 302 Found\r\nLocation: next\r\n\r\n", &answer) && answer.location == "next");
  for (const char* elsewhere :
       {"https://evil.example/", "//evil.example/", "javascript:alert(1)", "/a//b", "\\\\evil"}) {
    assert(ParseAppAnswer(std::string("HTTP/1.1 302 Found\r\nLocation: ") + elsewhere + "\r\n\r\n", &answer));
    assert(answer.location.empty());
  }
  // Not an answer to pass on.
  for (const char* raw :
       {"", "HTTP/1.1 200 OK\r\n", "HTTP/2 200 OK\r\n\r\n", "HTTP/1.1 20 OK\r\n\r\n", "HTTP/1.1 2000 OK\r\n\r\n",
        "HTTP/1.1 199 Early\r\n\r\n", "HTTP/1.1 101 Switching Protocols\r\n\r\n", "HTTP/1.1 600 X\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nabc", "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nabc",
        "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc",
        "HTTP/1.1 200 OK\r\nContent-Length: x\r\n\r\n",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", "HTTP/1.1 200 OK\r\nno colon here\r\n\r\n",
        "HTTP/1.1 200 OK\r\n: empty name\r\n\r\n",
        "HTTP/1.1 200 OK\r\nX: a\x01\r\n\r\n",
        "GET / HTTP/1.1\r\n\r\n"})
    assert(Refused(raw));
  assert(Refused("HTTP/1.1 200 OK\r\nX: " + std::string(17 * 1024, 'a') + "\r\n\r\n"));
  assert(!ParseAppAnswer("HTTP/1.1 200 OK\r\n\r\n", nullptr));

  // A job's name is fixed for (sandbox, application, start) and is a valid job ID.
  const auto job = JobId("s-0123456789abcdef0123", "calc", 1);
  assert(job.size() == 41 && Name(job, 48) && job == JobId("s-0123456789abcdef0123", "calc", 1));
  assert(job != JobId("s-0123456789abcdef0123", "calc", 2) && job != JobId("s-0123456789abcdef0123", "calc2", 1) &&
         job != JobId("s-0123456789abcdef0124", "calc", 1));
  // "a/b" + "c" and "a" + "b/c" would be one name if the parts were only joined; IDs hold no slash.
  assert(Name("calc", 24) && Name("a", 24) && Name("s-0123456789abcdef0123", 24) && !Name("", 24) &&
         !Name("Calc", 24) && !Name("1calc", 24) && !Name("a/b", 24) && !Name("a.b", 24) && !Name("a b", 24) &&
         !Name(std::string(25, 'a'), 24));
  CheckSandboxRoutes();
  return 0;
} catch (...) {
  return fortis::test::ReportException();
}
