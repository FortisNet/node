#include "point_worker.hpp"

namespace {
using namespace vpn::point;
void run(bool server, const sockaddr_in& local, const sockaddr_in& remote, int packets, bool pooled, bool internet) {
  restrict_worker(packets);
  require(local.sin_addr.s_addr != remote.sin_addr.s_addr || local.sin_port != remote.sin_port, "same endpoint");
  Socket sock;
  require(bind(sock.fd(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0 &&
              connect(sock.fd(), reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0, "endpoint");
  transfer(server, sock, packets, pooled, 0, nullptr, internet);
}
}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGPIPE, SIG_IGN);
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--cipher-info") return vpn::lab::print_cipher_info();
    const bool internet = argc == 7 && !std::strcmp(argv[1], "exit-client");
    const bool pooled = internet || (argc == 7 && !std::strcmp(argv[1], "pool-client"));
    require(argc == 7 && (pooled || !std::strcmp(argv[1], "client") || !std::strcmp(argv[1], "server")), "role and endpoints");
    run(std::string_view(argv[1]) == "server", address(argv[2], argv[3]), address(argv[4], argv[5]),
        integer(argv[6], 1048575), pooled, internet);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "FortisWire link stopped (%s)\n", error.what());
    return 1;
  }
}
