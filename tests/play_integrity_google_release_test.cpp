// Play Integrity release build: the decode client compiled WITHOUT
// FORTIS_PLAY_INTEGRITY_TEST_TRANSPORT. Proves at compile time that the
// configuration has no endpoint, transport or clock override, and at run
// time that an unconfigured or misconfigured client refuses every decode
// without network I/O. tests/play_integrity_google_test.py additionally
// inspects the release object and server binary for seam symbols.

#include "../src/auth/play_integrity_google.h"
#include "test_support.h"
#include "unit_test_support.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <type_traits>

using namespace fortis::auth;

#ifdef FORTIS_PLAY_INTEGRITY_TEST_TRANSPORT
#error "the release test must be built without the test transport"
#endif

#define CHECK(condition)                                                            \
  do {                                                                              \
    if (!(condition)) {                                                             \
      fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
      abort();                                                                      \
    }                                                                               \
  } while (0)

namespace {

template <typename T, typename = void>
struct HasTestSeam : std::false_type {};
template <typename T>
struct HasTestSeam<T, decltype(void(&T::test))> : std::true_type {};

static_assert(!HasTestSeam<fortis::auth::PlayIntegrityGoogleConfig>::value,
              "release configuration must not carry the test seam");
static_assert(!std::is_constructible<fortis::auth::PlayIntegrityDecodedResponse, const uint8_t*,
                                     size_t>::value,
              "request bytes can never become a decoded response");
static_assert(sizeof(fortis::auth::kPlayIntegrityDecodePath) ==
                  sizeof("/v1/io.fortisnet.wallet:decodeIntegrityToken"),
              "decode path is fixed");

void CheckCredentialRefusals() {
  fortis::testing::TemporaryDirectory folder;
  const std::string credential = std::string(folder.path()) + "/account.json";
  const std::string symlink_path = std::string(folder.path()) + "/link.json";
  PlayServiceAccount account;
  CHECK(LoadPlayServiceAccount(nullptr, &account) == ServiceAccountStatus::NotConfigured);
  CHECK(LoadPlayServiceAccount(credential.c_str(), &account) == ServiceAccountStatus::OpenFailed);
  CHECK(LoadPlayServiceAccount(folder.path(), &account) == ServiceAccountStatus::NotRegularFile);

  auto write_fixture = [&](const char* contents) {
    FILE* file = fopen(credential.c_str(), "w");
    CHECK(file != nullptr);
    CHECK(fputs(contents, file) >= 0 && fclose(file) == 0);
    CHECK(chmod(credential.c_str(), 0600) == 0);
  };
  write_fixture("");
  CHECK(LoadPlayServiceAccount(credential.c_str(), &account) == ServiceAccountStatus::SizeInvalid);
  CHECK(symlink(credential.c_str(), symlink_path.c_str()) == 0);
  CHECK(LoadPlayServiceAccount(symlink_path.c_str(), &account) == ServiceAccountStatus::OpenFailed);
  write_fixture(R"({"type":"service_account","type":"service_account"})");
  CHECK(LoadPlayServiceAccount(credential.c_str(), &account) == ServiceAccountStatus::Malformed);
  CHECK(chmod(credential.c_str(), 0644) == 0);
  CHECK(LoadPlayServiceAccount(credential.c_str(), &account) == ServiceAccountStatus::PermissionsTooOpen);
  write_fixture(R"({"type":"service_account","client_email":"fixture@unit-fixture.iam.gserviceaccount.com","private_key_id":"fixture","token_uri":"https://fixture.invalid/token"})");
  CHECK(LoadPlayServiceAccount(credential.c_str(), &account) == ServiceAccountStatus::EndpointMismatch);
  write_fixture(R"({"type":"service_account","client_email":"fixture@unit-fixture.iam.gserviceaccount.com","private_key_id":"fixture","private_key":"invalid test key"})");
  CHECK(LoadPlayServiceAccount(credential.c_str(), &account) == ServiceAccountStatus::PrivateKeyInvalid);
  CHECK(!account.loaded() && account.client_email()[0] == '\0' && account.key_id()[0] == '\0');

  char assertion[32] = "unset";
  size_t length = 32;
  CHECK(!BuildPlayOAuthAssertion(account, 1'700'000'000, assertion, sizeof(assertion), &length));
  CHECK(length == 0 && assertion[0] == '\0');
}

void CheckOAuthCache() {
  using play_oauth_detail::TokenCache;
  using Result = TokenCache::Result;
  const TokenCache::Bearer first = "fixture-first";
  const TokenCache::Bearer second = "fixture-second";
  TokenCache cache;
  TokenCache::Bearer output = "sentinel";
  uint64_t generation = 0;
  CHECK(!cache.CopyIfFresh(1000, output, generation));
  CHECK(strcmp(output, "sentinel") == 0 && generation == 0);
  CHECK(cache.HeldFailure(1000) == Result::Ok);

  // A 60-second token refreshes at half life, measured from before the exchange.
  const auto first_generation = cache.Store(first, 1000, 60);
  cache.Expire(30'999);
  CHECK(cache.CopyIfFresh(30'999, output, generation));
  CHECK(strcmp(output, first) == 0 && generation == first_generation);
  CHECK(!cache.CopyIfFresh(31'000, output, generation));
  cache.Expire(31'000);

  // A 1-hour token refreshes five minutes early. A delayed 401 for the
  // previous bearer cannot invalidate this generation.
  const auto second_generation = cache.Store(second, 31'000, 3600);
  CHECK(second_generation != first_generation);
  cache.Invalidate(first_generation);
  CHECK(cache.CopyIfFresh(3'330'999, output, generation));
  CHECK(strcmp(output, second) == 0 && generation == second_generation);
  CHECK(!cache.CopyIfFresh(3'331'000, output, generation));
  cache.Invalidate(second_generation);
  CHECK(!cache.CopyIfFresh(3'331'000, output, generation));

  const auto active = cache.Store(first, 3'331'000, 60);
  cache.Invalidate(active);
  CHECK(!cache.CopyIfFresh(3'331'001, output, generation));
  cache.Store(first, 3'331'002, 60);
  cache.RecordFailure(Result::Rejected, 3'332'000);
  CHECK(!cache.CopyIfFresh(3'332'000, output, generation));
  CHECK(cache.HeldFailure(3'336'999) == Result::Rejected);
  CHECK(cache.HeldFailure(3'337'000) == Result::Ok);

  cache.RecordFailure(Result::Timeout, 3'337'000);
  CHECK(cache.HeldFailure(3'337'001) == Result::Unavailable);
  cache.Store(second, 3'337'002, 60);
  CHECK(cache.HeldFailure(3'337'002) == Result::Ok &&
        cache.CopyIfFresh(3'337'002, output, generation) && strcmp(output, second) == 0);
}

void CheckReplayGuard() {
  using play_integrity_detail::ReplayGuard;
  using Result = ReplayGuard::Result;
  ReplayGuard guard;
  uint8_t digest[32]{};
  guard.Sweep(1000);
  CHECK(guard.Record(digest, 1000, 1100) == Result::kFull);
  CHECK(guard.Initialize());
  CHECK(guard.Record(digest, 1000, 1100) == Result::kRecorded);
  for (size_t i = 1; i < kPlayReplayCacheEntries; ++i) {
    memcpy(digest, &i, sizeof(i));
    CHECK(guard.Record(digest, 1000, 1200) == Result::kRecorded);
  }
  const size_t extra = kPlayReplayCacheEntries;
  memcpy(digest, &extra, sizeof(extra));
  CHECK(guard.Record(digest, 1099, 1300) == Result::kFull);
  guard.Sweep(1100);
  CHECK(guard.Record(digest, 1100, 1300) == Result::kRecorded);
  CHECK(guard.Initialize());
  CHECK(guard.Record(digest, 1100, 1300) == Result::kDuplicate);
  const size_t next = extra + 1;
  memcpy(digest, &next, sizeof(next));
  CHECK(guard.Record(digest, 1199, 1300) == Result::kFull);
  CHECK(guard.Record(digest, 1200, 1300) == Result::kRecorded);
}

}  // namespace

int main(int argc, char** argv) try {
  using namespace fortis;
  CHECK(strcmp(kGoogleOAuthHost, "oauth2.googleapis.com") == 0);
  CHECK(strcmp(kGoogleOAuthPath, "/token") == 0);
  CHECK(strcmp(kGoogleOAuthAudience, "https://oauth2.googleapis.com/token") == 0);
  CHECK(strcmp(kPlayIntegrityScope, "https://www.googleapis.com/auth/playintegrity") == 0);
  CHECK(strcmp(kPlayIntegrityApiHost, "playintegrity.googleapis.com") == 0);
  CHECK(strcmp(kPlayIntegrityDecodePath, "/v1/io.fortisnet.wallet:decodeIntegrityToken") == 0);

  static const char kChallenge[] = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8";
  static const char kToken[] = "eyJhbGciOiJBMjU2S1ciLCJlbmMiOiJBMjU2R0NNIn0.release.iv.c.t";
  PlayDecodeInput input;
  input.challenge = kChallenge;
  input.challenge_length = strlen(kChallenge);
  input.app_version = "1.0.0";
  input.app_version_length = 5;
  input.integrity_token = kToken;
  input.integrity_token_length = strlen(kToken);

  // Unconfigured: refused, no verdict, no evidence, no exchange.
  PlayIntegrityGoogleClient client;
  PlayDecodeResult result = client.Decode(input);
  CHECK(result.status == PlayDecodeStatus::NotConfigured);
  CHECK(result.verdict == PlayIntegrityStatus::PolicyInvalid);
  CHECK(result.evidence.version_code == 0);

  // Missing pieces of configuration are refused at Initialize.
  uint8_t certificate[1][32] = {{1}};
  PlayIntegrityGoogleConfig config;
  config.policy.certificates = certificate;
  config.policy.certificate_count = 1;
  ServiceAccountStatus credential = ServiceAccountStatus::Ok;
  CHECK(!client.Initialize(config, &credential));
  if (argc == 3) {
    // argv[1]: a valid CA bundle; argv[2]: a valid credential (0600).
    config.ca_file = argv[1];
    PlayIntegrityGoogleConfig no_certificate = config;
    no_certificate.credential_path = argv[2];
    no_certificate.policy.certificate_count = 0;
    CHECK(!client.Initialize(no_certificate, &credential));
    config.credential_path = argv[2];
    config.policy.allow_testing_response = true;
    CHECK(!client.Initialize(config, &credential));
    config.policy.allow_testing_response = false;
    // A complete configuration initializes; inputs are still checked
    // before any network activity.
    CHECK(client.Initialize(config, &credential));
    CHECK(credential == ServiceAccountStatus::Ok);
    PlayDecodeInput bad = input;
    bad.app_version_length = 0;
    CHECK(client.Decode(bad).status == PlayDecodeStatus::InputInvalid);
    CHECK(client.oauth_exchanges() == 0 && client.decode_requests() == 0);
  }
  if (argc != 3) CHECK(client.Decode(input).status == PlayDecodeStatus::NotConfigured);
  CheckCredentialRefusals();
  CheckOAuthCache();
  CheckReplayGuard();
  printf("play_integrity_google_release_test: no seam in the release config; unconfigured "
         "and misconfigured clients refuse; OAuth expiry and backoff verified%s\n",
         argc == 3 ? "; configured client checks inputs offline" : "");
  return 0;
} catch (...) {
  return fortis::test::ReportException();
}
