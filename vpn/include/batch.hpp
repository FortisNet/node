#pragma once
#include <sys/socket.h>
#include <array>
#include <cerrno>
#include <cstdint>
#include <span>

namespace vpn {
using Byte = unsigned char;
using Bytes = std::span<const Byte>;
constexpr size_t max_batch=32, max_packet=1500;
using Buffer=std::array<Byte,max_packet>;
struct Packet { uint16_t slot, length; };

class Pool {
  std::array<Buffer,max_batch> slots_{};
 public:
  Buffer& writable(size_t i) { return slots_.at(i); }
  Bytes view(Packet p) const {
    if (p.slot>=max_batch || p.length>max_packet) return {};
    return {slots_[p.slot].data(),p.length};
  }
};

struct Drain {
  size_t limit=4;
  void observe(size_t ready) {
    if (ready>=limit) limit=std::min(max_batch,limit*2);
    else if (ready<=limit/4) limit=std::max(size_t{1},limit/2);
  }
};

// Borrow the pool until the last pending message has been sent or discarded.
class Batch {
  std::array<iovec,max_batch> vectors_{};
  std::array<mmsghdr,max_batch> messages_{};
  size_t begin_=0,end_=0;
 public:
  Batch() {
    for(size_t i=0;i<max_batch;++i) {
      messages_[i].msg_hdr.msg_iov=&vectors_[i];
      messages_[i].msg_hdr.msg_iovlen=1;
    }
  }
  Batch(const Batch&)=delete;
  Batch& operator=(const Batch&)=delete;
  size_t pending() const { return end_-begin_; }
  bool enqueue(Pool& pool, Packet p) {
    if(end_==max_batch || pool.view(p).empty()) return false;
    vectors_[end_++]={pool.writable(p.slot).data(),p.length};
    return true;
  }
  int flush(int fd) {
    if(!pending()) return 0;
    const int n=sendmmsg(fd,messages_.data()+begin_,pending(),MSG_DONTWAIT|MSG_NOSIGNAL);
    if(n>0) {
      begin_+=n;
      if(begin_==end_) begin_=end_=0;
    }
    return n;
  }
  // Output borrows pool bytes until the next receive. Discard truncated datagrams.
  int receive(int fd,Pool& pool,std::span<Packet> out,size_t& dropped) {
    if(pending() || out.empty() || out.size()>max_batch) { errno=EINVAL; return -1; }
    for(size_t i=0;i<out.size();++i) {
      vectors_[i]={pool.writable(i).data(),max_packet};
      messages_[i].msg_hdr.msg_flags=0;
    }
    const int n=recvmmsg(fd,messages_.data(),out.size(),MSG_DONTWAIT,nullptr);
    if(n<0) return n;
    size_t used=0;
    for(int i=0;i<n;++i) {
      auto& msg=messages_[i];
      if(!msg.msg_len || msg.msg_len>max_packet || (msg.msg_hdr.msg_flags&MSG_TRUNC)) ++dropped;
      else out[used++]={uint16_t(i),uint16_t(msg.msg_len)};
    }
    return int(used);
  }
};
}
