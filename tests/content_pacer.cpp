// Unit tests for ContentPacer.hpp plus a deterministic pipeline simulation that
// compares the legacy free-running FramePacer with content-clock deadlines.
// The simulation mirrors the live NR path in main.cpp (source > FG 2x > NR,
// one NR frame in flight, 1 ms polling, tearing present). Stage latencies are
// taken from preview.19 telemetry recorded on the user's RTX 5070 Ti with and
// without OBS (see docs/obs-pulsing.md). It is a model, not a display capture.
#include "ContentPacer.hpp"
#include "FramePacer.hpp"
#include "NrHistory.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

static void require(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}

static void testSourceClock(){
 SourceClock clock;std::mt19937 rng(7);std::exponential_distribution<double> late(1/.002);
 double worst=0;std::vector<double> errors;
 for(int k=0;k<6000;++k){
  const double pts=k/59.94,arrival=10+pts+.003+late(rng);
  const double mapped=clock.map(arrival,pts);
  require(mapped<=arrival+1e-12,"mapped source time must never be in the future");
  require(arrival-mapped<=clock.maxCorrection+1e-12,"correction is bounded");
  if(k>120){errors.push_back(std::abs(mapped-(10+pts+.003)));worst=std::max(worst,errors.back());}
 }
 std::sort(errors.begin(),errors.end());
 require(errors[std::size_t(errors.size()*.999)]<.0015,"de-jittered clock must remove callback jitter");
 // A frame far later than the clock floor keeps at most maxCorrection.
 require(std::abs(clock.map(10+6000/59.94+.003+.050,6000/59.94)-(10+6000/59.94+.053-clock.maxCorrection))<1e-9,"late frame correction is capped");
 // Timestamp clock slower than arrivals (59.94 Hz signal stamped as 60 Hz): bounded error.
 clock.reset();worst=0;
 for(int k=0;k<6000;++k){const double pts=k/60.,arrival=k/59.94+.004+late(rng);const double m=clock.map(arrival,pts);if(k>120)worst=std::max(worst,(k/59.94+.004)-m);}
 require(worst<.004,"envelope must follow clock drift");
 // Missing or non-advancing timestamps fall back to arrival time.
 clock.reset();require(clock.map(5,-1)==5,"no timestamp");require(clock.map(6,1)==6&&clock.map(6.016,1)==6.016&&!clock.tracking(),"repeated timestamp");
 // A timestamp base jump restarts the envelope instead of mapping into the past.
 clock.reset();for(int k=0;k<100;++k)clock.map(1+k/60.,k/60.);
 require(std::abs(clock.map(3,100)-3)<1e-9,"timestamp jump");
}

static void testLatencyTarget(){
 LatencyTarget t;t.reset(.010);
 t.observe(0,.050);t.observe(.5,.050);require(std::abs(t.value-.010)<1e-12,"initialisation stalls are ignored");
 double time=1;
 auto easyUntil=[&](double end){for(;time<end-1e-9;time+=.01){const double before=t.value;t.observe(time,.005);
  require(before-t.value<=t.maxReleasePerSecond*.01+1e-12,"release never jumps");}};
 easyUntil(6);require(t.value<.0075,"settle near recent requirement");
 t.observe(6.0,.030);t.observe(6.2,.030);require(t.value<.0075,"two one-off events are ignored");
 t.observe(6.4,.030);require(std::abs(t.value-.0315)<1e-9,"a recurring tail is covered at once");
 time=6.41;easyUntil(16.0);require(std::abs(t.value-.0315)<1e-9,"hold while the tail is in the window");
 easyUntil(16.5);require(t.value<.0315&&t.value>.020,"release gradually");
 easyUntil(40);require(std::abs(t.value-.0065)<1e-6,"settle at recent requirement plus margin");
 t.observe(40.0,1.0);t.observe(40.1,1.0);t.observe(40.2,1.0);require(t.value==t.maximum,"bounded");
}

static void testDropSuperseded(){
 std::deque<double> q{1,2,3};unsigned recycled=0;auto recycle=[&](double){++recycled;};
 require(dropSuperseded(q,1.5,[](double d){return d;},recycle)==0&&q.size()==3,"nothing due yet");
 require(dropSuperseded(q,2.0,[](double d){return d;},recycle)==1&&q.front()==2,"successor due");
 require(dropSuperseded(q,9,[](double d){return d;},recycle)==1&&q.size()==1&&recycled==2,"keep newest");
 std::deque<double> big{9,9,9,9,9,9,9,9};dropSuperseded(big,0,[](double d){return d;},recycle,6);require(big.size()==6,"capacity");
}

