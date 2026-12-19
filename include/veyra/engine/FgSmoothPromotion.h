#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace veyra::engine {

// 补帧丝滑 (EnhancementSettings::fgSmooth) promotes a stretched 50 ms capture pair from
// 2X to 3X so a PS5 frame drop is covered by two generated frames. The fit check for
// that promotion used the low-envelope single-frame cost (vfgChosenFgMs, which drops
// to any faster sample at once) doubled, and promoted groups never fed a cost sample
// back. A configuration at the edge (4K60 HDR capture, NR 1440p, VFG High 2X: two
// generated frames need ~35 ms against ~37 ms including grace) was therefore admitted
// pair after pair while about ten generated frames a second expired late, for minutes
// (field log 2026-12-19). The 2X groups around them fitted with 15 ms to spare.
//
// FgSmoothPromotionGuard keeps:
//   - the measured cost of promoted groups (whole FG batch and first generated
//     frame), so the fit check sees what a 3X group really costs here, and
//   - the outcome of each promoted group: two groups with a late or dropped
//     generated frame within kMissWindow pause promotion for 2/4/8/16 s.
// A paused or unfit pair stays at the user's 2X. The multiplier and the setting are
// never changed; this only declines the optional extra frame.
//
// Second field log (2026-12-19 22:01, build 8b8ad4c, NR 1440p): the processing loop
// slipped one capture field (read age ~1 ms -> ~22 ms) for 26 s. Every third pair then
// looked stretched and was promoted; the promoted groups themselves were shown in
// full, but the 2X groups right after them lost ~6 generated frames a second, so the
// guard above never fired. Hence:
//   - a pair read more than kPromptRead100ns after its capture callback is not
//     promoted: the stretch may be our own late read, and a third frame adds load to
//     a pipeline that is already behind;
//   - a group processed within kFollowWindow of a promoted group that loses a
//     generated frame counts as a miss of that promotion.
class FgSmoothPromotionGuard {
public:
    static constexpr int64_t kSecond=10000000;
    static constexpr int64_t kCostWindow=5*kSecond;
    static constexpr int64_t kMissWindow=2*kSecond;
    static constexpr int64_t kBasePause=2*kSecond;
    static constexpr unsigned kMaxBackoffShift=3;   // 2, 4, 8, 16 s
    static constexpr unsigned kCleanToClear=8;      // clean promoted groups in a row clear the backoff
    static constexpr std::size_t kSamples=16;
    static constexpr int64_t kPromptRead100ns=80000;   // 8 ms: half a 60 Hz field
    static constexpr int64_t kFollowWindow=1200000;    // 120 ms: the next pairs, incl. 50/17/33 ms runs

    static constexpr bool promptRead(int64_t readAge100ns){return readAge100ns<=kPromptRead100ns;}
    // A promoted group was submitted; processStart is its processing start.
    void notePromoted(int64_t processStart){lastPromoted_=std::max(lastPromoted_,processStart);}
    // A group that was not promoted finished presenting. Its lost generated frames
    // count against promotion when it was processed right after a promoted group.
    bool observeFollowing(int64_t now,int64_t processStart,unsigned droppedGenerated){
        if(droppedGenerated==0||lastPromoted_<=0)return false;
        if(processStart<lastPromoted_||processStart-lastPromoted_>kFollowWindow)return false;
        ++followingMisses_;
        return observeOutcome(now,droppedGenerated);
    }
    uint64_t followingMisses()const{return followingMisses_;}
    // Session-wide deadline drops seen by the processing loop since its last pair. Any
    // within kDropWindow of a promotion count against it, whichever job lost them
    // (backstop for jobs whose own outcome is not reported).
    static constexpr int64_t kDropWindow=2500000;      // 250 ms
    bool observeDrops(int64_t now,unsigned drops){
        if(drops==0||lastPromoted_<=0||now<lastPromoted_||now-lastPromoted_>kDropWindow)return false;
        ++followingMisses_;
        return observeOutcome(now,drops);
    }

    // A promoted group finished on the GPU. fgMs is the whole FG batch (both generated
    // frames), firstFgMs the first generated frame. Warmup or reset groups are not passed.
    void observeCost(int64_t now,std::optional<double> fgMs,std::optional<double> firstFgMs){
        if(!usable(fgMs)&&!usable(firstFgMs))return;
        auto& s=samples_[next_];
        s.at=now;
        s.fg=usable(fgMs)?*fgMs:-1.0;
        s.first=usable(firstFgMs)?*firstFgMs:-1.0;
        next_=(next_+1)%kSamples;
    }
    // Nearest-rank p90 of recent promoted groups (one outlier among ten or more is
    // ignored; below that it is the maximum). Empty below kMinSamples.
    static constexpr std::size_t kMinSamples=3;
    std::optional<double> fgCost(int64_t now)const{return p90(now,false);}
    std::optional<double> firstFgCost(int64_t now)const{return p90(now,true);}

