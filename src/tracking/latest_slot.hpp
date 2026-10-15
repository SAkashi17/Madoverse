#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace portal::tracking_detail {

constexpr int maxCaptureDimension=8192;
constexpr uint64_t maxCapturePixels=16ull*1024*1024;
inline bool validCaptureDimensions(int width,int height) {
    return width>0&&height>0&&width<=maxCaptureDimension&&height<=maxCaptureDimension&&
           uint64_t(width)*uint64_t(height)<=maxCapturePixels;
}

// Owns exactly zero or one waiting item. A consumer owns its taken item independently.
// Byte limits cover the pending item; producer/capture and consumer buffers are separate owners.
template<class T> class LatestSlot {
public:
    enum class PutResult { stored,replaced,oversize,closed };
    struct Stats {
        uint64_t published=0,consumed=0,overwrites=0,rejectedOversize=0,shutdownDrops=0;
        size_t pendingCount=0,pendingBytes=0,peakPendingCount=0,peakPendingBytes=0,maxPendingBytes=0;
        bool closed=false;
    };
    explicit LatestSlot(size_t maxPendingBytes) {reset(maxPendingBytes);}
    LatestSlot(const LatestSlot&)=delete;
    LatestSlot& operator=(const LatestSlot&)=delete;
    // Call only after all former producers/consumers have stopped (camera restart boundary).
    void reset(size_t maxPendingBytes) {
        if(maxPendingBytes==0)throw std::invalid_argument("latest-slot byte limit must be positive");
        std::lock_guard<std::mutex> lock(mutex_);pending_.reset();stats_={};stats_.maxPendingBytes=maxPendingBytes;
    }
    PutResult put(T item,size_t bytes) {
        PutResult result;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if(stats_.closed)return PutResult::closed;
            if(bytes>stats_.maxPendingBytes) {stats_.rejectedOversize++;return PutResult::oversize;}
            result=pending_?PutResult::replaced:PutResult::stored;
            if(pending_)stats_.overwrites++;
            pending_=std::move(item);stats_.published++;stats_.pendingCount=1;stats_.pendingBytes=bytes;
            stats_.peakPendingCount=1;stats_.peakPendingBytes=std::max(stats_.peakPendingBytes,bytes);
        }
        ready_.notify_one();return result;
    }
    std::optional<T> waitTake() {
        std::unique_lock<std::mutex> lock(mutex_);ready_.wait(lock,[&]{return stats_.closed||pending_.has_value();});
        if(stats_.closed)return std::nullopt;
        std::optional<T> result(std::move(*pending_));pending_.reset();
        stats_.consumed++;stats_.pendingCount=stats_.pendingBytes=0;return result;
    }
    // Cancellation drops a pending frame and wakes an empty-slot consumer too.
    void close() {
        {std::lock_guard<std::mutex> lock(mutex_);if(pending_)stats_.shutdownDrops++;pending_.reset();stats_.pendingCount=stats_.pendingBytes=0;stats_.closed=true;}
        ready_.notify_all();
    }
    Stats stats() const {std::lock_guard<std::mutex> lock(mutex_);return stats_;}
private:
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::optional<T> pending_;
    Stats stats_;
};

} // namespace portal::tracking_detail
