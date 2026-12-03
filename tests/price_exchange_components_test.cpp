#include "native_config.h"
#include "spot_provider_owner_internal.h"
#include "history_query_service.h"
#include "price_history_backfill.h"
#include "price_history_view.h"
#include "cross_chain_components.h"
#include "chain_transport.h"
#include "device_auth.h"
#include "file_descriptor.h"
#include "kv_runtime.h"
#include "ohlc_cache_policy.h"
#include "price_history_route.h"
#include "price_ohlc_codec.h"
#include "unit_test_support.h"
#include <array>
#include <atomic>
#include <memory>
#include <type_traits>
#include <string>
#include <string_view>
#include <vector>
#include <sys/socket.h>
#include <sys/time.h>

namespace {
namespace pr = fortis::prices;
namespace cc = fortis::exchange::cross_chain;
namespace tj = fortis::codec::tj;
using fortis::testing::Require;
static_assert(!std::is_copy_constructible<pr::SpotRequestProcessor>::value && !std::is_move_constructible<pr::SpotRequestProcessor>::value, "SpotRequestProcessor keeps one runtime/state identity");
static_assert(!std::is_copy_constructible<pr::FlightTable>::value && !std::is_move_constructible<pr::FlightTable>::value, "FlightTable keeps one runtime/state identity");
static_assert(!std::is_copy_constructible<pr::SpotBatchScheduler>::value && !std::is_move_constructible<pr::SpotBatchScheduler>::value, "SpotBatchScheduler keeps one runtime/state identity");
static_assert(!std::is_copy_constructible<pr::JupiterSpotBatch>::value && !std::is_move_constructible<pr::JupiterSpotBatch>::value, "JupiterSpotBatch keeps one runtime/state identity");
static_assert(!std::is_copy_constructible<pr::RobinhoodSpotBatch>::value && !std::is_move_constructible<pr::RobinhoodSpotBatch>::value, "RobinhoodSpotBatch keeps one runtime/state identity");
struct Clock final : fortis::base::Clock {
  std::atomic<uint64_t> monotonic{1000};
  int64_t NowMs() override { return 1700000000000LL; }
  uint64_t MonotonicMs() override { return monotonic.load(std::memory_order_relaxed); }
};
tj::Value* Parse(tj::Arena& arena,const char* text) {
  auto* v=tj::Parse(arena,reinterpret_cast<const uint8_t*>(text),strlen(text));Require(v!=nullptr,"fixture JSON");return v;
}
struct Completion {
  size_t count=0,length=0;pr::SpotProviderOwnerResultStatus status{};char body[4096]{};
  static void Done(void* opaque,const pr::SpotProviderOwnerResult& r) {
    auto& self=*static_cast<Completion*>(opaque);++self.count;self.status=r.status;
    self.length=r.body_length<sizeof(self.body)-1?r.body_length:sizeof(self.body)-1;
    if (self.length) { memcpy(self.body,r.body,self.length); }
    self.body[self.length]='\0';
  }
};
struct SpotFixture {
  fortis::testing::TemporaryKv storage;Clock clock;
  pr::PriceSpotCache cache{storage.kv};pr::PriceSeriesStore series{storage.kv};
  fortis::config::NativeConfig config{};
  std::unique_ptr<pr::SpotRuntime> runtime=std::make_unique<pr::SpotRuntime>(cache,series,config,nullptr,clock);
  SpotFixture() {runtime->clock=&clock;runtime->owner_started=true;}
  ~SpotFixture() {
    runtime->owner_started=false;
    if(runtime->adapter){runtime->adapter->BeginShutdown();runtime->adapter->Poll();runtime->adapter->JoinWorkers();}
  }
  pr::SpotProviderOwnerSubmission Submit(Completion& out) {
    const std::string_view id="bitcoin";
    return runtime->requests.Submit(&id,1,"usd",pr::SpotProviderOwnerFormat::kJson,2000,
        Completion::Done,&out,pr::SpotSubmitMode::kForeground,nullptr,0);
  }
  void Answer() {
    fortis::providers::CoinGeckoSpotResult quotes{};quotes.count=1;
    snprintf(quotes.quotes[0].id,sizeof(quotes.quotes[0].id),"bitcoin");quotes.quotes[0].price=42;
    runtime->flight_table.CompleteFlight(0,true,&quotes,clock.NowMs());
  }
};
void shared_flights() {
  SpotFixture f;Completion a,b;Require(f.Submit(a).ticket()!=nullptr && f.Submit(b).ticket()!=nullptr,"admit two requests");
  f.runtime->requests.ProcessQueued(0);f.runtime->requests.ProcessQueued(1);
  const auto generation=f.runtime->flight_table.at(0).generation;
  Require(f.runtime->flight_table.at(0).waiter_count==2 && f.runtime->flight_table.at(0).foreground_waiters==2,"shared foreground flight");
  f.Answer();f.Answer();Require(a.count==1 && b.count==1 && a.status==pr::SpotProviderOwnerResultStatus::kComplete,"one completion per waiter");
  fortis::testing::JsonArena arena;const auto* value=Parse(arena.get(),a.body);
  Require(tj::Get(tj::Get(tj::Get(value,"prices"),"bitcoin"),"price")->number==42,"shared provider quote serialized");
  Require(f.runtime->flight_table.at(0).state==pr::SpotTypes::FlightState::kFree,"flight released after fanout");
  Completion c;Require(f.Submit(c).ticket()!=nullptr,"reuse request slot");f.runtime->requests.ProcessQueued(0);
  Require(f.runtime->flight_table.at(0).generation!=generation,"reuse advances generation");f.Answer();Require(c.count==1,"reused slot completion");
}
void cancel_waiter() {
  SpotFixture f;Completion a,b;auto first=f.Submit(a);Require(first.ticket()!=nullptr && f.Submit(b).ticket()!=nullptr,"shared cancel setup");
  f.runtime->requests.ProcessQueued(0);f.runtime->requests.ProcessQueued(1);
  Require(f.runtime->requests.Cancel(first.ticket()->request_id),"cancel one waiter");f.runtime->requests.CancelOrExpire(1000,false);
  Require(a.count==1 && a.status==pr::SpotProviderOwnerResultStatus::kCancelled && b.count==0,"cancel only its callback");
  Require(f.runtime->flight_table.at(0).waiter_count==1,"other waiter retains flight");f.Answer();Require(b.count==1 && b.status==pr::SpotProviderOwnerResultStatus::kComplete,"remaining waiter completes");
}
void deadline_fallback() {
  SpotFixture f;Completion out;Require(f.Submit(out).ticket()!=nullptr,"deadline setup");f.runtime->requests.ProcessQueued(0);
  f.runtime->requests.CancelOrExpire(2000,false);
  Require(out.count==1 && out.status==pr::SpotProviderOwnerResultStatus::kComplete,"planned deadline completes through missing/floor policy");
  Require(std::string(out.body).find("bitcoin")!=std::string::npos && f.runtime->flight_table.at(0).state==pr::SpotTypes::FlightState::kFree,"deadline releases flight");
}
void flight_capacity() {
  SpotFixture f;const auto kind=fortis::providers::PriceIdKind::kCoinGecko;
  auto& table=f.runtime->flight_table;
  Require(table.FindOrCreateFlight("usd","bitcoin",kind,true)==0,"first background flight");
  f.clock.monotonic=1010;
  Require(table.FindOrCreateFlight("usd","ethereum",kind,true)==1 && table.at(1).window_deadline_ms==1020,
          "new peer shares the open twenty millisecond window");
  Require(table.FindOrCreateFlight("usd","bitcoin",kind,true)==0,"background coalescing");
  for(size_t i=2;i<pr::kMaxBackgroundOnlyFlights;++i) {
    char id[40];snprintf(id,sizeof(id),"asset-%zu",i);
    Require(table.FindOrCreateFlight("usd",id,kind,true)==i,"bounded background admission");
  }
  Require(table.FindOrCreateFlight("usd","over-cap",kind,true)==pr::kMaxSharedFlights,"background cap");
  Require(table.FindOrCreateFlight("usd","foreground",kind,false)==pr::kMaxBackgroundOnlyFlights,"foreground reserve survives background saturation");
}
struct SparseRepository final : pr::PriceSeriesRepository {
  mutable size_t calls=0;
  pr::PriceSeriesReadStatus Range(pr::PriceSeriesInterval,const char*,const char*,int64_t from,int64_t,int64_t,
      pr::PriceSeriesCandle* out,size_t cap,size_t* count) const override {
    ++calls;*count=0;if(!cap)return pr::PriceSeriesReadStatus::kCapacityExceeded;
    out[0]={};out[0].ts=from;*count=1;return pr::PriceSeriesReadStatus::kFound;
  }
  pr::PriceSeriesReadStatus ReadHistoryCoverage(pr::PriceSeriesInterval,const char*,const char*,int64_t,pr::HistoryCoverage*) const override {
    return pr::PriceSeriesReadStatus::kMissing;
  }
};
void chunked_repository() {
  SparseRepository repo;std::array<pr::PriceSeriesCandle,4> rows{};size_t count=0;
  constexpr int64_t width=3600000;
  Require(repo.ReadWindow(pr::PriceSeriesInterval::k1h,"bitcoin",0,7200*width,width,0,rows.data(),4,&count)==pr::PriceSeriesReadStatus::kFound,
          "chunked repository read");
  Require(repo.calls==4 && count==4 && rows[1].ts==2400*width && rows[3].ts==7200*width,"inclusive nonoverlapping chunks");
  rows[3].close=99;
  Require(repo.ReadWindow(pr::PriceSeriesInterval::k1h,"bitcoin",0,7200*width,width,0,rows.data(),3,&count)==pr::PriceSeriesReadStatus::kCapacityExceeded,
          "overflow probe reports capacity without writing outside storage");
  Require(rows[3].close==99,"overflow sentinel retained");
}
struct Repository final : pr::PriceSeriesRepository {
  bool filled=false,broken=false;mutable size_t reads=0;
  pr::PriceSeriesReadStatus Range(pr::PriceSeriesInterval,const char*,const char*,int64_t from,int64_t to,int64_t,
      pr::PriceSeriesCandle* out,size_t cap,size_t* count) const override {
    ++reads;*count=0;if(broken)return pr::PriceSeriesReadStatus::kIoError;
    for (int i=0;i<3;++i) {
      if (i == 1 && !filled) continue;
      const int64_t ts = i * 3600000LL;
      if (ts < from || ts > to) continue;
      if(*count==cap)return pr::PriceSeriesReadStatus::kCapacityExceeded;
      out[*count]={};out[*count].ts=ts;out[(*count)++].close=i+1;
    }
    return *count?pr::PriceSeriesReadStatus::kFound:pr::PriceSeriesReadStatus::kMissing;
  }
  pr::PriceSeriesReadStatus ReadHistoryCoverage(pr::PriceSeriesInterval,const char*,const char*,int64_t,pr::HistoryCoverage*) const override {
    return pr::PriceSeriesReadStatus::kMissing;
  }
};
struct Gaps final : pr::HistoryGapSource {
  Repository& repo;bool busy=false,defer=false;size_t submitted=0,cancelled=0;pr::PriceHistoryOwnerCompletionFn callback=nullptr;void* context=nullptr;
  explicit Gaps(Repository& r):repo(r){}
  pr::PriceHistoryOwnerSubmitStatus Submit(const char*,const char*,const char*,pr::PriceSeriesInterval,int64_t from,int64_t to,
      uint64_t,pr::PriceHistoryOwnerCompletionFn done,void* opaque,uint64_t* id) override {
    Require(from==3600 && to==7200,"exact uncovered hourly gap");++submitted;if(busy)return pr::PriceHistoryOwnerSubmitStatus::kBusy;
    *id=7;callback=done;context=opaque;
    if(!defer){repo.filled=true;pr::PriceHistoryOwnerResult r{};r.status=pr::PriceHistoryOwnerResultStatus::kComplete;done(opaque,r);}
    return pr::PriceHistoryOwnerSubmitStatus::kAccepted;
  }
  bool Cancel(uint64_t id) override {
    Require(id==7,"cancel accepted request");++cancelled;pr::PriceHistoryOwnerResult r{};r.status=pr::PriceHistoryOwnerResultStatus::kCancelled;callback(context,r);return true;
  }
};
void query_history() {
  Repository repo;Gaps gaps(repo);pr::HistoryQueryService service(repo,gaps);std::vector<pr::PriceSeriesCandle> rows(4);
  pr::PriceHistorySeriesQuery query{};query.price_id="bitcoin";query.from_seconds=0;query.to_seconds=7200;query.hourly=true;
  query.deadline_monotonic_ms=fortis::base::SystemClock().MonotonicMs()+10000;query.candles=rows.data();query.capacity=rows.size();
  pr::PriceHistorySeriesResult result;
  Require(service.ReadSeries(query,&result)==pr::PriceHistorySeriesStatus::kOk && result.count==3,"fill then reread fake repository");
  Require(result.cached==2 && !result.hit && result.gaps_planned==1 && result.gaps_filled==1 && gaps.submitted==1,"initial provenance and completed gap");
  repo.filled=false;gaps.busy=true;Require(service.ReadSeries(query,&result)==pr::PriceHistorySeriesStatus::kOk && result.count==2 && result.hit,"busy backfill retains cached points");
  repo.broken=true;Require(service.ReadSeries(query,&result)==pr::PriceHistorySeriesStatus::kUnavailable,"storage failures remain unavailable");
}
void cancelled_history() {
  Repository repo;Gaps gaps(repo);gaps.defer=true;pr::HistoryQueryService service(repo,gaps);pr::PriceSeriesCandle rows[4]{};
  pr::PriceHistorySeriesQuery query{};query.price_id="bitcoin";query.from_seconds=0;query.to_seconds=7200;query.hourly=true;
  query.deadline_monotonic_ms=fortis::base::SystemClock().MonotonicMs()+10000;query.candles=rows;query.capacity=4;
  query.cancelled=[](void*){return true;};pr::PriceHistorySeriesResult result;
  Require(service.ReadSeries(query,&result)==pr::PriceHistorySeriesStatus::kUnavailable && gaps.cancelled==1,"cancellation waits for owned callback before stack exit");
}
void aggregate_candles() {
  auto workspace=std::make_unique<pr::PriceHistoryWorkspace>();const char* text=R"({"prices":[[0,2],[3600000,3]],"total_volumes":[]})";
  Require(pr::CandleAggregator::Parse(reinterpret_cast<const uint8_t*>(text),strlen(text),workspace.get())==pr::PriceHistoryParseStatus::kOk,"parse history");
  Require(workspace->hourly_count==2 && workspace->daily_count==1 && workspace->daily[0].candle.close==3,"two-resolution buckets");
  pr::PriceHistoryCandles candles;size_t hourly=0,daily=0;candles.count=pr::CandleAggregator::BuildChunk(*workspace,&hourly,&daily,candles.items);
  Require(candles.count==3 && hourly==2 && daily==1,"mixed chunk advances both cursors");
  fortis::testing::TemporaryKv storage;pr::PriceSeriesStore store(storage.kv);
  Require(pr::CandleAggregator::Store(store,"usd","bitcoin",candles,86400000)==pr::PriceSeriesStoreStatus::kStored,"persist mixed resolutions");
  pr::StoredPriceSeriesRepository repository(store);pr::PriceSeriesCandle out[4];size_t count=0;
  Require(repository.ReadWindow(pr::PriceSeriesInterval::k1h,"bitcoin",0,3600000,3600000,86400000,out,4,&count)==pr::PriceSeriesReadStatus::kFound && count==2 && out[1].close==3,"repository reads stored aggregation");
  pr::history_batch::HistoryWindow window{3600,0,20};uint8_t bitmap[3]{};
  for(size_t bit=0;bit<20;bit+=2) bitmap[bit/8]|=static_cast<uint8_t>(1u<<(bit%8));
  int64_t planned[8][2]{};Require(pr::HistoryBackfillPlanner::Plan(window,bitmap,nullptr,planned)==1 && planned[0][0]==0 && planned[0][1]==72000,"over-eight gaps collapse to full aligned window");
}
void history_window_boundaries() {
  namespace history = pr::history_batch;
  constexpr int64_t hour = 3600;
  const auto window = history::MakeHistoryWindow(1, 4 * hour, hour);
  Require(window.first_bucket == hour && window.expected == 3, "round start up and exclude end bucket");
  pr::PriceSeriesCandle candles[] = {{.ts = 0}, {.ts = hour * 1000}, {.ts = 3 * hour * 1000},
                                    {.ts = 4 * hour * 1000}, {.ts = 5 * hour * 1000}};
  uint8_t bitmap[1] = {0xff};
  history::MarkHistoryBuckets(window, candles, std::size(candles), bitmap);
  Require(bitmap[0] == 0x0d, "mark the inclusive end for provenance and ignore outlying candles");
  Require(history::HistoryAnyBucketMissing(window, bitmap), "find the missing interior bucket");
  Require(history::CountInitiallyCached(window, bitmap, candles, std::size(candles)) == 3,
          "count cached points, including the inclusive end");
  int64_t gaps[history::kHistoryMaxGaps][2]{};
  Require(history::PlanHistoryGaps(window, bitmap, nullptr, gaps) == 1 &&
          gaps[0][0] == 2 * hour && gaps[0][1] == 3 * hour, "backfill only the missing bucket");
  Require(!history::HistoryAnyBucketMissing(history::MakeHistoryWindow(1, hour, hour), bitmap),
          "empty window has no missing bucket");
}

void history_availability() {
  namespace history = pr::history_batch;
  fortis::testing::TemporaryKv storage;
  pr::PriceSeriesStore series(storage.kv);
  history::HistoryAvailability availability;
  constexpr int64_t day = 86'400'000;
  Require(history::ReadHistoryAvailability(series, "bitcoin", 2 * day, &availability) && !availability.any(),
          "missing series has no availability");
  Require(history::ReadHistoryAvailability(series, "invalid/id", 2 * day, &availability) && !availability.any(),
          "an unstorable history ID reads as empty");
  const pr::PriceSeriesCandleInput daily{.ts = 0, .open = 2, .high = 2, .low = 2, .close = 2};
  const pr::PriceSeriesCandleInput hourly{.ts = day, .open = 3, .high = 3, .low = 3, .close = 3};
  Require(series.UpsertCandles(pr::PriceSeriesInterval::k1d, "usd", "bitcoin", &daily, 1, 2 * day) ==
              pr::PriceSeriesStoreStatus::kStored &&
          series.UpsertCandles(pr::PriceSeriesInterval::k1h, "usd", "bitcoin", &hourly, 1, 2 * day) ==
              pr::PriceSeriesStoreStatus::kStored, "seed a candle in each resolution");
  Require(history::ReadHistoryAvailability(series, "bitcoin", 2 * day, &availability) &&
          availability.daily && availability.hourly && availability.from() == 0 && availability.to() == 86'400,
          "availability combines both stored resolutions in seconds");
  storage.kv.Close();
  Require(!history::ReadHistoryAvailability(series, "bitcoin", 2 * day, &availability),
          "a storage failure stays distinct from an empty series");
}

void history_response_contract() {
  namespace history = pr::history_batch;
  using fortis::codec::history_batch::OutBuffer;
  const pr::PriceSeriesCandle candle{.ts = 0, .close = 2.5, .volume = 0, .has_volume = true};
  history::HistoryView view{.source_id = "bitcoin", .candles = &candle, .count = 1,
                            .hit = false, .has_timestamp = true};
  uint8_t bytes[512]{};
  OutBuffer json{bytes, sizeof(bytes)};
  history::AppendHistoryJson(json, view);
  constexpr std::string_view expected =
      R"({"id":"bitcoin","interval":"1h","points":[[0,2.5]],"volumes":[[0,0]],"cache":{"hit":false,"timestamp":"1970-01-01T00:00:00.000Z"},"coverage":{"cachedPoints":0,"fetchedPoints":1},"window":{"from":0,"to":0,"days":1},"availability":{"from":null,"to":null,"days":0,"resolutions":[]}})";
  Require(json.ok && std::string_view(reinterpret_cast<const char*>(bytes), json.used) == expected,
          "JSON keeps zero timestamp and volume distinct from absent availability");

  OutBuffer proto{bytes, sizeof(bytes)};
  history::AppendHistoryProto(proto, view);
  // PriceWindow has explicit-presence zero bounds. The epoch volume point's
  // two implicit defaults produce an empty message, but that point is present.
  const uint8_t zero_volume[] = {0x22, 0x00};
  const uint8_t zero_window[] = {0x3a, 0x0d, 0x08, 0x00, 0x10, 0x00,
                                0x19, 0, 0, 0, 0, 0, 0, 0xf0, 0x3f};
  using fortis::codec::proto_wire::Reader;
  Reader reader(bytes, proto.used);
  size_t volume_offset = 0, window_offset = 0;
  while (reader.pos() < proto.used) {
    const size_t offset = reader.pos();
    uint32_t field = 0, type = 0;
    Require(reader.Tag(&field, &type) && reader.Skip(type, field), "valid protobuf field");
    if (field == 4 && reader.pos() - offset == sizeof(zero_volume)) volume_offset = offset;
    if (field == 7 && reader.pos() - offset == sizeof(zero_window)) window_offset = offset;
  }
  Require(proto.ok && volume_offset && memcmp(bytes + volume_offset, zero_volume, sizeof(zero_volume)) == 0,
          "protobuf preserves the zero volume point");
  Require(window_offset && memcmp(bytes + window_offset, zero_window, sizeof(zero_window)) == 0,
          "protobuf emits both optional zero bounds");
}

void ohlc_codec_contract() {
  namespace ohlc = pr::ohlc;
  std::vector<fortis::codec::BoundedJsonToken> tokens(fortis::codec::kBoundedJsonMaxTokens);
  pr::PriceSeriesCandle rows[2]{};
  size_t count = 0;
  const auto parse = [&](std::string_view body, std::span<pr::PriceSeriesCandle> output) {
    return ohlc::ParseProvider({reinterpret_cast<const uint8_t*>(body.data()), body.size()}, output, tokens, count);
  };
  using Result = ohlc::ProviderBody;
  Require(parse("{", rows) == Result::kUnparseable && count == 0, "only invalid JSON requests a retry");
  Require(parse("{}", rows) == Result::kNotArray && count == 0, "valid non-array maps to an empty chart");
  Require(parse("[[1.5,1,2,0,1]]", rows) == Result::kRefused && count == 0, "reject fractional timestamps");
  Require(parse("[[1,1,2,0,1],[2,1,2,0,1]]", std::span(rows).first(1)) == Result::kRefused && count == 0,
          "refuse insufficient row capacity without publishing a partial chart");
  Require(parse("[[1700000000123,1,2,0,1.5]]", rows) == Result::kRows && count == 1 && rows[0].close == 1.5,
          "decode the wallet's epoch-millisecond series");

  char json[192]{};
  uint8_t protobuf[128]{};
  size_t length = 0;
  const std::span candles(rows, count);
  Require(ohlc::EncodeJson(candles, true, rows[0].ts, json, length) &&
              std::string_view(json, length) ==
                  R"({"points":[[1700000000123,1,2,0,1.5]],"cache":{"hit":true,"timestamp":"2023-11-14T22:13:20.123Z"}})",
          "JSON preserves field order, timestamp precision and provenance");
  Require(ohlc::EncodeProto({}, false, -1, protobuf, length) && length == 2 &&
              protobuf[0] == 0x12 && protobuf[1] == 0, "an empty live protobuf series still has a cache message");
  Require(!ohlc::EncodeJson(candles, false, -1, std::span(json).first(1), length) && length == 0 &&
              !ohlc::EncodeProto(candles, false, -1, std::span(protobuf).first(1), length) && length == 0,
          "truncation is refused in both formats");
}

fortis::base::FileDescriptor dispatch_price_request(fortis::http::HttpRouter& router, const std::string& request) {
  int sockets[2];
  Require(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0, "make the history HTTP socket pair");
  fortis::base::FileDescriptor server(sockets[0]), peer(sockets[1]);
  const timeval timeout{5, 0};
  Require(setsockopt(peer.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0,
          "bound the HTTP reply read");
  Require(send(peer.get(), request.data(), request.size(), 0) == static_cast<ssize_t>(request.size()),
          "send the HTTP request");
  if (router.Dispatch(server.get(), "127.0.0.1")) (void)server.release();
  return peer;
}

std::string read_price_response(const fortis::base::FileDescriptor& peer) {
  std::string response;
  char buffer[4096];
  ssize_t length;
  while ((length = recv(peer.get(), buffer, sizeof(buffer), 0)) > 0)
    response.append(buffer, static_cast<size_t>(length));
  Require(length == 0, "read the whole HTTP response");
  return response;
}

struct AsyncOhlc final : pr::OhlcRequestSource {
  bool accept = true;
  uint64_t submissions = 0;
  uint64_t cancelled = 0;

  bool Submit(const char*, int days, uint64_t, pr::OhlcProviderCompletionFn done,
              void* context, uint64_t* id, bool background) override {
    Require(!completion_ && days == 7 && !background, "OHLC requests use the foreground provider lane");
    ++submissions;
    if (!accept) return false;
    completion_ = done;
    context_ = context;
    *id = submissions;
    return true;
  }
  bool Cancel(uint64_t id) override { cancelled = id; return true; }
  void Finish(const pr::OhlcProviderResult& result, std::string_view body = {}) {
    Require(completion_ != nullptr, "finish an accepted OHLC request");
    const auto done = completion_;
    completion_ = nullptr;
    done(context_, result, reinterpret_cast<const unsigned char*>(body.data()), body.size());
  }

 private:
  pr::OhlcProviderCompletionFn completion_ = nullptr;
  void* context_ = nullptr;
};

struct AsyncHistory final : pr::HistoryGapSource {
  pr::PriceHistoryOwnerSubmitStatus admission = pr::PriceHistoryOwnerSubmitStatus::kAccepted;
  std::vector<std::array<int64_t, 2>> gaps;
  uint64_t cancelled = 0;

  pr::PriceHistoryOwnerSubmitStatus Submit(const char* coin, const char* source, const char* fiat,
      pr::PriceSeriesInterval interval, int64_t from, int64_t to, uint64_t,
      pr::PriceHistoryOwnerCompletionFn done, void* context, uint64_t* id) override {
    Require(!completion_ && std::string_view(coin) == "bitcoin" && std::string_view(source) == "bitcoin" &&
                std::string_view(fiat) == "usd" && interval == pr::PriceSeriesInterval::k1h,
            "submit an uncovered hourly Bitcoin gap");
    gaps.push_back({from, to});
    if (admission == pr::PriceHistoryOwnerSubmitStatus::kAccepted) {
      completion_ = done;
      context_ = context;
      *id = gaps.size();
    }
    return admission;
  }
  bool Cancel(uint64_t id) override { cancelled = id; return true; }
  void Finish(pr::PriceHistoryOwnerResultStatus status) {
    Require(completion_ != nullptr, "finish an accepted history request");
    const auto done = completion_;
    completion_ = nullptr;
    done(context_, {.request_id = gaps.size(), .status = status});
  }

 private:
  pr::PriceHistoryOwnerCompletionFn completion_ = nullptr;
  void* context_ = nullptr;
};

struct OhlcTestTime final : fortis::base::Clock, fortis::base::JitterSource {
  int64_t now = 1'700'000'000'000;
  int64_t NowMs() override { return now; }
  bool Sample(double* sample) override { *sample = 0.5; return true; }
};

struct AsyncPriceReads {
  AsyncOhlc ohlc;
  AsyncHistory history;
  OhlcTestTime time;
  const pr::PriceHistoryRouteSeams seams{.ohlc_clock = &time, .ohlc_jitter = &time};
  fortis::http::HttpResponseHandoff handoff;
  fortis::http::HttpRouter router;
  pr::PriceHistoryRouteContext context;
  std::string authorization;

  AsyncPriceReads(pr::PriceSeriesStore& series, fortis::storage::KvStore& kv, const std::string& auth)
      : context{.series = &series, .owner = &history, .ohlc_owner = &ohlc, .kv = &kv,
                .handoff = &handoff, .seams = &seams}, authorization(auth) {
    Require(handoff.Start(), "start async price response handoff");
    router.SetResponseHandoff(&handoff);
    Require(pr::RegisterPriceHistoryReadRoutes(router, &context), "register async price reads");
  }
  ~AsyncPriceReads() { handoff.Stop(); }

  fortis::base::FileDescriptor Get(const std::string& path) {
    return dispatch_price_request(router, "GET " + path + " HTTP/1.1\r\nHost: local\r\nConnection: close\r\n" +
                                  authorization + "\r\n");
  }
};

void check_ohlc_failures(AsyncPriceReads& reads) {
  namespace policy = fortis::discovery;
  const std::string busy = "/v1/prices/ohlc?id=unit-busy&days=7";
  auto queue = reads.Get(busy);
  reads.ohlc.Finish({.retry_after_ms = 2100, .cancelled = true, .lane_rejected = true});
  const auto rate_limited = read_price_response(queue);
  Require(rate_limited.starts_with("HTTP/1.1 429 ") && rate_limited.find("Retry-After: 3\r\n") != std::string::npos,
          "lane refusal rounds up its retry time");
  reads.time.now += policy::kOhlcMissBusyHoldMs - 1;
  Require(read_price_response(reads.Get(busy)).find("Retry-After: 3\r\n") != std::string::npos &&
              reads.ohlc.submissions == 1, "replay a lane refusal without resubmitting");
  ++reads.time.now;
  auto timeout = reads.Get(busy);
  reads.ohlc.Finish({.cancelled = true, .deadline_exceeded = true});
  Require(read_price_response(timeout).starts_with("HTTP/1.1 502 "), "provider deadline is a gateway failure");
  reads.time.now += policy::kOhlcMissFailureHoldMs - 1;
  Require(read_price_response(reads.Get(busy)).starts_with("HTTP/1.1 502 ") && reads.ohlc.submissions == 2,
          "replay a deadline failure through the final millisecond of its hold");
  ++reads.time.now;
  auto retry = reads.Get(busy);
  constexpr std::string_view rows = "[[1700000000000,2,3,1,2.5]]";
  reads.ohlc.Finish({.http_status = 200}, rows);
  Require(read_price_response(retry).find(rows) != std::string::npos && reads.ohlc.submissions == 3,
          "retry succeeds at the exact hold boundary");

  reads.time.now += policy::kOhlcCacheFreshMs;
  Require(read_price_response(reads.Get(busy)).find(rows) != std::string::npos && reads.ohlc.submissions == 4,
          "serve stale rows while refreshing");
  reads.ohlc.Finish({.http_status = 200}, "[[1,2]]");
  reads.time.now += policy::kOhlcRevalidateFailureBackoffMs - 1;
  Require(read_price_response(reads.Get(busy)).find(rows) != std::string::npos && reads.ohlc.submissions == 4,
          "malformed refresh preserves stale rows and enters backoff");
  ++reads.time.now;
  Require(read_price_response(reads.Get(busy)).find(rows) != std::string::npos && reads.ohlc.submissions == 5,
          "revalidation resumes at the backoff boundary");
  reads.ohlc.Finish({.http_status = 200}, "[]");

  const std::string down = "/v1/prices/ohlc?id=unit-down&days=7";
  reads.ohlc.accept = false;
  Require(read_price_response(reads.Get(down)).starts_with("HTTP/1.1 503 "), "refused admission returns 503");
  reads.ohlc.accept = true;
  auto stopped = reads.Get(down);
  reads.ohlc.Finish({.cancelled = true});
  Require(read_price_response(stopped).starts_with("HTTP/1.1 503 "), "provider shutdown returns 503 without a hold");
  auto offline = reads.Get(down);
  reads.ohlc.Finish({.transport_error = true});
  Require(read_price_response(offline).starts_with("HTTP/1.1 502 ") && reads.ohlc.submissions == 8,
          "transport failure follows a fresh submission after shutdown");
}

void check_history_failures(AsyncPriceReads& reads, int64_t ts_seconds) {
  using Admission = pr::PriceHistoryOwnerSubmitStatus;
  using Completion = pr::PriceHistoryOwnerResultStatus;
  constexpr int64_t hour = 3600;
  const std::string target = "/v1/prices/history?id=bitcoin&from=" + std::to_string(ts_seconds - hour) +
                             "&to=" + std::to_string(ts_seconds + 2 * hour);
  const auto retained = [&](const std::string& response) {
    return response.starts_with("HTTP/1.1 200 ") &&
           response.find("\"points\":[[" + std::to_string(ts_seconds) + ",2.5]]") != std::string::npos &&
           response.find("\"cachedPoints\":1,\"fetchedPoints\":0") != std::string::npos;
  };
  auto partial = reads.Get(target);
  Require(reads.history.gaps.size() == 1 && reads.history.gaps.front() == std::array{ts_seconds - hour, ts_seconds},
          "defer the first missing history gap");
  reads.history.Finish(Completion::kUpstreamFailure);
  Require(reads.history.gaps.size() == 2 && reads.history.gaps.back() == std::array{ts_seconds + hour, ts_seconds + 2 * hour},
          "a failed gap leaves the next gap eligible");
  reads.history.Finish(Completion::kTimeout);
  Require(retained(read_price_response(partial)), "backfill failures retain the stored candle and provenance");
  reads.history.admission = Admission::kBusy;
  Require(retained(read_price_response(reads.Get(target))) && reads.history.gaps.size() == 3,
          "backfill lane busy ends the plan with retained history");
  reads.history.admission = Admission::kInvalidRequest;
  Require(retained(read_price_response(reads.Get(target))) && reads.history.gaps.size() == 5,
          "invalid gap admission is skipped for each gap");
  reads.history.admission = Admission::kStopping;
  Require(read_price_response(reads.Get(target)).starts_with("HTTP/1.1 503 ") && reads.history.gaps.size() == 6,
          "stopping owner returns 503 without submitting another gap");
  reads.history.admission = Admission::kAccepted;
  auto shutdown = reads.Get(target);
  reads.history.Finish(Completion::kShutdown);
  Require(read_price_response(shutdown).starts_with("HTTP/1.1 503 ") && reads.history.gaps.size() == 7,
          "asynchronous owner shutdown returns 503");

  auto pending_history = reads.Get(target);
  auto pending_ohlc = reads.Get("/v1/prices/ohlc?id=unit-cancel&days=7");
  reads.handoff.Stop();
  Require(reads.history.cancelled == reads.history.gaps.size() && reads.ohlc.cancelled == reads.ohlc.submissions,
          "handoff shutdown cancels the exact outstanding requests");
  reads.history.Finish(Completion::kCancelled);
  reads.ohlc.Finish({.cancelled = true});
  Require(read_price_response(pending_history).empty() && read_price_response(pending_ohlc).empty(),
          "late callbacks after cancellation do not write an HTTP response");
}

void history_http_contract() {
  fortis::testing::TemporaryDirectory auth_directory;
  fortis::storage::RuntimeKvSetDirectory(auth_directory.path());
  auto* auth_store = fortis::storage::RuntimeKvStore();
  Require(auth_store != nullptr, "open the synthetic credential store");
  fortis::auth::DeviceAuthStore auth(auth_store);
  fortis::auth::DeviceCredentials credentials;
  const int64_t now = fortis::base::SystemClock().NowMs();
  Require(auth.EnrollDevelopment(fortis::auth::DevicePlatform::Ios, "1.0", 3, now, 3600000, &credentials),
          "enroll a synthetic wallet");
  fortis::testing::TemporaryKv storage;
  pr::PriceSeriesStore series(storage.kv);
  constexpr int64_t hour = 3'600'000;
  const int64_t ts = (now / hour - 2) * hour;
  const pr::PriceSeriesCandleInput candle{.ts = ts, .open = 2, .high = 3, .low = 1, .close = 2.5};
  Require(series.UpsertCandles(pr::PriceSeriesInterval::k1h, "usd", "bitcoin", &candle, 1, now) ==
              pr::PriceSeriesStoreStatus::kStored, "seed one hourly candle");

  pr::PriceHistoryRouteContext context{.series = &series};
  fortis::http::HttpRouter router;
  Require(pr::RegisterPriceHistoryReadRoutes(router, &context), "register stored price reads");
  const std::string auth_header = std::string("Authorization: Bearer ") + credentials.token + "\r\n";
  const std::string target = "/v1/prices/history?id=bitcoin&from=" + std::to_string(ts / 1000) +
                             "&to=" + std::to_string((ts + hour) / 1000);
  const auto request = [&](std::string_view method, const std::string& path, std::string_view headers) {
    return read_price_response(dispatch_price_request(router, std::string(method) + " " + path +
                      " HTTP/1.1\r\nHost: local\r\nConnection: close\r\n" + std::string(headers) + "\r\n"));
  };
  Require(request("GET", target, "").starts_with("HTTP/1.1 401 "), "history requires wallet credentials");
  Require(request("GET", "/v1/prices/history?id=bitcoin&from=0&to=1", auth_header).starts_with("HTTP/1.1 400 "),
          "history rejects a nonpositive timestamp");

  const auto json = request("GET", target, auth_header);
  const size_t json_end = json.find("\r\n\r\n");
  Require(json.starts_with("HTTP/1.1 200 ") && json_end != std::string::npos, "return the cached history");
  Require(json.find("\"points\":[[" + std::to_string(ts / 1000) + ",2.5]]", json_end) != std::string::npos &&
              json.find("\"cachedPoints\":1,\"fetchedPoints\":0", json_end) != std::string::npos,
          "serialize the stored candle and its provenance");
  const auto proto = request("GET", target, auth_header + "Accept: application/protobuf\r\n");
  const size_t proto_end = proto.find("\r\n\r\n");
  Require(proto.starts_with("HTTP/1.1 200 ") && proto_end != std::string::npos &&
              proto.find("Content-Type: application/protobuf\r\n") < proto_end && proto.size() > proto_end + 4,
          "negotiate protobuf for the wallet client");
  const auto* payload = reinterpret_cast<const uint8_t*>(proto.data() + proto_end + 4);
  const size_t payload_length = proto.size() - proto_end - 4;
  fortis::codec::proto_wire::Reader history(payload, payload_length);
  size_t points = 0;
  while (history.pos() < payload_length) {
    uint32_t field = 0, wire = 0;
    Require(history.Tag(&field, &wire), "read a history protobuf tag");
    if (field != 3) {
      Require(history.Skip(wire, field), "skip a non-point history field");
      continue;
    }
    uint32_t length = 0;
    Require(history.MessageLength(&length), "read the PricePoint length");
    const size_t point_end = history.pos() + length;
    fortis::codec::proto_wire::Reader::Frame point(history, point_end);
    uint32_t timestamp = 0;
    double price = 0;
    Require(point.ok() && history.Tag(&field, &wire) && field == 1 && history.Uint32(&timestamp) &&
                timestamp == ts / 1000 && history.Tag(&field, &wire) && field == 2 &&
                history.Double(&price) && price == 2.5 && history.pos() == point_end,
            "decode the seeded price point from the node's HTTP response");
    ++points;
  }
  Require(points == 1, "the protobuf history contains exactly one point");
  const auto head = request("HEAD", target, auth_header);
  Require(head.starts_with("HTTP/1.1 200 ") && head.ends_with("\r\n\r\n"), "HEAD omits the history body");
  const auto local_ohlc = request("GET",
      "/v1/prices/ohlc?id=spl%3ASo11111111111111111111111111111111111111112&days=7", auth_header);
  Require(local_ohlc.starts_with("HTTP/1.1 200 ") && local_ohlc.find("\"points\":[]") != std::string::npos,
          "missing local OHLC data returns an empty series");
  Require(request("GET", "/v1/prices/ohlc?id=bitcoin&days=7", auth_header).starts_with("HTTP/1.1 503 "),
          "a provider-only OHLC request reports an absent owner");
  AsyncPriceReads async(series, storage.kv, auth_header);
  check_ohlc_failures(async);
  check_history_failures(async, ts / 1000);
  auth_store->Close();
}

void provider_costs() {
  fortis::testing::JsonArena storage;
  auto& arena = storage.get();
  const auto* estimate = Parse(arena,
      R"({"feeCosts":[{"amountUSD":"1.25"},{"usdAmount":-4},null],)"
      R"("gasCosts":[{"amount":"9007199254740993","amountUSD":null,"amountUsd":"0.5"},{"amount":"9"},{"amount":"-1"}]})");
  double usd = 0;
  Require(cc::SumUsdCosts(estimate, &usd) && usd == 1.75, "sum valid USD fees and gas aliases");
  const char* raw = cc::SumRawNetworkCosts(arena, estimate);
  Require(raw && std::string_view(raw) == "9007199254741002", "gas units retain precision above double's safe range");

  const auto* absent = Parse(arena, R"({"feeCosts":[{"amountUSD":"unknown"}],"gasCosts":[{"amount":"-1"}]})");
  Require(!cc::SumUsdCosts(absent, &usd) && usd == 1.75 && !cc::SumRawNetworkCosts(arena, absent),
          "unknown costs stay absent and leave the USD output untouched");
}

void provider_form_encoding() {
  fortis::testing::JsonArena storage;
  auto& arena = storage.get();
  const cc::QueryPair pairs[] = {
      {"asset name", tj::Str(arena, "A+B & C/€")},
      {"tag", Parse(arena, R"("\ud800")")},
      {"tag", nullptr},
  };
  uint8_t bytes[100]{};
  tj::OutBuffer output{bytes, sizeof(bytes)};
  constexpr std::string_view expected = "asset+name=A%2BB+%26+C%2F%E2%82%AC&tag=%EF%BF%BD&tag=";
  Require(cc::FormEncode(pairs, std::size(pairs), output) &&
          std::string_view(reinterpret_cast<const char*>(bytes), output.used) == expected,
          "form encoding keeps repeated parameters and applies UTF-8 replacement");
  tj::OutBuffer short_output{bytes, expected.size() - 1};
  Require(!cc::FormEncode(pairs, std::size(pairs), short_output), "form encoding reports a short output buffer");
}

class LifiTransport final : public fortis::chains::ChainTransport {
 public:
  struct Reply {
    fortis::chains::CallFailure failure = fortis::chains::CallFailure::kNone;
    int status = 200;
    const char* json = nullptr;
    uint32_t retry_after_ms = 0;
  };
  std::vector<Reply> replies;
  std::vector<std::string> paths;

  void Run(fortis::chains::Call* calls, size_t count, tj::Arena& arena, uint64_t deadline) override {
    Require(count == 1 && paths.size() < replies.size(), "expected one queued LI.FI request");
    auto& call = calls[0];
    Require(deadline == 9000 && call.timeout_ms == 12000 && call.kind == fortis::chains::CallKind::kGet &&
                call.url_count == 1 && std::string_view(call.urls[0]) == "https://li.quest" &&
                std::string_view(call.lane) == "lifi", "LI.FI request uses the expected lane and deadline");
    Require(call.header_count == 1 && std::string_view(call.headers[0].name) == "x-lifi-api-key" &&
                std::string_view(call.headers[0].value) == "fixture-lifi", "send only the LI.FI fixture header");
    const Reply& reply = replies[paths.size()];
    paths.emplace_back(call.path);
    call.failure = reply.failure;
    call.http_status = reply.status;
    call.retry_after_ms = reply.retry_after_ms;
    if (reply.json) call.value = Parse(arena, reply.json);
  }
};

struct LifiFixture {
  fortis::testing::JsonArena storage;
  tj::Arena& arena = storage.get();
  Clock clock;
  LifiTransport transport;
  cc::ProviderSettings settings{};
  cc::ProviderContext context{.transport = &transport, .settings = &settings, .clock = &clock,
                              .deadline_ms = 9000};

  LifiFixture() {
    settings.lifi_configured = true;
    snprintf(settings.lifi_api_key, sizeof(settings.lifi_api_key), "%s", "fixture-lifi");
  }
};

void lifi_quote_contract() {
  LifiFixture fixture;
  auto& arena = fixture.arena;
  fixture.transport.replies = {
      {.json = R"({"id":"quote-1","estimate":{"toAmount":"9007199254740995","toAmountMin":"9007199254740993"},"transactionRequest":{"to":"0x0000000000000000000000000000000000000001","data":"0x1234"}})"},
      {.json = R"({"estimate":{"toAmount":"2"}})"},
      {.json = R"({"estimate":{"toAmount":"2","toAmountMin":"3"}})"},
      {.json = R"({"estimate":{"toAmount":"2","toAmountMin":"1"},"action":{"toChainId":7}})"},
      {.failure = fortis::chains::CallFailure::kLaneBusy, .status = 0, .retry_after_ms = 2500},
  };
  const cc::QuoteRequest request{
      .from = {tj::Str(arena, "1"), tj::Str(arena, "native"), 18, tj::Str(arena, "from")},
      .to = {tj::Str(arena, "10"), tj::Str(arena, "native"), 18, tj::Str(arena, "to")},
      .amount_in = tj::Str(arena, "9007199254740999"),
  };
  cc::Value* routes = nullptr;
  Require(cc::kLifiProvider.Quote(fixture.context, arena, request, &routes).failure == cc::Failure::kNone &&
              tj::IsArray(routes) && routes->count == 1, "accept a valid quote");
  const auto* route = routes->items[0];
  Require(cc::Is(tj::Get(route, "amountOut"), "9007199254740995") &&
              cc::Is(tj::Get(route, "amountOutMin"), "9007199254740993"),
          "keep output and its minimum as exact decimal strings");
  Require(fixture.transport.paths[0].find("fromAmount=9007199254740999") != std::string::npos,
          "send the exact input amount");
  for (size_t index = 1; index <= 3; ++index) {
    routes = nullptr;
    Require(cc::kLifiProvider.Quote(fixture.context, arena, request, &routes).failure == cc::Failure::kNone &&
                tj::IsArray(routes) && routes->count == 0,
            "discard incomplete, inverted or mismatched provider quotes");
  }
  const auto busy = cc::kLifiProvider.Quote(fixture.context, arena, request, &routes);
  Require(busy.failure == cc::Failure::kLaneBusy && busy.retry_after_ms == 2500,
          "preserve provider back-pressure");
}

void lifi_status_retry() {
  LifiFixture fixture;
  auto& arena = fixture.arena;
  fixture.transport.replies = {
      {.failure = fortis::chains::CallFailure::kAnswer, .status = 400},
      {.json = R"({"status":"DONE","substatus":"REFUNDED"})"},
      {.failure = fortis::chains::CallFailure::kAnswer, .status = 401},
  };
  const cc::StatusRequest request{
      .tx_hash = tj::Str(arena, "fixture-transfer"), .from_chain_id = tj::Str(arena, "1"),
      .to_chain_id = tj::Str(arena, "10"), .bridge_id = tj::Str(arena, "old-bridge"),
  };
  cc::Value* status = nullptr;
  Require(cc::kLifiProvider.Status(fixture.context, arena, request, &status).failure == cc::Failure::kNone &&
              cc::Is(tj::Get(status, "state"), "refunded"), "recover from a stale bridge hint and retain refund state");
  Require(fixture.transport.paths.size() == 2 &&
              fixture.transport.paths[0].find("bridge=old-bridge") != std::string::npos &&
              fixture.transport.paths[1].find("bridge=") == std::string::npos,
          "retry a 400 exactly once without the bridge hint");
  Require(cc::kLifiProvider.Status(fixture.context, arena, request, &status).failure == cc::Failure::kError &&
              fixture.transport.paths.size() == 3, "an unauthorized upstream response is not retried");
}

struct Exchange final : cc::ExchangeProvider {
  const char* id;mutable size_t quotes=0,statuses=0;mutable bool prepared=false;
  explicit Exchange(const char* name):id(name){}
  const char* Id() const override{return id;}const char* Name() const override{return id;}
  const char* Website() const override{return "https://example.com";}const char* Custody() const override{return "non-custodial";}
  cc::Outcome Quote(cc::ProviderContext&,cc::Arena& arena,const cc::QuoteRequest& request,cc::Value** out) const override {
    ++quotes;prepared=request.prepare;*out=Parse(arena,R"([{"id":"first","amountOutMin":"10000000000000000001","amountOut":"10000000000000000002","feeUsd":null,"etaSeconds":null}])");return cc::Outcome::Ok();
  }
  cc::Outcome Status(cc::ProviderContext&,cc::Arena& arena,const cc::StatusRequest&,cc::Value** out) const override {
    ++statuses;*out=Parse(arena,R"({"status":"pending"})");return cc::Outcome::Ok();
  }
};
void exchange_workflows() {
  Exchange a("z-provider"),b("a-provider");const cc::ExchangeProvider* providers[]{&a,&b};cc::ExchangeProviderRegistry registry(providers,2);
  Require(registry.Index("a-provider",10)==1 && &registry.At(99)==&b,"registry lookup and last-index fallback");size_t order[2];registry.ById(order);Require(order[0]==1 && order[1]==0,"directory order");
  cc::CrossChainQuoteService quotes(registry);cc::DepositTracker deposits(registry);fortis::testing::JsonArena arena;cc::ProviderContext context;cc::QuoteRequest request;cc::Value* results[2]{};
  Require(quotes.Quote(0,context,arena.get(),request,&results[0]).failure==cc::Failure::kNone && !a.prepared,"passive quote stays passive");
  request.prepare=true;quotes.Quote(1,context,arena.get(),request,&results[1]);Require(b.prepared,"explicit preparation propagated");
  tj::Set(arena.get(),results[1]->items[0],"id",tj::Str(arena.get(),"second"));
  const uint8_t indices[]{0,1};const bool configured[]{true,true};cc::Outcome outcomes[2]{};cc::QuoteInputs inputs{2,indices,configured,outcomes,results};cc::Value* output=nullptr;cc::ProviderSettings settings;
  Require(quotes.Aggregate(arena.get(),settings,inputs,&output),"aggregate fake providers");
  Require(cc::Is(tj::Get(output,"bestRouteId"),"first") && tj::Get(tj::Get(output,"routes")->items[1],"rank")->number==2,"big-integer ties preserve selection order");
  outcomes[0].failure=cc::Failure::kLaneBusy;Require(quotes.Aggregate(arena.get(),settings,inputs,&output) && cc::Is(tj::Get(output,"bestRouteId"),"second"),"failed provider isolated from successful quote");
  cc::StatusRequest status;cc::Value* tracked=nullptr;Require(deposits.Track(1,context,arena.get(),status,&tracked).failure==cc::Failure::kNone && b.statuses==1 && cc::Is(tj::Get(tracked,"status"),"pending"),"typed deposit status dispatch");
  Require(context.near_catalog==&deposits.Catalog(),"tracker owns catalog context");deposits.Catalog().arena=tj::GrowingArena(2*1024*1024);deposits.Catalog().loaded=true;
  Parse(deposits.Catalog().arena,"[]");
  deposits.Reset();deposits.Reset();
}
}
int main() {
  fortis::testing::UnitSuite suite;
  suite.Run("shared spot flights and generations",shared_flights);
  suite.Run("cancel shared spot waiter",cancel_waiter);
  suite.Run("spot deadline fallback",deadline_fallback);
  suite.Run("flight window/background capacity",flight_capacity);
  suite.Run("chunked history capacity",chunked_repository);
  suite.Run("history reader gaps and provenance",query_history);
  suite.Run("history cancellation callback lifetime",cancelled_history);
  suite.Run("candle aggregation/repository/planner",aggregate_candles);
  suite.Run("history bucket and gap boundaries", history_window_boundaries);
  suite.Run("history availability from the KV store", history_availability);
  suite.Run("history JSON and protobuf field presence", history_response_contract);
  suite.Run("OHLC provider and wallet codec contracts", ohlc_codec_contract);
  suite.Run("wallet history and OHLC HTTP reads", history_http_contract);
  suite.Run("provider fees and exact gas costs", provider_costs);
  suite.Run("provider form encoding", provider_form_encoding);
  suite.Run("LI.FI quote precision and invalid responses", lifi_quote_contract);
  suite.Run("LI.FI stale bridge status retry", lifi_status_retry);
  suite.Run("quote aggregation and deposit tracking",exchange_workflows);
  return suite.Finish("price_exchange_components_test");
}