// changeProb 0: a 30 fps game (every other capture frame, 2 % three-frame holds);
// otherwise each 59.94 Hz capture frame carries new content with this probability.
// vblankHz 0: present at any time (independent flip); otherwise a windowed swap
// chain composed at this refresh rate: one present per refresh, permit at vblank.
// loopStalls: render-loop pauses of 15-21 ms per second (live loop_gap_max_ms ~21).
struct Scenario {const char* name;double vfgMs,vfgSd,nrMs,nrSd,nrTailProb,nrTailMs,arrivalJitterMs,burstProb,changeProb,vblankHz,loopStalls;};
// Plain display intervals are reported for reference only: a game frame held for
// three capture frames should be shown longer, so a steady interval is not the
// goal. Judder compares each display interval with the content interval it
// represents (true capture time of the image, phase-adjusted for generated ones).
// Real-frame judder compares consecutive real frames only: generated phases
// inside a game hitch are placed by design (see PairSpan), real frames are not.
struct Result {double p5,p50,p95,p99,judderP95,judderP99,judderRate,realJudderP99,realJudderRate,meanLatencyMs,mailboxDropsPerSecond,outputDropsPerSecond,displayedPerSecond;unsigned targetRises;double lateLatencyMs;};

// Lognormal around a mean with given sd, plus a rare tail (other GPU clients).
static double stage(std::mt19937& rng,double meanMs,double sdMs,double tailProb=0,double tailMs=0){
 const double s2=std::log(1+sdMs*sdMs/(meanMs*meanMs));std::lognormal_distribution<double> d(std::log(meanMs)-s2/2,std::sqrt(s2));
 std::uniform_real_distribution<double> u(0,1);double v=d(rng);if(u(rng)<tailProb)v+=tailMs*u(rng);return v/1000;
}

// Legacy: free-running FramePacer, NR result taken when the cadence is due.
// Coupled: content deadlines, NR result taken only at its deadline (first v4), so
//   NR idles while a finished image waits and cannot start the next one.
// Decoupled: content deadlines, NR result moved to a post-NR queue as soon as it
//   is ready; NR runs back to back and the display picks due images.
enum class Mode {Legacy,Coupled,Decoupled};
static const char* modeName(Mode m){return m==Mode::Legacy?"legacy-pacer":m==Mode::Coupled?"content-coupled":"content-clock";}

