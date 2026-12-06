#include "../../firmware/voice_box_telegram_v1/PipQueue.h"
#include <cassert>
#include <cstdio>
#include <string>

struct Reader {
  std::string bytes;
  size_t cursor=0;
  bool clean=true;
  int read() { return cursor<bytes.size() ? uint8_t(bytes[cursor++]) : -1; }
  bool closed() const { return clean && cursor==bytes.size(); }
};
int main() {
  const std::string a="1790481000000 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  const std::string b="1790481000001 bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  const std::string body=a+"\n"+b+"\n";
  char output[pip::INBOX_BODY_LIMIT+1]; size_t used=999;
  Reader fixed{body};
  assert(pip::inboxBody(fixed,body.size(),false,output,used));
  assert(std::string(output)==body && used==94);
  Reader chunks{"2f\r\n"+a+"\n\r\n2f;extension=yes\r\n"+b+"\n\r\n0\r\nX-End: yes\r\n\r\n"};
  assert(pip::inboxBody(chunks,-1,true,output,used));
  assert(std::string(output)==body);
  puts("PASS fixed-length and chunked HTTP inbox bodies produce the same queue");
  Reader empty{""};
  assert(pip::inboxBody(empty,0,false,output,used) && used==0);
  Reader emptyChunk{"0\r\n\r\n"};
  assert(pip::inboxBody(emptyChunk,-1,true,output,used) && used==0);
  Reader closed{body};
  assert(pip::inboxBody(closed,-1,false,output,used));
  puts("PASS empty fixed/chunked responses clear unread state; clean EOF supported");
  Reader timeout{body,0,false};
  assert(!pip::inboxBody(timeout,-1,false,output,used));
  Reader truncated{body.substr(0,20)};
  assert(!pip::inboxBody(truncated,body.size(),false,output,used));
  Reader incomplete{"2f\r\n"+a+"\n\r\n"};
  assert(!pip::inboxBody(incomplete,-1,true,output,used));
  Reader oversize{"FFFFFFFF\r\n"};
  assert(!pip::inboxBody(oversize,-1,true,output,used));
  Reader malformed{"hello\r\n"};
  assert(!pip::inboxBody(malformed,-1,true,output,used));
  Reader huge{std::string(1501,'x')};
  assert(!pip::inboxBody(huge,1501,false,output,used));
  puts("PASS timeouts, truncation, invalid chunks and oversized bodies are rejected");
  assert(pip::inboxLine(a.c_str(),a.size()));
  const std::string path="i_1790481000000_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.wav";
  assert(pip::inboxName(path.c_str(),path.size()));
  assert(!pip::inboxName("i_junk.wav",10));
  auto invalid=path; invalid[4]='x'; assert(!pip::inboxName(invalid.c_str(),invalid.size()));
  invalid=path; invalid[20]='z'; assert(!pip::inboxName(invalid.c_str(),invalid.size()));
  puts("PASS only valid chronological inbox filenames can become queue head");
}
