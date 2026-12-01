// The parts of the sandbox service that decide what an application's answer
// may be, and how jobs are named. The service itself is tested with a real
// broker and gVisor in FortisNet Node OS.
#include "sandbox_service.h"

#include <cassert>
#include <string>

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
}  // namespace

int main() {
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
  return 0;
}