// stallAt: the render loop stops for 400 ms (capture keeps delivering) to check
// that a one-off event does not leave a raised latency target behind.
static Result simulate(const Scenario& sc,Mode mode,unsigned seed,double seconds=180,double stallAt=-1){
 const bool content=mode!=Mode::Legacy;
 std::mt19937 rng(seed);std::uniform_real_distribution<double> u(0,1);std::exponential_distribution<double> jitter(1/(sc.arrivalJitterMs/1000));
 struct Item{bool generated;double position,sourceTime,clock,nominal,readyAt,truth,takeDelay;};
 std::vector<std::pair<double,double>> changed; // (arrival, pts)
 {int next=0;int hold=2;for(int k=0;k<int(seconds*59.94);++k){const double pts=k/59.94;
   double arrival=pts+.003+jitter(rng);if(u(rng)<sc.burstProb)arrival+=.012*u(rng);
   if(sc.changeProb>0){if(k==0||u(rng)<sc.changeProb)changed.push_back({arrival,pts});}
   else if(k==next){changed.push_back({arrival,pts});hold=u(rng)<.02?3:2;next=k+hold;}}}
 std::sort(changed.begin(),changed.end());
 FramePacer pacer;SourceClock clock;LatencyTarget target;PairSpan span;target.reset(.010);
 std::optional<Item> mailbox;double emaInterval=1./30,lastChanged=0;
 std::deque<Item> queue,finished;bool pending=false;double vfgDone=0;Item pairG{},pairC{};
 bool havePrevious=false;double previousArrival=0,previousClock=0,previousTruth=0;
 enum{Idle,Working}nr=Idle;double nrDone=0,nrSubmitted=0;std::optional<Item> nrPending;
 const double refresh=sc.vblankHz>0?1/sc.vblankHz:0;long long lastVblank=-1;bool permit=true;
 std::vector<double> shown,shownTruth,realShown,realTruth;std::vector<double> latency;
 unsigned mailboxDrops=0,outputDrops=0;std::size_t next=0;double late=0,stalledUntil=0;unsigned lateCount=0;
 auto deadline=[&](const Item& i){return target.deadline(i.nominal);};
 auto present=[&](const Item& i,double t){
  shown.push_back(t);shownTruth.push_back(i.truth);latency.push_back(t-i.sourceTime);if(t>30){late+=t-i.sourceTime;++lateCount;}
  if(!i.generated){realShown.push_back(t);realTruth.push_back(i.truth);}pacer.presented(t);if(refresh>0)permit=false;
 };
 for(double t=0;t<seconds;t+=.001){
  while(next<changed.size()&&changed[next].first<=t){
   auto [arrival,pts]=changed[next++];const double mapped=clock.map(arrival,pts);
   if(lastChanged>0){double gap=arrival-lastChanged;if(gap>1./240&&gap<.12)emaInterval=emaInterval*.8+gap*.2;}lastChanged=arrival;
   if(mailbox)++mailboxDrops;mailbox=Item{false,0,arrival,content?mapped:arrival,0,0,pts,0};
  }
  if(stallAt>0&&t>=stallAt&&t<stallAt+.4)continue;
  if(t<stalledUntil)continue;
  if(sc.loopStalls>0&&u(rng)<sc.loopStalls/1000)stalledUntil=t+.015+.006*u(rng);
  if(refresh>0){const auto vb=(long long)std::floor(t/refresh);if(vb!=lastVblank){lastVblank=vb;permit=true;}}
  // VFG completion enqueues the interpolated phase and the real frame together.
  // Readiness excludes the time the source waited in the mailbox for queue room.
  if(pending&&t>=vfgDone){pending=false;pairG.readyAt=pairC.readyAt=t-pairC.takeDelay;queue.push_back(pairG);queue.push_back(pairC);
   if(content){target.observe(t,pairG.readyAt-pairG.nominal);target.observe(t,pairC.readyAt-pairC.nominal);}}
  const bool accepts=content?queue.size()+finished.size()+2<=6:queue.size()<2;
  if(!pending&&accepts&&mailbox){Item b=*mailbox;mailbox.reset();b.takeDelay=std::max(0.,t-b.sourceTime);
   const double pairInterval=havePrevious?std::clamp(b.clock-previousClock,1./120,.1):1./30;
   b.nominal=b.clock;pairC=b;pairG=b;pairG.generated=true;pairG.position=.5;pairG.nominal=nominalDisplayTime(b.clock,true,.5,span.cap(pairInterval));
   pairG.truth=havePrevious?nominalDisplayTime(b.truth,true,.5,b.truth-previousTruth):b.truth;
   if(havePrevious&&b.sourceTime-previousArrival<.12){pending=true;vfgDone=t+.0015+stage(rng,sc.vfgMs,sc.vfgSd);}
   else{pairC.readyAt=t-b.takeDelay;queue.push_back(pairC);}
   havePrevious=true;previousArrival=b.sourceTime;previousClock=b.clock;previousTruth=b.truth;
  }
  pacer.setCadence(emaInterval,2);
  if(nr==Working&&t>=nrDone){
   if(mode==Mode::Decoupled){
    target.observe(t,nrPending->readyAt+(nrDone-nrSubmitted)-nrPending->nominal);
    finished.push_back(*nrPending);nr=Idle;nrPending.reset();
   }else if(permit&&(content?t>=deadline(*nrPending):pacer.due(t))){
    if(content)target.observe(t,nrPending->readyAt+(nrDone-nrSubmitted)-nrPending->nominal);
    present(*nrPending,t);nr=Idle;nrPending.reset();
   }
  }
  if(mode==Mode::Decoupled&&permit&&!finished.empty()){
   outputDrops+=dropSuperseded(finished,t,deadline,[](const Item&){},4);
   if(t>=deadline(finished.front())){present(finished.front(),t);finished.pop_front();}
  }
  if(nr==Idle&&!queue.empty()){
   if(content)outputDrops+=dropSuperseded(queue,t,deadline,[](const Item&){},6);
   else outputDrops+=trimNrQueue(queue,2,emaInterval,t,[](const Item&){});
   nrPending=queue.front();queue.pop_front();nr=Working;nrSubmitted=t;nrDone=t+stage(rng,sc.nrMs,sc.nrSd,sc.nrTailProb,sc.nrTailMs);
  }
 }
 std::vector<double> iv,judder;
 for(std::size_t i=1;i<shown.size();++i)if(shown[i]>10){
  iv.push_back((shown[i]-shown[i-1])*1000);
  judder.push_back(std::abs((shown[i]-shown[i-1])-(shownTruth[i]-shownTruth[i-1]))*1000);
 }
 std::vector<double> realJudder;
 for(std::size_t i=1;i<realShown.size();++i)if(realShown[i]>10)realJudder.push_back(std::abs((realShown[i]-realShown[i-1])-(realTruth[i]-realTruth[i-1]))*1000);
 std::sort(iv.begin(),iv.end());std::sort(judder.begin(),judder.end());std::sort(realJudder.begin(),realJudder.end());
 auto q=[](const std::vector<double>& v,double p){return v[std::min(v.size()-1,std::size_t(p*double(v.size())))];};
 double events=0,realEvents=0;for(double j:judder)events+=j>4.;for(double j:realJudder)realEvents+=j>4.;
 double lat=0;for(double l:latency)lat+=l;
 return {q(iv,.05),q(iv,.5),q(iv,.95),q(iv,.99),q(judder,.95),q(judder,.99),events/(seconds-10),
  q(realJudder,.99),realEvents/(seconds-10),1000*lat/double(latency.size()),mailboxDrops/seconds,outputDrops/seconds,double(shown.size())/seconds,target.rises,1000*late/double(std::max(1u,lateCount))};
}

