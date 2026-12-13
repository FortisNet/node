#include "workload.hpp"
#include "session.hpp"
#include "worker.hpp"
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <ifaddrs.h>
#include <cstdlib>

namespace {
using namespace vpn;
// A disposable point-to-point link. No persistent devices or default route.
class Tun {
  struct File {
    int fd=open("/dev/net/tun",O_RDWR|O_NONBLOCK|O_CLOEXEC);
    ~File() { if(fd>=0) close(fd); }
  } file_;
 public:
  explicit Tun(int index) {
    Socket control;
    ifreq req{};
    req.ifr_flags=static_cast<short>(IFF_TUN|IFF_NO_PI|IFF_TUN_EXCL);
    std::snprintf(req.ifr_name,IFNAMSIZ,"lab%d",index);
    require(file_.fd>=0 && ioctl(file_.fd,TUNSETIFF,&req)==0,"exclusive tun");
    auto configure=[&](unsigned long cmd,uint32_t address) {
      sockaddr_in in{};
      in.sin_family=AF_INET;
      in.sin_addr.s_addr=htonl(address);
      std::memcpy(&req.ifr_addr,&in,sizeof(in));
      require(ioctl(control.fd(),cmd,&req)==0,"tun address");
    };
    configure(SIOCSIFADDR,0xc0000200+index);
    configure(SIOCSIFNETMASK,0xffffffff);
    configure(SIOCSIFDSTADDR,0xc0000200+3-index);
    req.ifr_mtu=1420;
    require(ioctl(control.fd(),SIOCSIFMTU,&req)==0,"tun mtu");
    req.ifr_flags=IFF_UP|IFF_POINTOPOINT|IFF_NOARP;
    require(ioctl(control.fd(),SIOCSIFFLAGS,&req)==0,"tun up");
  }
  Tun(const Tun&)=delete;
  Tun& operator=(const Tun&)=delete;
  int fd() const { return file_.fd; }
};
constexpr Route path{{192,0,2,1},{192,0,2,2}};
void trial(Suite suite,Policy policy,const char* label) {
  Credentials c("client",suite),s("server",suite);
  Pair pair(c,s);
  require(pair.establish(),"auth");
  Worker<Endpoint> client(0,1),server(1,1);
  auto expiry=Time::now()+std::chrono::minutes(4);
  auto a=client.admit(0,{path,expiry,policy},std::make_unique<Endpoint>(std::move(pair.client)));
  auto b=server.admit(0,{{path.destination,path.source},expiry,policy},std::make_unique<Endpoint>(std::move(pair.server)));
  require(a && b,"admission");
  Tun left(1),right(2);
  Pool pool;
  std::array<Packet,max_batch> packets;
  exercise([&](bool reverse,int width){
    int in=reverse?right.fd():left.fd(),out=reverse?left.fd():right.fd();
    auto& sender=reverse?server:client;
    auto& receiver=reverse?client:server;
    for(int i=0;i<width;++i) {
      auto& buffer=pool.writable(i);
      auto n=read(in,buffer.data(),buffer.size());
      require(n>=28 && n<=1420,"TUN read");
      packets[i]={uint16_t(i),uint16_t(n)};
    }
    auto ready=std::span(packets).first(width);
    int wire=0;
    while(!ready.empty()) {
      auto sent=sender.transmit(reverse?b:a,pool,ready);
      require(sent,"policy or DTLS send");
      wire+=65+4;
      for(auto p:ready.first(sent)) wire+=2+p.length;
      auto received=receiver.receive(reverse?a:b,[&](std::span<const Bytes> data){
        for(auto p:data) require(write(out,p.data(),p.size())==ssize_t(p.size()),"TUN delivery");
      });
      require(received==sent,"DTLS receive");
      ready=ready.subspan(sent);
    }
    return wire;
  },label);
}
}
int main(int argc,char** argv) {
  const char* lab=std::getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab,"yes") && argc==2,"lab only");
  ifaddrs* list=nullptr;
  require(getifaddrs(&list)==0,"interface check");
  std::unique_ptr<ifaddrs,decltype(&freeifaddrs)> interfaces(list,freeifaddrs);
  for(auto* it=list;it;it=it->ifa_next)
    require(!(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK),"requires isolated network");
  if(!strcmp(argv[1],"single")) trial(Suite::aes128,single,"tun-single");
  else if(!strcmp(argv[1],"balanced")) trial(Suite::aes128,balanced,"tun-balanced");
  else throw std::runtime_error("unknown profile");
}
