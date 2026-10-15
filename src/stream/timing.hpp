#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cmath>
#include <sstream>
#include <vector>

namespace portal::stream_detail {
// Call under the owning publisher/server mutex. Samples are milliseconds from
// one steady clock, never differences between client and server timestamps.
class TimingWindow {
    std::array<double,1024> samples_{};
    std::size_t used_=0,next_=0;
public:
    void add(double ms) {
        if(!std::isfinite(ms)||ms<0) return;
        samples_[next_]=ms; next_=(next_+1)%samples_.size();
        used_=std::min(used_+1,samples_.size());
    }
    std::string json() const {
        std::vector<double> sorted(samples_.begin(),samples_.begin()+used_);
        std::sort(sorted.begin(),sorted.end());
        double sum=0; for (double value:sorted) sum+=value;
        auto percentile=[&](std::size_t percent) {
            return used_ ? sorted[(percent*(used_-1)+99)/100] : 0.0;
        };
        std::ostringstream out;
        out<<"{\"sample_count\":"<<used_<<",\"sample_capacity\":1024,\"mean_ms\":"<<(used_?sum/used_:0)
           <<",\"p50_ms\":"<<percentile(50)<<",\"p95_ms\":"<<percentile(95)
           <<",\"p99_ms\":"<<percentile(99)<<",\"max_ms\":"<<(used_?sorted.back():0)<<'}';
        return out.str();
    }
};
}
