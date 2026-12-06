#include "../../firmware/voice_box_telegram_v1/PipControls.h"
#include "../../firmware/voice_box_telegram_v1/PipChime.h"
#include <cassert>
#include <algorithm>
#include <initializer_list>
#include <cmath>
#include <cstdio>
int main() {
  pip::UnreadBlink blink;
  assert(blink.sample(true,0));
  assert(blink.sample(true,399));
  assert(!blink.sample(true,400));
  assert(blink.sample(true,450,true)); // playback changes phase immediately
  assert(blink.sample(true,549,true));
  assert(!blink.sample(true,550,true));
  assert(blink.sample(true,650,true));
  assert(blink.sample(true,700,false)); // normal waiting resumes
  assert(blink.sample(true,1099,false));
  assert(!blink.sample(true,1100,false));
  assert(!blink.sample(false,1101,false));
  puts("PASS blue LED: 400 ms waiting, 100 ms playback, off when empty");
  for(auto kind : {pip::Chime::Arrival,pip::Chime::Playback}) {
    int peak=0; long long energy=0;
    for(uint32_t i=0;i<pip::chimeSamples(kind);++i) {
      const int v=pip::chimeSample(kind,i);
      peak=std::max(peak,std::abs(v));energy+=v*v;
    }
    assert(peak>4000 && peak<=5520 && energy>0);
    assert(pip::chimeSample(kind,0)==0);
    assert(pip::chimeSample(kind,pip::chimeSamples(kind)-1)==0);
    assert(pip::chimeSample(kind,pip::chimeSamples(kind))==0);
  }
  assert(pip::chimeSamples(pip::Chime::Arrival)!=pip::chimeSamples(pip::Chime::Playback));
  puts("PASS chimes distinct, bounded volume, silent edges, no clipping");
}
