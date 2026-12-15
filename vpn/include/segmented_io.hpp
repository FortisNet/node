#pragma once
#include "session.hpp"
#include <linux/udp.h>

namespace vpn::lab {
// One thread, one authenticated DTLS association. No key or plaintext access.
class SegmentedIo {
 public:
  struct Stats {
    uint64_t grouped = 0, split = 0, fallback = 0, discarded = 0;
  };
  using Sender = ssize_t (*)(int, const msghdr*, int);

 private:
  static constexpr size_t mtu = 1472;
  int fd_;
  Sender send_;
  bool collecting_ = false, gso_ = true, gro_ = false, failed_ = false;
  Stats stats_{};
  using Tx = std::array<Byte, mtu * max_batch>;
  std::unique_ptr<Tx> tx_;
  using Rx = std::array<Byte, 65536>;
  std::unique_ptr<Rx> rx_;
  bool gro_supported_ = true;
  size_t stride_ = 0, used_ = 0, offset_ = 0, available_ = 0, part_ = 0;
  explicit SegmentedIo(int fd, Sender sender) : fd_(fd), send_(sender) {}
  bool emit() {
    if (!used_) return true;
    auto bytes = std::exchange(used_, 0u);
    if (bytes > stride_ && gso_) {
      alignas(cmsghdr) unsigned char ctrl[CMSG_SPACE(sizeof(uint16_t))]{};
      iovec span{tx_->data(), bytes};
      msghdr msg{};
      msg.msg_iov = &span;
      msg.msg_iovlen = 1;
      msg.msg_control = ctrl;
      msg.msg_controllen = sizeof(ctrl);
      auto* c = CMSG_FIRSTHDR(&msg);
      c->cmsg_level = IPPROTO_UDP;
      c->cmsg_type = UDP_SEGMENT;
      c->cmsg_len = CMSG_LEN(sizeof(uint16_t));
      uint16_t step = stride_;
      std::memcpy(CMSG_DATA(c), &step, sizeof(step));
      auto n = send_(fd_, &msg, MSG_NOSIGNAL);
      if (n == ssize_t(bytes)) {
        stats_.grouped += bytes / stride_;
        return true;
      }
      // Only retry a rejected atomic send. Never duplicate a partial or
      // ambiguous send, and never ask OpenSSL to encrypt the data again.
      if (n >= 0 || (errno != ENOPROTOOPT && errno != EOPNOTSUPP && errno != EINVAL && errno != EMSGSIZE)) return false;
      gso_ = false;
      ++stats_.fallback;
    }
    for (size_t i = 0; i < bytes; i += stride_)
      if (send(fd_, tx_->data() + i, stride_, MSG_NOSIGNAL) != ssize_t(stride_)) return false;
    return true;
  }
  bool append(const char* data, size_t n) {
    if (!n || n > mtu || failed_) return false;
    if (used_ && (stride_ != n || used_ == max_batch * stride_) && !emit()) return false;
    stride_ = n;
    std::memcpy(tx_->data() + used_, data, n);
    used_ += n;
    return true;
  }
  int read_one(char* out, int capacity) {
    if (!pending()) {
      alignas(cmsghdr) unsigned char ctrl[CMSG_SPACE(sizeof(int))]{};
      // Ordinary datagrams land directly in the caller's buffer. Retain
      // only the unread tail when the kernel coalesces multiple datagrams.
      const size_t prefix = std::min<size_t>(mtu, std::max(capacity, 0));
      iovec spans[]{{out, prefix}, {rx_->data() + prefix, rx_->size() - prefix}};
      msghdr msg{};
      msg.msg_iov = spans;
      msg.msg_iovlen = 2;
      msg.msg_control = ctrl;
      msg.msg_controllen = sizeof(ctrl);
      auto n = recvmsg(fd_, &msg, 0);
      if (n < 0) return -1;
      auto step = segment_length(msg, n);
      if (!step || capacity < int(step)) {
        ++stats_.discarded;
        errno = EAGAIN;
        return -1;
      }
      available_ = n;
      offset_ = step;
      part_ = step;
      if (available_ > step) {
        const auto copied = std::min(available_, prefix) - step;
        if (copied) std::memcpy(rx_->data() + step, out + step, copied);
        stats_.split += (available_ + step - 1) / step;
      }
      return int(step);
    }
    size_t len = std::min(part_, available_ - offset_);
    if (capacity < int(len)) {
      offset_ = available_;
      ++stats_.discarded;
      errno = EAGAIN;
      return -1;
    }
    std::memcpy(out, rx_->data() + offset_, len);
    offset_ += len;
    return int(len);
  }
  using Owner = std::shared_ptr<SegmentedIo>;
  static SegmentedIo& state(BIO* b) { return **static_cast<Owner*>(BIO_get_data(b)); }
  static int read_cb(BIO* b, char* out, int len) {
    BIO_clear_retry_flags(b);
    auto& io = state(b);
    if (!io.gro_) {
      int n = BIO_read(BIO_next(b), out, len);
      BIO_copy_next_retry(b);
      return n;
    }
    if (!io.rx_) {
      io.rx_.reset(new (std::nothrow) Rx);
      if (!io.rx_) {
        errno = ENOMEM;
        return -1;
      }
    }
    int n = io.read_one(out, len);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) BIO_set_retry_read(b);
    return n;
  }
  static int write_cb(BIO* b, const char* in, int len) {
    BIO_clear_retry_flags(b);
    auto& io = state(b);
    if (io.failed_) return -1;
    if (!io.collecting_) {
      int n = BIO_write(BIO_next(b), in, len);
      BIO_copy_next_retry(b);
      return n;
    }
    if (len > 0 && io.append(in, len)) return len;
    io.failed_ = true;
    return -1;
  }
  static long ctrl_cb(BIO* b, int cmd, long arg, void* data) {
    if (cmd == BIO_CTRL_DUP) return 0;
    return BIO_next(b) ? BIO_ctrl(BIO_next(b), cmd, arg, data) : 0;
  }
  static int destroy(BIO* b) {
    auto* owner = static_cast<Owner*>(BIO_get_data(b));
    if (owner) {
      if ((*owner)->gro_) {
        int off = 0;
        setsockopt((*owner)->fd_, IPPROTO_UDP, UDP_GRO, &off, sizeof(off));
      }
      (*owner)->failed_ = true;
      (*owner)->fd_ = -1;
      delete owner;
    }
    return 1;
  }
  static BIO_METHOD* method() {
    static auto m = [] {
      std::unique_ptr<BIO_METHOD, decltype(&BIO_meth_free)> result(
          BIO_meth_new(BIO_get_new_index() | BIO_TYPE_FILTER, "FortisWire UDP"), BIO_meth_free);
      require(result && BIO_meth_set_read(result.get(), read_cb) && BIO_meth_set_write(result.get(), write_cb) &&
                  BIO_meth_set_ctrl(result.get(), ctrl_cb) && BIO_meth_set_destroy(result.get(), destroy),
              "UDP BIO method");
      return result;
    }();
    return m.get();
  }

