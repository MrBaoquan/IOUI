#include "Transports/ArtNetTransport.h"
#include "DmxEngine.h"
#include "Transports/M220Transport.h"
#include <condition_variable>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace std::chrono_literals;
void check(bool ok,const char* name) { if(!ok) throw std::runtime_error(name); }
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    int sends=0;
    bool block=false, entered=false, proceed=false, fail=false;
    unsigned char last=0;
};
class ProbeTransport : public IDmxTransport {
    std::shared_ptr<State> state;
public:
    explicit ProbeTransport(std::shared_ptr<State> s):state(s){}
    bool Open(const DmxConfig&,std::string&) override { return true; }
    void Close() override {}
    const char* Name() const override { return "controlled-probe"; }
    bool SendFrame(const unsigned char* frame,unsigned int size) override {
        check(size==513,"full frame");
        std::unique_lock<std::mutex> lock(state->mutex);
        if(state->block) {
            state->entered=true; state->cv.notify_all();
            check(state->cv.wait_for(lock,3s,[&] {return state->proceed;}),"bounded send release");
        }
        if (state->fail) return false;
        ++state->sends; state->last=frame[512]; state->cv.notify_all(); return true;
    }
};
int count(std::shared_ptr<State> s) {std::lock_guard<std::mutex> lock(s->mutex); return s->sends;}
int main() {
    try {
        WSADATA startup{};
        check(WSAStartup(MAKEWORD(2,2), &startup) == 0, "loopback winsock");
        const SOCKET receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        check(receiver != INVALID_SOCKET, "loopback socket");
        sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        check(bind(receiver, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "loopback bind");
        int addressSize=sizeof(address);
        check(getsockname(receiver, reinterpret_cast<sockaddr*>(&address), &addressSize) == 0, "loopback port");
        DWORD receiveTimeout=1000;
        setsockopt(receiver,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&receiveTimeout),sizeof(receiveTimeout));
        DmxConfig udpConfig; udpConfig.artnetTarget="127.0.0.1"; udpConfig.artnetPort=ntohs(address.sin_port); udpConfig.universe=0x1234;
        ArtNetTransport udp; std::string udpError;
        check(udp.Open(udpConfig,udpError), "loopback transport open");
        unsigned char udpFrame[513]{}; udpFrame[1]=128; udpFrame[512]=123;
        check(udp.SendFrame(udpFrame,513), "loopback 513 send");
        unsigned char packet[600]{};
        check(recv(receiver,reinterpret_cast<char*>(packet),sizeof(packet),0)==530, "loopback packet size");
        check(std::memcmp(packet,"Art-Net\0",8)==0 && packet[8]==0 && packet[9]==0x50 && packet[11]==14, "loopback header");
        check(packet[14]==0x34 && packet[15]==0x12 && packet[16]==2 && packet[17]==0, "loopback universe and length");
        check(packet[18]==128 && packet[529]==123 && packet[12]!=0, "loopback complete slots");
        check(udp.SendFrame(udpFrame+1,512), "loopback legacy512 send");
        check(recv(receiver,reinterpret_cast<char*>(packet),sizeof(packet),0)==530 && packet[529]==123, "loopback legacy512 payload");
        udp.Close(); closesocket(receiver); WSACleanup();
        std::cout<<"RESULT ArtNet loopback header/universe/full512/legacy512 passed; localhost only\n";
        unsigned long long writtenBytes = 0;
        bool rejectWrite = false;
        M220Transport m220{[&](const unsigned char*, unsigned int size) -> int {
            if (rejectWrite) return 0;
            const auto count = (std::min)(size, 5u); writtenBytes += count; return static_cast<int>(count);
        }};
        DmxConfig m220Config; std::string m220Error;
        check(m220.Open(m220Config, m220Error), "injected M220 open");
        unsigned char white[513]; std::fill(std::begin(white), std::end(white), 255); white[0] = 0;
        check(m220.SendFrame(white, 513), "unknown baseline includes 255 slots");
        check(writtenBytes == 792, "512 slots plus 35 command headers actually written");
        check(m220.SendFrame(white, 513) && writtenBytes == 792, "unchanged frame writes nothing");
        white[512] = 128;
        check(m220.SendFrame(white, 513) && writtenBytes == 801, "one changed slot writes nine bytes");
        rejectWrite = true; white[1] = 0;
        check(!m220.SendFrame(white, 513), "M220 write failure reported");
        rejectWrite = false;
        check(m220.SendFrame(white, 513) && writtenBytes == 1593, "failed write invalidates unknown device baseline");
        const auto stats = m220.StatisticsJson();
        check(stats.find("\"bytes_written\":1593") != std::string::npos && stats.find("\"failed_frames\":1") != std::string::npos, "actual counters");
        check(stats.find("\"physical_ack\":false") != std::string::npos, "no physical acknowledgement claim");
        m220.Close();
        DmxEngine engine; DmxConfig config; config.managedStart=true; config.refreshHz=44;
        auto state=std::make_shared<State>(); std::string error;
        check(engine.Open(config,error,std::make_unique<ProbeTransport>(state)),"open");
        {std::unique_lock<std::mutex> lock(state->mutex); check(!state->cv.wait_for(lock,100ms,[&]{return state->sends>0;}),"no startup zero frame");}
        check(!engine.EnableManaged(true),"enable requires complete frame");
        unsigned char frame[513]={0}; frame[512]=128;
        check(engine.SubmitFrame(frame,513),"stage frame");
        {std::unique_lock<std::mutex> lock(state->mutex); check(!state->cv.wait_for(lock,80ms,[&]{return state->sends>0;}),"staging sends nothing");}
        check(engine.EnableManaged(true),"enable staged frame");
        {std::unique_lock<std::mutex> lock(state->mutex); check(state->cv.wait_for(lock,1s,[&]{return state->sends>0;}),"send enabled"); check(state->last==128,"slot512"); state->block=true;}
        {std::unique_lock<std::mutex> lock(state->mutex); check(state->cv.wait_for(lock,1s,[&]{return state->entered;}),"send entered");}
        auto end=std::async(std::launch::async,[&]{return engine.EndManaged();});
        check(end.wait_for(40ms)==std::future_status::timeout,"end waits in-flight send");
        {std::lock_guard<std::mutex> lock(state->mutex); state->proceed=true; state->block=false; state->cv.notify_all();}
        check(end.get(),"end completes");
        const int stopped=count(state);
        {std::unique_lock<std::mutex> lock(state->mutex); check(!state->cv.wait_for(lock,100ms,[&]{return state->sends>stopped;}),"no old snapshot after end");}
        check(!engine.EnableManaged(true),"end clears frame readiness");
        check(!engine.Blackout(),"legacy blackout rejected during managed hold");
        check(!engine.SubmitTest("{\"pattern\":\"all_on\"}"),"legacy test rejected during managed hold");
        check(engine.ResumeLegacy(),"resume");
        check(count(state)==stopped,"resume sends nothing");
        check(engine.SubmitTest("{\"pattern\":\"all_on\"}"),"fresh legacy test accepted");
        {std::unique_lock<std::mutex> lock(state->mutex); check(state->cv.wait_for(lock,1s,[&]{return state->sends>stopped;}),"fresh legacy test resumes sends");}
        check(engine.BeginManaged() && engine.ResumeLegacy(),"suspend then resume legacy blackout");
        const int beforeBlackout=count(state);
        check(engine.Blackout(),"fresh legacy blackout accepted");
        {std::unique_lock<std::mutex> lock(state->mutex); check(state->cv.wait_for(lock,1s,[&]{return state->sends>beforeBlackout;}),"fresh legacy blackout sends"); check(state->last==0,"blackout value");}
        engine.Close();
        auto untouched=std::make_shared<State>();
        check(engine.Open(config,error,std::make_unique<ProbeTransport>(untouched)),"reopen");
        engine.Close(); check(count(untouched)==0,"close unenabled sends no blackout");
        auto drain=std::make_shared<State>();
        check(engine.Open(config,error,std::make_unique<ProbeTransport>(drain)),"drain open");
        check(!engine.SendManagedAndDrain(frame,513,false),"step requires explicit enable");
        check(engine.SubmitFrame(frame,513) && engine.EnableManaged(true),"drain enabled");
        frame[512]=64;
        check(engine.SendManagedAndDrain(frame,513,false),"step drain");
        {std::lock_guard<std::mutex> lock(drain->mutex); check(drain->last==64,"step transmitted before receipt");}
        unsigned char off[513]={0};
        check(engine.SendManagedAndDrain(off,513,true),"close drain");
        const int closed=count(drain);
        {std::unique_lock<std::mutex> lock(drain->mutex); check(drain->last==0,"explicit close transmitted"); check(!drain->cv.wait_for(lock,80ms,[&]{return drain->sends>closed;}),"no sends after close receipt"); drain->fail=true;}
        check(!engine.SendManagedAndDrain(off,513,true),"failed close reported");
        check(!engine.EnableManaged(true),"failure clears readiness");
        {std::lock_guard<std::mutex> lock(drain->mutex); drain->fail=false;}
        check(engine.SendManagedAndDrain(off,513,true),"close can retry before release");
        engine.Close();
        std::cout<<"RESULT managed-start, staging, enable, in-flight fence, release hold, resume, unopened-blackout passed\n";
        return 0;
    } catch(const std::exception& e) {std::cerr<<"FAIL "<<e.what()<<'\n'; return 1;}
}
