#include "../src/tracking/latest_slot.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using portal::tracking_detail::LatestSlot;
namespace {
void require(bool okay,const char* message) {if(!okay)throw std::runtime_error(message);}
struct Frame {
    uint64_t sequence;
    std::vector<unsigned char> pixels;
    Frame(uint64_t number,size_t bytes):sequence(number),pixels(bytes,static_cast<unsigned char>(number)) {}
    Frame(Frame&&)=default;
    Frame& operator=(Frame&&)=default;
    Frame(const Frame&)=delete;
    Frame& operator=(const Frame&)=delete;
};
template<class Future>void readyWithin(Future& future,const char* message) {
    if(future.wait_for(std::chrono::seconds(2))!=std::future_status::ready) {
        // A broken queue must fail instead of leaving a stuck test worker behind.
        std::cerr<<message<<'\n';std::abort();
    }
}
void delayedConsumer() {
    constexpr size_t bytes=4096;
    constexpr uint64_t frames=2000;
    LatestSlot<Frame> slot(bytes);
    using Result=LatestSlot<Frame>::PutResult;
    std::promise<void> firstTaken,producerDone,lastTaken;
    auto firstReady=firstTaken.get_future();auto producerReady=producerDone.get_future();auto lastReady=lastTaken.get_future();
    std::atomic<size_t> consumerBytes{0};
    auto worker=std::async(std::launch::async,[&] {
        auto first=slot.waitTake();require(first&&first->sequence==1,"consumer takes first frame");
        consumerBytes=first->pixels.size();firstTaken.set_value();
        // Deliberately stall inference while capture publishes 1999 more frames.
        producerReady.wait();require(first->pixels[0]==1,"producer never overwrites consumer-owned pixels");
        first.reset();consumerBytes=0;
        auto newest=slot.waitTake();require(newest&&newest->sequence==frames,"slow consumer receives newest, not an old backlog");
        require(newest->sequence>1,"consumed sequences remain monotonic");
        require(newest->pixels.size()==bytes&&newest->pixels[0]==static_cast<unsigned char>(frames),"newest owned payload intact");
        newest.reset();lastTaken.set_value();
        require(!slot.waitTake(),"close wakes an empty-slot consumer");
    });
    struct Cleanup {
        LatestSlot<Frame>& slot;
        std::promise<void>& done;
        bool signaled=false;
        ~Cleanup() {if(!signaled)done.set_value();slot.close();}
    } cleanup{slot,producerDone};
    require(slot.put(Frame(1,bytes),bytes)==Result::stored,"first publish succeeds");
    readyWithin(firstReady,"consumer did not take initial frame");firstReady.get();
    size_t peakCombinedBytes=0;
    for(uint64_t i=2;i<=frames;i++) {
        const auto result=slot.put(Frame(i,bytes),bytes);
        require(result==(i==2?Result::stored:Result::replaced),"pending item replaced exactly once per later publish");
        const auto snapshot=slot.stats();
        peakCombinedBytes=std::max(peakCombinedBytes,snapshot.pendingBytes+consumerBytes.load());
        require(snapshot.pendingCount==1&&snapshot.pendingBytes==bytes,"waiting capture queue stays at one owned frame");
        require(snapshot.pendingBytes+consumerBytes.load()<=2*bytes,"pending plus inference-owned CPU payload is bounded");
    }
    require(slot.put(Frame(frames+1,bytes+1),bytes+1)==Result::oversize,"oversized frame rejected without replacing newest");
    const auto stalled=slot.stats();
    require(stalled.published==frames&&stalled.consumed==1&&stalled.overwrites==frames-2,"exact delayed-consumer overwrite count");
    require(stalled.pendingCount==1&&stalled.peakPendingCount==1&&stalled.peakPendingBytes==bytes&&stalled.rejectedOversize==1,"slot count and byte high-water marks");
    producerDone.set_value();cleanup.signaled=true;readyWithin(lastReady,"consumer did not receive final newest frame");lastReady.get();
    slot.close();readyWithin(worker,"closed latest-slot did not wake consumer");worker.get();
    const auto final=slot.stats();require(final.consumed==2&&final.pendingBytes==0&&final.closed,"close releases pending ownership");
    require(slot.put(Frame(frames+2,bytes),bytes)==Result::closed,"closed slot rejects producers");
    std::cout<<"T13 PASS: capture_latest_slot published="<<frames<<" consumed="<<final.consumed<<" overwrites="<<final.overwrites
             <<" peak_pending_frames="<<final.peakPendingCount<<" peak_pending_bytes="<<final.peakPendingBytes
             <<" peak_pending_plus_consumer_bytes="<<peakCombinedBytes<<" close_wakeup=pass\n";
}
void cancellationAndRestart() {
    LatestSlot<Frame> slot(8);slot.put(Frame(1,8),8);slot.close();slot.close();
    auto stats=slot.stats();require(stats.shutdownDrops==1&&stats.pendingBytes==0,"idempotent close drops exactly one pending frame");
    require(!slot.waitTake(),"closed pending frame cannot escape cancellation");
    slot.reset(16);require(slot.put(Frame(2,16),16)==LatestSlot<Frame>::PutResult::stored,"restart resets byte budget and opens slot");
    auto frame=slot.waitTake();require(frame&&frame->sequence==2&&slot.stats().overwrites==0,"restart has no stale frame or counters");slot.close();
    using portal::tracking_detail::validCaptureDimensions;
    require(validCaptureDimensions(1280,720)&&validCaptureDimensions(4096,4096),"supported bounded capture dimensions");
    require(!validCaptureDimensions(8192,8192)&&!validCaptureDimensions(8193,1)&&!validCaptureDimensions(-1,720)&&
            !validCaptureDimensions(std::numeric_limits<int>::max(),std::numeric_limits<int>::max()),"oversized or invalid capture dimensions rejected without multiplication overflow");
}
}
int main() {
    try {delayedConsumer();cancellationAndRestart();return 0;}
    catch(const std::exception& e) {std::cerr<<"latest-slot test failed: "<<e.what()<<'\n';return 1;}
}
