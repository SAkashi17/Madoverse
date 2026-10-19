#include "portal/stream.hpp"
#include <atomic>
#include "../src/stream/timing.hpp"
#include <opencv2/imgcodecs.hpp>
#include <chrono>
#include <csignal>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

using namespace portal;
namespace {
volatile std::sig_atomic_t terminateFixture = 0;
void stopFixture(int) { terminateFixture = 1; }
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
std::vector<StreamSurface> surfaces(int count, int width = 64, int height = 32) {
    std::vector<StreamSurface> result;
    for (int n = 0; n < count; ++n) result.push_back({std::string(1,char('A'+n)),width,height,true,"{}"});
    return result;
}
std::vector<unsigned char> pixels(int width=64,int height=32) {
    std::vector<unsigned char> data(std::size_t(width)*height*4,255);
    for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        auto p=std::size_t(y*width+x)*4;
        data[p] = y<height/2 ? 255:0; data[p+1]=0; data[p+2]=y<height/2 ? 0:255;
    } return data;
}
FrameResult waitFrame(FramePublisher& publisher,const std::string& id,std::uint64_t frame) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    do {
        auto result=publisher.latest(id,0,"",100);
        if (result.frame && result.frame->frameId==frame) return result;
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("encoder timed out for "+id);
}
void runUnitTests() {
    stream_detail::TimingWindow window;
    for (int sample=0;sample<2048;++sample) window.add(sample);
    auto summary=window.json();
    require(summary.find("\"sample_count\":1024")!=std::string::npos && summary.find("\"mean_ms\":1535.5")!=std::string::npos &&
            summary.find("\"max_ms\":2047")!=std::string::npos,"recent timing ring did not cap/replace its oldest samples");
    for (int count=1;count<=4;++count) {
        FramePublisher publisher(surfaces(count),95,64*32*4,65536);
        for (int i=0;i<count;++i) {
            const std::string id(1,char('A'+i));
            require(publisher.submit(id,7,12345678901234567ULL,9876543210987654ULL,64,32,pixels(),true),"submit rejected");
            auto result=waitFrame(publisher,id,7);
            auto decoded=cv::imdecode(result.frame->jpeg,cv::IMREAD_COLOR);
            // GL bottom row is red, top row blue; one flip makes JPEG top blue.
            auto top=decoded.at<cv::Vec3b>(4,32),bottom=decoded.at<cv::Vec3b>(27,32);
            require(top[0]>230 && top[2]<20 && bottom[2]>230 && bottom[0]<20,"JPEG flip or RGBA/BGR channel contract broken");
            require(result.frame->eyeSequence==9876543210987654ULL,"eye sequence truncated");
            auto duplicate=publisher.latest(id);
            require(duplicate.frame.get()==result.frame.get(),"clients must reuse encoded JPEG");
            require(!publisher.latest(id,7,result.epoch).frame,"same frame should produce no image");
            require(publisher.latest(id,999999,"previous-process").frame!=nullptr,"epoch mismatch must ignore after");
            require(!publisher.submit(id,7,0,0,64,32,pixels()),"duplicate frame accepted");
            require(!publisher.submit(id,8,0,0,64,32,{1,2}),"invalid CPU byte count accepted");
        }
        // A saturated producer must still let every surface's newest frame run.
        for (std::uint64_t frame=8;frame<90;++frame) for (int i=0;i<count;++i)
            publisher.submit(std::string(1,char('A'+i)),frame,frame,42,64,32,pixels(),false);
        for (int i=0;i<count;++i) waitFrame(publisher,std::string(1,char('A'+i)),89);
        auto before=publisher.latest("A");
        auto reversed=surfaces(count); std::reverse(reversed.begin(),reversed.end()); publisher.configure(reversed);
        require(publisher.latest("A").epoch==before.epoch,"reordering changed stable surface identity");
        publisher.restartEpochs(); auto restarted=publisher.latest("A",99999,before.epoch);
        require(restarted.frame && restarted.epoch!=before.epoch,"server epoch restart failed");
        auto old=restarted.epoch; require(publisher.invalidateSurface("A"),"surface invalidation failed");
        auto invalidated=publisher.latest("A",89,old);
        require(!invalidated.frame && invalidated.epoch!=old,"invalidated surface retained stale JPEG");
        require(!publisher.latest("unregistered").registered,"unknown ID should be 404");
        std::cout << "PASS publisher " << count << " surfaces: orientation, metadata, fair bounded latest queue, epochs\n";
    }
    FramePublisher publisher(surfaces(2)); auto aEpoch=publisher.latest("A").epoch;
    publisher.configure(surfaces(3)); publisher.configure(surfaces(4)); auto cEpoch=publisher.latest("C").epoch;
    publisher.configure(surfaces(2)); publisher.configure(surfaces(4));
    require(publisher.latest("A").epoch==aEpoch && publisher.latest("C").epoch!=cEpoch,"2->3->4->2 recreation epoch incorrect");
    bool invalid=false; try { publisher.configure({{"A",1,1},{"A",1,1}}); } catch(const std::invalid_argument&) { invalid=true; }
    require(invalid && publisher.latest("A").registered,"configure must validate atomically");
    FramePublisher tiny(surfaces(1),80,64*32*4,10);
    tiny.submit("A",1,0,0,64,32,pixels());
    require(!tiny.latest("A",0,"",100).frame,"oversized JPEG must be dropped");
    FramePublisher dotted({{"front.main",64,32}});
    require(dotted.submit("front.main",1,0,0,64,32,pixels()),"geometry-valid dotted ID rejected by publisher");
    require(waitFrame(dotted,"front.main",1).frame!=nullptr,"dotted ID lost its frame");
    bool dotRejected=false;
    try { dotted.configure({{"..",64,32}}); } catch(const std::invalid_argument&) { dotRejected=true; }
    require(dotRejected&&dotted.latest("front.main").registered,"unsafe dot ID accepted or previous configuration lost");
    std::cout << "PASS reconfiguration and JPEG byte cap\n";
}
int fixture(int count,const std::string& web,std::uint16_t port) {
    std::signal(SIGTERM,stopFixture); std::signal(SIGINT,stopFixture);
    FramePublisher publisher(surfaces(count,512,256));
    std::atomic<unsigned> trackingResets{0};
    HttpServer server(publisher,web,"{\"calibrated\":false,\"fixture\":true}",12,250);
    server.setEyeHandler([](double,double){});
    server.setViewportHandler([&](const std::string& id,double,double,double) { publisher.invalidateSurface(id); });
    server.setTrackingResetHandler([&] { server.setStatusJson("{\"fixture\":true,\"tracking_resets\":"+std::to_string(++trackingResets)+"}"); });
    server.start(port); std::cout<<server.port()<<std::endl;
    std::mt19937 random(1234);
    std::vector<std::vector<unsigned char>> frames(count,std::vector<unsigned char>(512*256*4));
    for (auto& frame:frames) for(auto& byte:frame) byte=static_cast<unsigned char>(random());
    std::uint64_t frame=0;
    while (!terminateFixture) {
        ++frame;
        for(int i=0;i<count;++i) publisher.submit(std::string(1,char('A'+i)),frame,frame*1000000,frame*2,512,256,frames[i],false);
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    server.stop(); return 0;
}
}
int main(int argc,char** argv) {
    try {
        if (argc>=4 && std::string(argv[1])=="--server") return fixture(std::stoi(argv[2]),argv[3],argc>4?static_cast<std::uint16_t>(std::stoi(argv[4])):0);
        runUnitTests(); return 0;
    } catch(const std::exception& error) { std::cerr<<"FAIL: "<<error.what()<<'\n'; return 1; }
}
