// Included inside registry. Only the root forced command can replace the
// verified snapshot. Workers never receive a signing key or query billing.
bool paid = false;
std::string audience;
struct Leases {
  unsigned long long revision{};
  long long issued{};
  std::array<std::string, max_devices> ids;
  std::array<long long, max_devices> ends{};
};
Leases leases;

Leases parse_leases(const std::string& body) {
  Leases result;
  std::istringstream input(body);
  std::string tag, host;
  require((input >> tag >> host >> result.revision >> result.issued) &&
          tag == "FortisWire-v1" && host == audience && result.revision &&
          result.issued > 0 && result.issued < 10000000000LL, "lease header");
  for (std::string number; input >> number;) {
    const auto i = integer(number, max_devices) - 1;
    require(result.ids[i].empty() && (input >> result.ids[i] >> result.ends[i]) &&
            digest(result.ids[i]) && result.ends[i] > result.issued &&
            result.ends[i] <= result.issued + 900, "invalid lease");
  }
  return result;
}

void refresh_leases() {
  if (!paid) return;
  try {
    auto value = read_file("leases", true);
    if (value.empty()) { leases = {}; return; }
    auto next = parse_leases(value);
    require(next.revision >= leases.revision, "lease rollback");
    leases = std::move(next);
  } catch (const std::runtime_error&) {
    leases = {};
  }
}

bool permitted(unsigned i, const std::string& id) {
  if (!paid) return true;
  auto now = static_cast<long long>(std::time(nullptr));
  return leases.issued <= now + 5 && now < leases.ends[i] && leases.ids[i] == id;
}

int accept_leases() {
  alarm(10);
  require(paid, "paid gateway required");
  std::string packet;
  for (char byte; std::cin.get(byte);) {
    require(byte && packet.size() < 4096, "lease length");
    packet += byte;
  }
  require(std::cin.eof() && packet.size() > 129 && packet[128] == '\n', "signature length");
  auto hex = [](const std::string& text, unsigned n) {
    require(text.size() == n * 2 && text.find_first_not_of("0123456789abcdef") == text.npos, "lease hex");
    std::vector<unsigned char> bytes(n);
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (unsigned i = 0; i < n; ++i) bytes[i] = digit(text[2*i]) * 16 + digit(text[2*i+1]);
    return bytes;
  };
  auto pk = read_file("lease.pub");
  if (pk.back() == '\n') pk.pop_back();
  const auto raw = hex(pk,32), sig = hex(packet.substr(0,128),64);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,raw.data(),raw.size()), EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
  const auto body = packet.substr(129);
  require(key && ctx && EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,key.get()) == 1 &&
          EVP_DigestVerify(ctx.get(),sig.data(),sig.size(),reinterpret_cast<const unsigned char*>(body.data()),body.size()) == 1,
          "lease signature");
  const auto next = parse_leases(body);
  File dir(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  require(!flock(dir.fd,LOCK_EX), "lease lock");
  const auto prior = read_file("leases",true);
  const auto now = static_cast<long long>(std::time(nullptr));
  require(next.issued <= now+5 && next.issued > now-30 &&
          (prior.empty() || parse_leases(prior).revision < next.revision), "stale snapshot");
  publish(dir.fd,"leases",body);
  std::cout << "ok leases" << std::endl;
  return 0;
}