    // A promoted group's presentation finished. droppedGenerated counts its generated
    // frames that expired or were dropped instead of being shown. Returns true when
    // this outcome started a pause. Outcomes that arrive while paused belong to groups
    // promoted before the pause and are ignored.
    bool observeOutcome(int64_t now,unsigned droppedGenerated){
        if(paused(now))return false;
        if(droppedGenerated==0){
            if(++cleanStreak_>=kCleanToClear)backoffShift_=0;
            return false;
        }
        cleanStreak_=0;
        ++lateGroups_;
        const bool repeat=lastMiss_>0&&now-lastMiss_<=kMissWindow;
        lastMiss_=now;
        if(!repeat)return false;
        pausedUntil_=now+(kBasePause<<backoffShift_);
        lastPause_=pausedUntil_-now;
        backoffShift_=std::min(backoffShift_+1u,kMaxBackoffShift);
        lastMiss_=0;
        ++pauses_;
        return true;
    }
    bool paused(int64_t now)const{return now<pausedUntil_;}
    int64_t pausedUntil()const{return pausedUntil_;}
    int64_t lastPause()const{return lastPause_;}
    unsigned backoffShift()const{return backoffShift_;}
    uint64_t lateGroups()const{return lateGroups_;}
    uint64_t pauses()const{return pauses_;}
    // Settings change or new session: costs and pauses belong to the old graph.
    void reset(){*this=FgSmoothPromotionGuard{};}

private:
    struct Sample{int64_t at=0;double fg=-1.0,first=-1.0;};
    static bool usable(std::optional<double> v){return v&&std::isfinite(*v)&&*v>0.0;}
    std::optional<double> p90(int64_t now,bool first)const{
        std::array<double,kSamples> v{};
        std::size_t n=0;
        for(const auto& s:samples_){
            const double ms=first?s.first:s.fg;
            if(s.at>0&&ms>0.0&&now-s.at<=kCostWindow&&now>=s.at)v[n++]=ms;
        }
        if(n<kMinSamples)return {};
        std::sort(v.begin(),v.begin()+std::ptrdiff_t(n));
        const std::size_t rank=std::size_t(std::ceil(0.9*double(n)));
        return v[std::max<std::size_t>(rank,1)-1];
    }
    std::array<Sample,kSamples> samples_{};
    std::size_t next_=0;
    int64_t pausedUntil_=0,lastMiss_=0,lastPause_=0,lastPromoted_=0;
    unsigned backoffShift_=0,cleanStreak_=0;
    uint64_t lateGroups_=0,pauses_=0,followingMisses_=0;
};

// Whether a promoted pair's two generated frames fit, using costs no lower than the
// 2X path's own p95. All times in ms; remaining* are deadline-minus-now for the first
// (1/3) and second (2/3) generated frame. graceMs is the late-frame grace the
// presenter allows (kLiveGeneratedGrace100ns). Returns the per-frame and whole-group
// FG cost it used through firstFgMs/groupFgMs for logs.
struct FgSmoothFitInput {
    double queuedMs=0, baseMs=0, progressMs=0, blitMs=0;
    double chosenSingleFgMs=0;          // vfgChosenFgMs (low envelope), 0 when unknown
    double p95SingleFgMs=0;             // fgBudget p95 of the 2X group FG cost
    std::optional<double> measuredGroupFgMs, measuredFirstFgMs;  // FgSmoothPromotionGuard
    double remainingG1Ms=0, remainingG2Ms=0, graceMs=10.0;
    double pairIntervalMs=0;            // the stretched pair's real span
};
struct FgSmoothFit {
    bool fits=false, g1Fits=false, g2Fits=false, sustainable=false, queueOk=false;
    double firstFgMs=0, groupFgMs=0;
};
inline FgSmoothFit fgSmoothPromotionFits(const FgSmoothFitInput& in){
    FgSmoothFit r;
    const double single=std::max({0.0,in.chosenSingleFgMs,in.p95SingleFgMs});
    r.firstFgMs=std::max(single,in.measuredFirstFgMs.value_or(0.0));
    // Two frames share one flow pass, so a measured group may cost less than twice a
    // single frame; trust it once measured, but never below the first frame plus the
    // low-envelope second warp.
    r.groupFgMs=in.measuredGroupFgMs?std::max(*in.measuredGroupFgMs,r.firstFgMs+std::max(0.0,in.chosenSingleFgMs)*0.5):2.0*single;
    const double head=std::max(0.0,in.queuedMs+in.baseMs-in.progressMs);
    const double blit=std::max(0.0,in.blitMs);
    r.g1Fits=in.remainingG1Ms+in.graceMs>=head+r.firstFgMs+blit;
    r.g2Fits=in.remainingG2Ms+in.graceMs>=head+r.groupFgMs+blit;
    r.sustainable=in.baseMs+r.groupFgMs+blit<=in.pairIntervalMs*1.04;
    r.queueOk=in.queuedMs<=in.pairIntervalMs*0.35;
    r.fits=r.g1Fits&&r.g2Fits&&r.sustainable&&r.queueOk;
    return r;
}

} // namespace veyra::engine
