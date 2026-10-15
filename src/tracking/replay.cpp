#include "portal/tracking.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace portal {
namespace {
const std::string header="schema_version,sequence,capture_received_ns,estimate_completed_ns,raw_x_m,raw_y_m,raw_z_m,filtered_x_m,filtered_y_m,filtered_z_m,state,confidence,reprojection_rms_px,target_generation,calibration_generation,reset_generation,accepted,rejection_reason";
std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> fields;std::string field;bool quoted=false,closed=false;
    for(size_t i=0;i<line.size();i++) {
        const char c=line[i];
        if(quoted) {
            if(c=='"') {if(i+1<line.size()&&line[i+1]=='"') {field+='"';i++;}else {quoted=false;closed=true;}}
            else field+=c;
        } else if(c==',') {fields.push_back(field);field.clear();closed=false;}
        else if(c=='"'&&field.empty()&&!closed) quoted=true;
        else {if(closed) throw std::runtime_error("unexpected character after CSV quote");field+=c;}
    }
    if(quoted) throw std::runtime_error("unterminated CSV quote");
    fields.push_back(field);return fields;
}
std::string quoted(const std::string& value) {
    std::string s="\"";for(char c:value) {if(c=='\n'||c=='\r') s+=' ';else {if(c=='"')s+='"';s+=c;}}return s+'"';
}
template<class T>T integer(const std::string& s) {
    if(s.empty()||s[0]=='-'||s[0]=='+')throw std::runtime_error("CSV integer must be nonnegative decimal");
    for(char c:s) if(c<'0'||c>'9') throw std::runtime_error("invalid CSV integer");
    size_t n=0;const auto v=std::stoull(s,&n);if(n!=s.size()||v>uint64_t(std::numeric_limits<T>::max())) throw std::runtime_error("CSV integer outside supported range");
    return T(v);
}
double real(const std::string& s) {
    std::istringstream input(s);input.imbue(std::locale::classic());double x=0;
    if(!(input>>x)||!std::isfinite(x)) throw std::runtime_error("CSV numeric value must be finite");
    input>>std::ws;if(!input.eof())throw std::runtime_error("invalid trailing CSV numeric text");return x;
}
void number(std::ostream& out,double x) { if(std::isfinite(x)) out<<x; } // empty CSV field is null
}
struct EyeLog::Impl {std::ofstream output;};
EyeLog::EyeLog(const std::string& path):impl_(std::make_unique<Impl>()) {
    impl_->output.open(path,std::ios::out|std::ios::trunc);
    if(!impl_->output) throw std::runtime_error("cannot create eye log: "+path);
    impl_->output.imbue(std::locale::classic());impl_->output<<std::setprecision(17)<<header<<'\n';
}
EyeLog::~EyeLog()=default;
void EyeLog::write(const EyeSample& s) {
    auto& out=impl_->output;
    out<<1<<','<<s.sequence<<','<<s.captureReceivedNs<<','<<s.estimateCompletedNs;
    for(double x:{s.eyeRawWorldM.x,s.eyeRawWorldM.y,s.eyeRawWorldM.z,s.eyeFilteredWorldM.x,s.eyeFilteredWorldM.y,s.eyeFilteredWorldM.z}) {out<<',';number(out,x);}
    out<<','<<toString(s.state)<<',';number(out,s.detectionConfidence);out<<',';number(out,s.reprojectionRmsPx);
    out<<','<<s.targetGeneration<<','<<s.calibrationGeneration<<','<<s.resetGeneration<<','<<(s.accepted?1:0)<<','<<quoted(s.rejectionReason)<<'\n';
    out.flush();if(!out)throw std::runtime_error("cannot write eye log");
}
EyeReplay::EyeReplay(const std::string& path) {
    std::ifstream input(path);input.imbue(std::locale::classic());
    if(!input)throw std::runtime_error("cannot read eye replay: "+path);
    std::string line;if(!std::getline(input,line))throw std::runtime_error("empty eye replay");
    if(!line.empty()&&line.back()=='\r')line.pop_back();
    if(line!=header)throw std::runtime_error("eye replay requires schema 1 CSV header (nanoseconds, world metres)");
    size_t lineNumber=1;
    while(std::getline(input,line)) {
        lineNumber++;if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.empty())continue;
        try {
            const auto f=splitCsv(line);if(f.size()!=18||f[0]!="1")throw std::runtime_error("unsupported schema or field count");
            EyeSample s;s.sequence=integer<uint64_t>(f[1]);s.captureReceivedNs=integer<int64_t>(f[2]);s.estimateCompletedNs=integer<int64_t>(f[3]);
            s.eyeRawWorldM={real(f[4]),real(f[5]),real(f[6])};s.eyeFilteredWorldM={real(f[7]),real(f[8]),real(f[9])};
            s.state=trackingStateFromString(f[10]);s.detectionConfidence=float(real(f[11]));s.reprojectionRmsPx=float(real(f[12]));
            s.targetGeneration=integer<uint64_t>(f[13]);s.calibrationGeneration=integer<uint64_t>(f[14]);s.resetGeneration=integer<uint64_t>(f[15]);
            if(f[16]!="0"&&f[16]!="1")throw std::runtime_error("accepted must be 0 or 1");
            s.accepted=f[16]=="1";s.rejectionReason=f[17];
            if(s.estimateCompletedNs<s.captureReceivedNs||(!samples_.empty()&&s.estimateCompletedNs<samples_.back().estimateCompletedNs))
                throw std::runtime_error("estimate completion timestamps must be ordered and >= capture receipt");
            if(!std::isfinite(s.detectionConfidence)||s.detectionConfidence<0||s.detectionConfidence>1||!std::isfinite(s.reprojectionRmsPx)||s.reprojectionRmsPx<0)
                throw std::runtime_error("invalid logged confidence/reprojection RMS");
            samples_.push_back(s);
        } catch(const std::exception& e) {throw std::runtime_error("eye replay line "+std::to_string(lineNumber)+": "+e.what());}
    }
    if(samples_.empty())throw std::runtime_error("eye replay has no samples");
}
int64_t EyeReplay::durationNs() const {return samples_.back().estimateCompletedNs-samples_.front().estimateCompletedNs;}
EyeSample EyeReplay::at(int64_t elapsedNs) const {
    if(elapsedNs<=0)return samples_.front();
    if(elapsedNs>=durationNs())return samples_.back();
    const int64_t target=samples_.front().estimateCompletedNs+elapsedNs;
    const auto it=std::upper_bound(samples_.begin(),samples_.end(),target,[](int64_t ns,const EyeSample& s){return ns<s.estimateCompletedNs;});
    return *(it-1);
}
} // namespace portal
