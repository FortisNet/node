#include <fortisauth/auth.hpp>
#include <mbedtls/base64.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <cstring>
#include <stdexcept>

#include "file_descriptor.h"
#include "registration.h"

namespace registration {
using namespace fortis::keys;
namespace {
Client Connect(string_view path) {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof addr.sun_path)
    throw std::runtime_error("keyd path");
  std::memcpy(addr.sun_path, path.data(), path.size());
  fortis::base::FileDescriptor fd(socket(AF_UNIX, SOCK_STREAM, 0));
  if (fd.get() < 0 ||
      connect(fd.get(), reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0)
    throw std::runtime_error("keyd unavailable");
  return Client(fd.release());
}
void Append(Bytes& out, View v) {
  if (v.empty() || v.size() > 65535) throw std::runtime_error("invalid frame");
  out.push_back(static_cast<uint8_t>(v.size() >> 8));
  out.push_back(static_cast<uint8_t>(v.size()));
  out.insert(out.end(), v.begin(), v.end());
}
}  // namespace
string Base64(View v) {
  string out((v.size() + 2) / 3 * 4 + 1, '\0');
  size_t written = 0;
  if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(out.data()),
                            out.size(), &written, v.data(), v.size()) != 0)
    throw std::runtime_error("base64 encoding");
  out.resize(written);
  return out;
}
Identity Identify(string_view socket) {
  auto client = Connect(socket);
  auto info = client.Info();
  auto manifest = client.Manifest();
  if (!info.ready || fortis::auth::Did(manifest) != info.did)
    throw std::runtime_error("invalid identity");
  Identity id{info.did, {}};
  Append(id.bundle, manifest);
  Append(id.bundle, client.MachineStatement());
  for (auto algorithm : kAlgorithms)
    Append(id.bundle, client.PublicKey(algorithm));
  return id;
}
string Sign(string_view socket, const Report& r) {
  auto client = Connect(socket);
  Bytes proof;
  View input(reinterpret_cast<const uint8_t*>(r.message.data()),
             r.message.size());
  for (auto algorithm : kAlgorithms)
    Append(proof, EncodeStamped(client.Sign(algorithm, label, input)));
  auto body =
      R"({"record":)" + r.message + R"(,"proof":")" + Base64(proof) + R"("})";
  if (body.size() > maxReport) throw std::runtime_error("oversized envelope");
  return body;
}
}  // namespace registration
