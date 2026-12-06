#include "../../firmware/voice_box_telegram_v1/PipOutbox.h"
#include <cassert>
#include <cstdio>
void p16(std::vector<uint8_t> &v,size_t at,uint16_t n) { v[at]=n;v[at+1]=n>>8; }
void p32(std::vector<uint8_t> &v,size_t at,uint32_t n) { p16(v,at,n);p16(v,at+2,n>>16); }
std::vector<uint8_t> wave() {
  std::vector<uint8_t> v(3244); memcpy(v.data(),"RIFF",4);p32(v,4,v.size()-8);
  memcpy(v.data()+8,"WAVEfmt ",8);p32(v,16,16);p16(v,20,1);p16(v,22,1);
  p32(v,24,16000);p32(v,28,32000);p16(v,32,2);p16(v,34,16);
  memcpy(v.data()+36,"data",4);p32(v,40,v.size()-44);return v;
}
int main() {
  const String id="0123456789abcdef0123456789abcdef";
  const String partial="/r_"+id+".part", final="/o_"+id+".wav";
  const String quarantine="/q_"+id+".part";
  auto valid=wave(); assert(pipoutbox::validHeader(valid.data(),valid.size()));
  auto invalid=valid; p32(invalid,40,0);
  assert(!pipoutbox::validHeader(invalid.data(),invalid.size()));
  fakeFiles[partial]=invalid;pipoutbox::recoverInterruptedRecordings();
  assert(!SD.exists(partial) && !SD.exists(final) && fakeFiles.at(quarantine)==invalid);
  fakeFiles.clear();fakeFiles[partial]=valid;pipoutbox::recoverInterruptedRecordings();
  assert(SD.exists(final) && !SD.exists(partial) && fakeFiles.at(final)==valid);
  fakeFiles.clear();fakeFiles[partial]=valid;SD.failRename=true;
  pipoutbox::recoverInterruptedRecordings();assert(SD.exists(partial) && !SD.exists(final));
  SD.failRename=false;pipoutbox::recoverInterruptedRecordings();assert(SD.exists(final));
  fakeFiles.clear();fakeFiles[final]=invalid;
  assert(!pipoutbox::validFile(final));assert(pipoutbox::quarantine(final));
  assert(!SD.exists(final) && fakeFiles.at("/q_"+id+".wav")==invalid);
  fakeFiles[final]=valid;fakeFiles[partial]=invalid;pipoutbox::recoverInterruptedRecordings();
  assert(fakeFiles.at(final)==valid); // Never overwrite a committed message.
  assert(!pipoutbox::validName("/o_not-a-valid-id.wav","o_",".wav"));
  assert(pipoutbox::validName(final,"o_",".wav"));
  std::puts("PASS synthetic SD: header bounds; incomplete quarantine; finalized recovery; rename failure retains bytes; valid outbox never overwritten; legacy invalid quarantine");
}
