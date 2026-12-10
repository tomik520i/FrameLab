#include "ShadowLift.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

static int failures=0;
#define CHECK(c) do{if(!(c)){std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);++failures;}}while(0)

using namespace shadowlift;

struct Image {
 unsigned w,h;std::vector<uint8_t> data;
 Image(unsigned w,unsigned h,uint8_t value=0):w(w),h(h),data(size_t(w)*h*4,value){}
 void set(unsigned x,unsigned y,uint8_t v){auto* p=&data[(size_t(y)*w+x)*4];p[0]=p[1]=p[2]=v;p[3]=255;}
 void fill(unsigned x0,unsigned y0,unsigned x1,unsigned y1,uint8_t v){for(unsigned y=y0;y<y1;++y)for(unsigned x=x0;x<x1;++x)set(x,y,v);}
 float key()const{return sceneKey(data.data(),w,h,w*4);}
};

static void testCurve(){
 for(float s:{0.f,.5f,1.5f,maxCurve}){
  CHECK(curve(0,s)==0.f);CHECK(std::abs(curve(1,s)-1)<1e-6f);
  float previous=-1;for(int i=0;i<=1000;++i){const float x=i/1000.f,y=curve(x,s);CHECK(y>=x-1e-6f);CHECK(y>previous);CHECK(y<=1+1e-6f);previous=y;}
  CHECK(curve(.8f,s)-.8f<=.0045f);           // highlights stay put
 }
 CHECK(curve(.05f,1.8f)>.11f);                 // deep shadows are lifted clearly
 CHECK(std::abs((curve(1e-4f,2)-0)/1e-4f-3)<.01f); // slope at black is 1+s
}

static void testSceneKey(){
 Image gray(128,72,128);CHECK(std::abs(gray.key()-128/255.f)<.005f);
 // A night scene: mostly near black, a lit strip and a bright sign.
 Image night(128,72);night.fill(0,0,128,72,12);night.fill(0,50,128,72,90);night.fill(50,20,60,35,240);
 CHECK(night.key()<.06f);
 // Cinema bars (top and bottom 12 rows) must not darken the key.
 Image bars(128,72);bars.fill(0,12,128,60,128);CHECK(std::abs(bars.key()-128/255.f)<.005f);
 // Pillarbox 4:3 inside 16:9.
 Image pillar(128,72);pillar.fill(16,0,112,72,100);CHECK(std::abs(pillar.key()-100/255.f)<.005f);
 // A black screen stays black and does not crash.
 Image black(128,72);CHECK(black.key()==0.f);
 CHECK(sceneKey(nullptr,0,0,0)<0);
}

static void testController(){
 Controller c;c.mode=1;c.strength=.6f;const float full=.6f*maxCurve;
 double t=0;c.update(t,-1);
 // No measurement yet: hold.
 for(int i=0;i<10;++i)c.update(t+=.05,-1);CHECK(c.applied==0);
 // Dark scene: eases in, not at once.
 c.update(t+=.05,.04f);CHECK(c.applied>0&&c.applied<.2f*full);
 for(int i=0;i<10;++i)c.update(t+=.05,.04f);CHECK(c.applied>.3f*full&&c.applied<.8f*full);
 for(int i=0;i<80;++i)c.update(t+=.05,.04f);CHECK(std::abs(c.applied-full)<.01f*full);
 // Fade to black: hold the lift.
 for(int i=0;i<40;++i)c.update(t+=.05,.002f);CHECK(std::abs(c.applied-full)<.01f*full);
 // Bright scene: backs off within about 0.6 s.
 for(int i=0;i<12;++i)c.update(t+=.05,.45f);CHECK(c.applied<.1f*full);
 // Dusk: partial lift, steady (no oscillation).
 for(int i=0;i<200;++i)c.update(t+=.05,.15f);const float dusk=c.applied;CHECK(dusk>.2f*full&&dusk<.8f*full);
 for(int i=0;i<20;++i){c.update(t+=.05,.15f);CHECK(std::abs(c.applied-dusk)<1e-4f);}
 // A long pause does not jump.
 c.update(t+=10,.04f);CHECK(c.applied<dusk+.3f*(full-dusk));
 // Always and off.
 c.setMode(2);c.update(t+=.05,.9f);CHECK(c.applied==full);CHECK(c.lifting());
 c.toggle();CHECK(c.mode==0);CHECK(!c.lifting());c.update(t+=.05,.04f);CHECK(c.applied==0);
 c.toggle();CHECK(c.mode==2);
 c.setMode(1);c.toggle();c.toggle();CHECK(c.mode==1);
}

static void testSettings(){
 const auto file=std::filesystem::temp_directory_path()/"framelab-shadow-lift-test.txt";
 Controller a;a.setMode(1);a.strength=.35f;a.save(file);
 Controller b;b.load(file);CHECK(b.mode==1&&std::abs(b.strength-.35f)<1e-4f);
 a.setMode(0);a.save(file);Controller c;c.load(file);CHECK(c.mode==0);c.toggle();CHECK(c.mode==1);
 {std::ofstream(file)<<"garbage";}Controller d;d.load(file);CHECK(d.mode==0&&std::abs(d.strength-.6f)<1e-6f);
 std::filesystem::remove(file);Controller e;e.load(file);CHECK(e.mode==0); // missing file: off
}

int main(){
 setvbuf(stdout,nullptr,_IONBF,0);
 testCurve();testSceneKey();testController();testSettings();
 if(failures){std::printf("%d failure(s)\n",failures);return 1;}
 std::printf("shadow lift: all checks passed\n");return 0;
}
