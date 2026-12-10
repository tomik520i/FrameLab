#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <utility>
#include <vector>

// Content-clock presentation (pacing version 4).
//
// The legacy FramePacer is a free-running clock: its period comes from a noisy
// EMA of CPU callback gaps and its phase is rebased whenever a frame is more
// than half an interval late. Nothing ties it to the source, so the phase drifts
// through windows where the next image is not ready in time (long + short
// interval, or an age-based drop). Other GPU clients such as OBS lengthen VFG/NR
// and make that window wider: the perceived frame rate "pulses".
//
// Here every output image gets a deadline on the source timeline instead:
//   deadline = nominal source time of the image + one adaptive latency target.
// GPU jitter below the target no longer moves the display time at all.

// Capture timestamps mapped onto the local steady clock. CPU callback arrival
// jitters with scheduling and with a second client of the same capture card;
// the device timestamp does not. The sliding lower envelope of (arrival - pts)
// is the least-delayed recent delivery, so pts + envelope is a de-jittered
// arrival time that never lies in the future.
class SourceClock {
 std::deque<std::pair<double,double>> envelope; // (pts, arrival-pts), offsets increasing
 double lastPts=-1;
public:
 double span=1.0; // seconds of capture time; bounds the error from clock drift
 // Callback jitter (also under OBS) stays well below this. A larger correction
 // means a frame really arrived late or the timestamps do not follow real time
 // (e.g. a frame counter while the driver skips frames); either way it must not
 // pull the nominal time, and with it the latency target, further back.
 double maxCorrection=.015;
 void reset(){envelope.clear();lastPts=-1;}
 bool tracking()const{return !envelope.empty();}
 // pts: capture timestamp in seconds, negative when the source has none.
 double map(double arrival,double pts){
  const bool valid=std::isfinite(arrival)&&std::isfinite(pts)&&pts>=0&&(lastPts<0||pts>lastPts);
  if(!valid){reset();return arrival;}
  const double offset=arrival-pts;
  // A jump in the timestamp base (graph restart, signal change) restarts the envelope.
  if(lastPts>=0&&(pts-lastPts>1.0||(!envelope.empty()&&std::abs(offset-envelope.front().second)>.25)))envelope.clear();
  lastPts=pts;
  while(!envelope.empty()&&envelope.back().second>=offset)envelope.pop_back();
  envelope.emplace_back(pts,offset);
  while(envelope.front().first<pts-span)envelope.pop_front();
  return std::max(pts+envelope.front().second,arrival-maxCorrection);
 }
};

// Nominal display time on the source timeline: real frame B at its source time,
// interpolated phase p in (0,1) between A and B at B - (1-p)*(B-A).
inline double nominalDisplayTime(double sourceTime,bool generated,double position,double pairInterval){
 return generated?sourceTime-(1.-std::clamp(position,0.,1.))*pairInterval:sourceTime;
}

// Placing the interpolated phase of a long pair (a game hitch: one source frame
// held for three capture frames) at its exact time needs (1-p)*span extra
// latency. Taken into the latency target, every hitch would raise it and the
// slow release would follow: the target itself would pulse. The span used for
// the generated phase is therefore capped at the recent typical span; real frames
// keep their exact source time, only the in-between phase of a hitch is placed at
// the normal spacing before its real frame.
class PairSpan {
 std::deque<double> recent;
 std::vector<double> scratch;
public:
 std::size_t history=32; double headroom=1.1;
 void reset(){recent.clear();}
 double cap(double span){
  if(!std::isfinite(span)||span<=0)return span;
  double limit=span;
  if(recent.size()>=8){
   scratch.assign(recent.begin(),recent.end());
   const auto k=scratch.size()*3/4;
   std::nth_element(scratch.begin(),scratch.begin()+std::ptrdiff_t(k),scratch.end());
   limit=scratch[k]*headroom;
  }
  recent.push_back(span);if(recent.size()>history)recent.pop_front();
  return std::min(span,limit);
 }
};

// One presentation latency after the nominal time, with hysteresis.
// - Requirements are pooled per 100 ms bin; the target covers the worst bin of
//   the last 10 s except the two worst. A recurring stage tail (NVENC, a second
//   capture client) is covered instead of chased; a one-off event (a loop stall,
//   a driver hiccup) never moves every later frame.
// - It rises at once, holds while the bin is in the window, then releases by at
//   most 20 ms/s (0.33 ms per 60 fps frame, not visible).
// - The first second after a reset is ignored: initialisation stalls are not a
//   latency requirement.
// Callers report readiness as if every stage had been free: source arrival +
// own processing. Time spent waiting for a slot (mailbox while the queue is
// full, output queue, NR busy with the previous image) must not be included,
// otherwise a high target deepens the queue and feeds itself.
class LatencyTarget {
 std::deque<std::pair<double,double>> bins; // (bin index, worst requirement)
 std::vector<double> scratch;
 double lastUpdate=-1,started=-1;
public:
 double value=.010;
 double margin=.0015,minimum=.002,maximum=.120;
 double window=10.0,binWidth=.1,warmup=1.0;
 std::size_t ignoredBins=2;
 double releasePerSecond=.0005,releaseFraction=.5,maxReleasePerSecond=.020;
 unsigned rises=0; // steps larger than 0.5 ms
 void reset(double initial=.010){bins.clear();value=std::clamp(initial,minimum,maximum);lastUpdate=started=-1;rises=0;}
 void observe(double now,double required){
  if(!std::isfinite(now)||!std::isfinite(required))return;
  if(started<0)started=now;
  if(now-started<warmup)return;
  required=std::clamp(required,0.,maximum);
  const double bin=std::floor(now/binWidth);
  if(!bins.empty()&&bins.back().first==bin)bins.back().second=std::max(bins.back().second,required);
  else bins.emplace_back(bin,required);
  while(bins.front().first<std::floor((now-window)/binWidth))bins.pop_front();
  scratch.clear();for(auto& b:bins)scratch.push_back(b.second);
  const auto k=scratch.size()>ignoredBins?scratch.size()-1-ignoredBins:0;
  std::nth_element(scratch.begin(),scratch.begin()+std::ptrdiff_t(k),scratch.end());
  const double wanted=std::clamp(scratch[k]+margin,minimum,maximum);
  if(wanted>value){if(wanted-value>.0005)++rises;value=wanted;}
  else if(lastUpdate>=0){
   const double rate=std::clamp((value-wanted)*releaseFraction,releasePerSecond,maxReleasePerSecond);
   value=std::max(wanted,value-rate*std::max(0.,now-lastUpdate));
  }
  lastUpdate=now;
 }
 double deadline(double nominal)const{return nominal+value;}
};

// A queued image is obsolete once its successor is already due: showing it would
// only delay the newer one. Returns the number of images skipped.
template<class Queue,class Deadline,class Recycle>
unsigned dropSuperseded(Queue& queue,double now,Deadline deadline,Recycle recycle,std::size_t capacity=6){
 unsigned dropped=0;
 while(queue.size()>1&&(queue.size()>capacity||now>=deadline(queue[1]))){recycle(queue.front());queue.pop_front();++dropped;}
 return dropped;
}
