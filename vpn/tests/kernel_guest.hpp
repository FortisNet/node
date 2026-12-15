#pragma once
#if !defined(FW_AEGIS_LOOPBACK) || !defined(FW_REQUIRE_AEGIS) || defined(FW_AEGIS_LONDON)
#error "Kernel diagnostic requires strict loopback-only AEGIS"
#endif
#include <sys/reboot.h>
#include <sys/mount.h>
#include <fstream>
#include <thread>

namespace { namespace kernel_guest {
using namespace vpn;
using namespace vpn::lab;
constexpr Route to_peer{{192,0,2,1},{192,0,2,2}};
constexpr Route to_app{{192,0,2,2},{192,0,2,1}};

inline sockaddr_in address(uint32_t ip, unsigned port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(ip);
  a.sin_port = htons(port);
  return a;
}

// Reference client for the same one-packet IPv4 profile. The UDP peer and
// the sending application are identical in both arms of the guest experiment.
inline void forward(std::stop_token stop, Pair& pair, int tun) {
  Buffer out{};
  std::array<Byte,16384> scratch{};
  pollfd fds[]={{tun,POLLIN,0},{pair.link.a.fd(),POLLIN,0}};
  while (!stop.stop_requested()) {
    require(poll(fds,2,50)>=0,"reference poll");
    if (fds[0].revents & POLLIN) {
      const auto n=read(tun,out.data()+6,inner_mtu);
      require(n>0,"reference TUN read");
      auto record=encode_single_in_place(std::span(out).first(n+6),to_peer);
      // Ignore unrelated traffic such as IPv6 neighbour discovery.
      if (!record.empty()) require(pair.client.write(record),"reference transmit");
    }
    if (fds[1].revents & POLLIN) {
      auto data=pair.client.read(scratch);
      if (data.size()<6 || data[1]!=1 || read16(data,2)) continue;
      const auto decoded=decode(data,to_app);
      if (decoded.count!=1) continue;
      auto pkt=decoded.members[0];
      require(write(tun,pkt.data(),pkt.size())==ssize_t(pkt.size()),"reference receive");
    }
  }
}

inline void test(bool kernel) {
  File app(socket(AF_INET, SOCK_DGRAM, 0));
  ifreq req{};
  const char* name=kernel ? "fortiswire0" : "fwref0";
  auto up = [&](const char* device, bool on) {
    std::snprintf(req.ifr_name, IFNAMSIZ, "%s", device);
    req.ifr_flags = on ? IFF_UP : 0;
    return ioctl(app.fd, SIOCSIFFLAGS, &req) == 0;
  };
  require(up("lo", true), "loopback");
  Credentials c("client", device_suites()), s("server", device_suites());
  Pair pair(c,s);
  require(pair.establish() && pair.server.data_suite()==experimental::data_cipher,
          "strict DTLS AEGIS negotiation");
  const auto local=address(0xc0000201,40100), remote=address(0xc0000202,40101);
  // Capture one authentic reply before transferring receive ownership.
  // Its first delivery is valid. A forged high counter must not evict it.
  Buffer packet{}, captured{};
  auto ip=std::span<Byte>(packet).subspan(6,29);
  ip[0]=0x45; ip[8]=64; ip[9]=17;
  write16(ip,2,29);
  std::memcpy(ip.data()+12,&remote.sin_addr,4);
  std::memcpy(ip.data()+16,&local.sin_addr,4);
  write16(ip,10,checksum(ip.first(20)));
  write16(ip,20,40101); write16(ip,22,40100); write16(ip,24,9);
  ip[28]=0x7b;
  require(pair.server.write(encode_single_in_place(std::span(packet).first(35),to_app)) &&
          pair.link.a.readable(1500) && recv(pair.link.a.fd(),captured.data(),captured.size(),0)==56,
          "capture authenticated record");

  File device(open(kernel ? "/dev/fortiswire" : "/dev/net/tun",O_RDWR|O_CLOEXEC));
  if (kernel) {
    require(pair.offload_test_client(device.fd) && !pair.offload_test_client(device.fd),
            "handoff exactly once");
    device.reset();
  } else {
    std::snprintf(req.ifr_name,IFNAMSIZ,"%s",name);
    req.ifr_flags = IFF_TUN | IFF_NO_PI | IFF_TUN_EXCL;
    require(ioctl(device.fd,TUNSETIFF,&req)==0,"TUN");
  }
  require(up(name,true),"netdev open");
  req.ifr_mtu=inner_mtu;
  require(ioctl(app.fd,SIOCSIFMTU,&req)==0,"MTU");
  auto configure = [&](unsigned long op, sockaddr_in value) {
    std::memcpy(&req.ifr_addr,&value,sizeof value);
    require(ioctl(app.fd,op,&req)==0,"address");
  };
  configure(SIOCSIFADDR,local);
  configure(SIOCSIFNETMASK,address(0xffffff00,0));
  require(bind(app.fd,reinterpret_cast<const sockaddr*>(&local),sizeof local)==0,"bind app");
  std::exception_ptr failure;
  std::jthread worker;
  if (!kernel) worker=std::jthread([&](std::stop_token stop){
    try { forward(stop,pair,device.fd); }
    catch (const std::exception& e) { std::fprintf(stderr,"FWLAB-FAIL reference %s\n",e.what()); failure=std::current_exception(); }
  });
  std::array<Byte,16384> scratch{};
  Buffer payload{}, result{}, reply{};
  auto deliver = [&](int timeout) {
    pollfd p{app.fd,POLLIN,0};
    int n=poll(&p,1,timeout);
    require(n>=0,"poll");
    if (!n) return ssize_t(-1);
    auto received=recv(app.fd,result.data(),result.size(),MSG_DONTWAIT);
    require(received>0,"receive");
    return received;
  };
  auto inject = [&](const Buffer& b, size_t n) {
    require(send(pair.link.b.fd(),b.data(),n,0)==ssize_t(n),"test datagram");
  };
  auto forged=captured;
  forged[3]=3;
  for (auto n : {1u,55u,56u,1500u}) inject(forged,n);
  forged=captured;
  forged[55]^=1;
  inject(forged,56);
  require(deliver(100)<0,"accepted forgery");
  inject(captured,56);
  require(deliver(1500)==1 && result[0]==0x7b,"fresh record lost");
  inject(captured,56);
  require(deliver(100)<0,"accepted replay");

  auto roundtrip = [&](int len, unsigned serial) {
    std::memcpy(payload.data(),&serial,std::min<size_t>(len,sizeof serial));
    require(sendto(app.fd,payload.data(),len,0,reinterpret_cast<const sockaddr*>(&remote),
                   sizeof remote)==len,"transmit");
    require(pair.link.b.readable(1500),"missing client datagram");
    const auto frame=pair.server.read(scratch);
    require(frame.size()==size_t(len+34) && frame[0]==1 && frame[1]==1 &&
            read16(frame,2)==0 && read16(frame,4)==len+28 && to_peer.permits(frame.subspan(6)) &&
            !memcmp(frame.data()+34,payload.data(),len),"userspace decode");
    std::copy(frame.begin(),frame.end(),reply.begin());
    auto inner=std::span<Byte>(reply).subspan(6,len+28);
    std::swap(inner[15],inner[19]);
    write16(inner,20,40101);
    write16(inner,22,40100);
    write16(inner,26,0);
    if (len==1) {
      require(pair.server.write(frame),"authenticated wrong route");
      reply[1]=2;
      require(pair.server.write(Bytes(reply.data(),frame.size())),"invalid member count");
      reply[1]=1;
      require(deliver(100)<0,"accepted invalid input");
    }
    require(pair.server.write(Bytes(reply.data(),frame.size())), "seal reply");
    require(deliver(1500)==len && !memcmp(result.data(),payload.data(),len),"reply mismatch");
  };
  for (auto len : {1,4,16,30,31,32,33,64,128,512,1024,1372,1392}) roundtrip(len,0);
  for (auto size : {64,1400}) {
    constexpr int count=512;
    std::array<long long,count> times{};
    for (int i=-32;i<count;i++) {
      auto start=Time::now();
      roundtrip(size-28,i+32);
      if (i>=0) times[i]=std::chrono::duration_cast<std::chrono::nanoseconds>(Time::now()-start).count();
    }
    std::sort(times.begin(),times.end());
    std::fprintf(stderr,"FWLAB-RTT,%s,%d,%d,%lld,%lld\n",kernel?"kernel":"tun",size,count,
                 times[(count-1)/2],times[(count-1)*99/100]);
  }
  // Exercise a queue of outstanding requests outside the timed interval.
  for (unsigned i=0;i<32;++i)
    require(sendto(app.fd,&i,sizeof i,0,reinterpret_cast<const sockaddr*>(&remote),
                   sizeof remote)==sizeof i,"burst transmit");
  for (unsigned i=0;i<32;++i) {
    require(pair.link.b.readable(1500),"burst timeout");
    const auto frame=pair.server.read(scratch);
    require(frame.size()==38 && to_peer.permits(frame.subspan(6)) &&
            !memcmp(frame.data()+34,&i,sizeof i),"burst payload or order");
  }
  inject(captured,56);
  require(deliver(100)<0,"accepted expired counter");
  if (worker.joinable()) {
    worker.request_stop();
    worker.join();
    if (failure) std::rethrow_exception(failure);
  }
  require(up(name,false),"stop");
  if (kernel) require(!up(name,true),"lease must not restart");
}

inline int run() {
  if (getpid()!=1) return 2;
  try {
    require(mount("proc","/proc","proc",0,nullptr)==0, "proc");
    std::ifstream cmd("/proc/cmdline");
    std::string line;
    require(bool(std::getline(cmd,line)),"command line");
    if (line.find("fwlab_order=gated")!=std::string::npos) {
      require(access("/dev/net/tun",F_OK)==0,"missing base device tree");
      require(access("/dev/fortiswire",F_OK)<0 && errno==ENOENT,"unexpected control device");
      std::fprintf(stderr,"FWLAB-ABSENT\n");
      reboot(RB_POWER_OFF);
      return 1;
    }
    bool first=line.find("fwlab_order=kernel")!=std::string::npos;
    test(first);
    test(!first);
    std::fprintf(stderr,"FWLAB-PASS DTLS AEGIS-128L bidirectional UDP 13 sizes, replay and teardown\n");
  } catch (const std::exception& e) {
    std::fprintf(stderr,"FWLAB-FAIL %s (%s)\n", e.what(), strerror(errno));
  }
  reboot(RB_POWER_OFF);
  return 1;
}
}
} // anonymous namespace