static int run();
int main(){
 std::setvbuf(stdout,nullptr,_IONBF,0);
 try{return run();}catch(const std::exception& e){std::printf("FAILED: %s\n",e.what());return 1;}
}

static int run(){
 testSourceClock();testLatencyTarget();testDropSuperseded();
 // Telemetry medians (preview.19, 2560x1440 VFG 2x medium, NR 1 pass):
 // quiet: VFG 3.1 ms, NR worker 5.6 ms (p95 6.3), callback sd ~0.8 ms.
 // OBS running: VFG 4.2 ms, NR worker 8.6 ms (p95 11.6), callback sd ~2 ms.
 // Live 2026-12-05 (preview.20 + v4, OBS, window on 165 Hz): content 45-50 fps,
 // NR worker 5.3-7 ms, ~20 superseded images/s while NR waited for each deadline.
 const Scenario scenarios[]={
  {"30fps quiet",3.1,.35,5.6,.5,.002,10,.8,.002,0,0,0},
  {"30fps OBS",4.2,.6,8.3,1.3,.03,8,2.0,.03,0,0,0},
  {"48fps OBS 165Hz window",4.2,.6,6.0,.7,.03,8,2.0,.03,.8,165,0},
  {"48fps OBS window stalls",4.2,.6,6.0,.7,.03,8,2.0,.03,.8,165,1}};
 auto print=[](const Scenario& sc,Mode m,const Result& r){
  std::printf("%-24s %-15s interval p5/p50/p95/p99 %2.0f/%2.0f/%2.0f/%2.0f ms | judder all p99 %4.1f ms >4ms %4.2f/s | real p99 %4.1f ms >4ms %4.2f/s | latency %5.1f ms | drops mailbox %5.2f/s output %5.2f/s | shown %5.1f/s | rises %u\n",
   sc.name,modeName(m),r.p5,r.p50,r.p95,r.p99,r.judderP99,r.judderRate,r.realJudderP99,r.realJudderRate,r.meanLatencyMs,r.mailboxDropsPerSecond,r.outputDropsPerSecond,r.displayedPerSecond,r.targetRises);};
 for(const auto& sc:scenarios){
  const Result legacy=simulate(sc,Mode::Legacy,1234),coupled=simulate(sc,Mode::Coupled,1234),content=simulate(sc,Mode::Decoupled,1234);
  print(sc,Mode::Legacy,legacy);print(sc,Mode::Coupled,coupled);print(sc,Mode::Decoupled,content);
  if(sc.loopStalls==0)require(content.realJudderP99<3.,"content clock keeps real frames on content timing");
  require(content.realJudderRate<=coupled.realJudderRate+.05&&content.realJudderP99<=coupled.realJudderP99+.5,"NR must not wait for display deadlines");
  require(content.meanLatencyMs<60,"bounded latency");
  require(content.realJudderRate<.25*legacy.realJudderRate+.05,"content clock must cut real-frame judder");
  require(content.judderRate<=legacy.judderRate+.15,"content clock must not add judder");
  // Windowed at 165 Hz the legacy pacer is faster only because it drops images and
  // shows real frames up to 13 ms off; allow the content clock a little more there.
  require(content.meanLatencyMs<legacy.meanLatencyMs+(sc.vblankHz>0?10:2),"content clock must not add latency");
  require(content.outputDropsPerSecond+content.mailboxDropsPerSecond<=legacy.outputDropsPerSecond+legacy.mailboxDropsPerSecond+.1,"content clock must not lose more images");
  require(content.displayedPerSecond>=legacy.displayedPerSecond-.2,"no lost throughput");
 }
 // A 400 ms render-loop stall at 20 s must not leave a raised target behind.
 const Result steady=simulate(scenarios[1],Mode::Decoupled,1234,60),stalled=simulate(scenarios[1],Mode::Decoupled,1234,60,20);
 std::printf("30fps OBS content-clock stall at 20 s: latency after 30 s %5.1f ms (no stall %5.1f ms)\n",stalled.lateLatencyMs,steady.lateLatencyMs);
 require(stalled.lateLatencyMs<steady.lateLatencyMs+3,"content clock recovers from a one-off stall");
 std::puts("content pacer tests passed");
 return 0;
}
