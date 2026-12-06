#include "../../firmware/voice_box_telegram_v1/PipControls.h"
#include <cassert>
#include <cstdio>
#include <vector>
using pip::ButtonAction;

int main() {
  // UI keeps sampling during an 8-second network stall. Main processes the
  // buffered events afterwards: a complete short tap must survive intact.
  pip::ButtonInput b;
  std::vector<pip::ButtonEvent> events;
  pip::UnreadBlink blink;
  unsigned transitions = 0;
  bool prev = false;
  for (uint32_t t=0; t<=8000; t+=5) {
    const bool down = t>=1000 && t<1150;
    auto event = b.sample(down,t);
    if (event.action != ButtonAction::None) events.push_back(event);
    const bool led=blink.sample(true,t);
    if (led!=prev) ++transitions;
    prev=led;
  }
  assert(events.size()==1 && events[0].action==ButtonAction::Tap);
  assert(transitions==21);
  puts("PASS tap survives blocked main loop; unread LED continues blinking");

  pip::ButtonInput hold;
  events.clear();
  for (uint32_t t=0;t<2000;t+=5) {
    auto event=hold.sample(t>=100 && t<1500,t);
    if (event.action!=ButtonAction::None) events.push_back(event);
  }
  assert(events.size()==2 && events[0].action==ButtonAction::Hold &&
    events[1].action==ButtonAction::Release && events[0].pressId==events[1].pressId);
  assert(!hold.down() && !hold.held());
  puts("PASS hold/release cannot become a playback tap");

  pip::ButtonInput bounce;
  for(uint32_t t=0;t<100;t+=5)
    assert(bounce.sample((t/5)%2,t).action==ButtonAction::None);
  for(uint32_t t=100;t<200;t+=5)
    assert(bounce.sample(false,t).action==ButtonAction::None);
  puts("PASS switch bounce does not produce a message action");

  pip::ButtonInput wrap;
  events.clear();
  const uint32_t origin=UINT32_MAX-100;
  for(uint32_t t=0;t<1200;t+=5) {
    auto event=wrap.sample(t>=10 && t<800,origin+t);
    if(event.action!=ButtonAction::None) events.push_back(event);
  }
  assert(events.size()==2 && events[0].action==ButtonAction::Hold &&
    events[1].action==ButtonAction::Release);
  pip::UnreadBlink w;
  assert(w.sample(true,UINT32_MAX-100));
  assert(!w.sample(true,399));
  assert(!w.sample(false,600));
  assert(w.sample(true,601));
  puts("PASS timers survive millis rollover; last message turns LED off");

  uint8_t header[44] = {};
  auto p16=[&](int i,uint16_t v){header[i]=v;header[i+1]=v>>8;};
  auto p32=[&](int i,uint32_t v){p16(i,v);p16(i+2,v>>16);};
  memcpy(header,"RIFF",4);p32(4,32036);memcpy(header+8,"WAVEfmt ",8);
  p32(16,16);p16(20,1);p16(22,1);p32(24,16000);p32(28,32000);
  p16(32,2);p16(34,16);memcpy(header+36,"data",4);p32(40,32000);
  assert(pip::validWav(header,32044));
  assert(!pip::validWav(header,32042));
  p16(22,2);assert(!pip::validWav(header,32044));p16(22,1);
  p32(24,48000);assert(!pip::validWav(header,32044));p32(24,16000);
  assert(!pip::validWav(header,44));
  puts("PASS playback rejects truncated, empty, or incompatible WAV files");
}