 public:
  // A final segment may be shorter. Without metadata this is one datagram.
  static size_t segment_length(msghdr& msg, size_t bytes) {
    if (!bytes || bytes > 65535 || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) return 0;
    int stride = 0;
    for (auto* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
      if (stride || c->cmsg_level != IPPROTO_UDP || c->cmsg_type != UDP_GRO ||
          c->cmsg_len != CMSG_LEN(sizeof(stride)) || msg.msg_controllen < c->cmsg_len)
        return 0;
      std::memcpy(&stride, CMSG_DATA(c), sizeof(stride));
      if (stride <= 0 || size_t(stride) > bytes) return 0;
    }
    if (msg.msg_controllen && !stride) return 0;
    size_t len = stride ? size_t(stride) : bytes;
    return len <= mtu ? len : 0;
  }
  static Owner attach(Endpoint& endpoint, Sender sender = ::sendmsg, bool allow_gro = true) {
    auto* ssl = endpoint.ssl_.get();
    require(endpoint.ready() && sender, "authenticated endpoint required");
    require(endpoint.uses_datagram_bio(), "direct records cannot use UDP segmentation");
    auto* base = SSL_get_rbio(ssl);
    require(base && base == SSL_get_wbio(ssl) && BIO_method_type(base) == BIO_TYPE_DGRAM, "datagram BIO required");
    Owner io(new SegmentedIo(SSL_get_fd(ssl), sender));
    std::unique_ptr<BIO, decltype(&BIO_free_all)> filter(BIO_new(method()), BIO_free_all);
    require(filter && io->fd_ >= 0, "UDP BIO");
    BIO_set_data(filter.get(), new Owner(io));
    BIO_set_init(filter.get(), 1);
    require(BIO_up_ref(base) == 1, "retain datagram BIO");
    BIO_push(filter.get(), base);
    auto* top = filter.release();
    SSL_set_bio(ssl, top, top);
    if (allow_gro) io->enable_gro();
    return io;
  }
  // Never toggle GRO off mid-session. A queued aggregate can lose its
  // boundary metadata. Only release storage after consuming the last slice.
  void enable_gro() {
    if (failed_ || gro_ || !gro_supported_) return;
    rx_.reset(new (std::nothrow) Rx);
    int on = 1;
    gro_ = rx_ && setsockopt(fd_, IPPROTO_UDP, UDP_GRO, &on, sizeof(on)) == 0;
    if (!gro_) {
      gro_supported_ = false;
      rx_.reset();
    }
  }
  size_t reserved() const { return (tx_ ? sizeof(Tx) : 0) + (rx_ ? sizeof(Rx) : 0); }
  void idle() {
    require(!collecting_, "unfinished UDP batch");
    tx_.reset();
    if (!pending()) rx_.reset();
  }
  bool pending() const { return offset_ < available_; }
  const Stats& stats() const { return stats_; }
  bool begin() {
    require(!failed_ && !collecting_, "invalid UDP batch");
    if (!gso_) return false;
    if (!tx_) tx_.reset(new (std::nothrow) Tx);
    if (!tx_) {
      gso_ = false;
      return false;
    }
    collecting_ = true;
    return true;
  }
  bool finish() {
    if (!collecting_ || failed_) return false;
    collecting_ = false;
    failed_ = !emit();
    return !failed_;
  }
};
}  // namespace vpn::lab
