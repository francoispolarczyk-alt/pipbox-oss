#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace pip {
constexpr size_t INBOX_BODY_LIMIT = 1500;
inline bool hexId(const char *p, size_t n) {
  if(n!=32) return false;
  for(size_t i=0;i<n;++i)
    if(!((p[i]>='0' && p[i]<='9') || (p[i]>='a' && p[i]<='f'))) return false;
  return true;
}
inline bool inboxLine(const char *p,size_t n) {
  if(n!=46 || p[13]!=' ' || !hexId(p+14,32)) return false;
  for(size_t i=0;i<13;++i) if(p[i]<'0' || p[i]>'9') return false;
  return true;
}
inline bool inboxName(const char *p,size_t n) {
  if(n!=52 || p[0]!='i' || p[1]!='_' || p[15]!='_' ||
     memcmp(p+48,".wav",4) || !hexId(p+16,32)) return false;
  for(size_t i=2;i<15;++i) if(p[i]<'0' || p[i]>'9') return false;
  return true;
}
// Reader.read() is bounded by a total deadline, returns -1 on close/timeout.
// Reader.closed() distinguishes clean EOF from a timeout for close-delimited
// bodies. Never rely on HTTPClient's unbounded body loop or heap StreamString.
template<class Reader>
bool inboxBody(Reader &r, int expected, bool chunked, char *body, size_t &used) {
  used=0;
  auto bytes=[&](size_t n) {
    if(n>INBOX_BODY_LIMIT-used) return false;
    while(n--) { int ch=r.read(); if(ch<0) return false; body[used++]=char(ch); }
    return true;
  };
  if(chunked) {
    for(;;) {
      size_t chunk=0, digits=0, lineBytes=0; bool extension=false;
      for(;;) {
        int ch=r.read();
        if(ch<0 || ++lineBytes>128) return false;
        if(ch=='\r') { if(r.read()!='\n') return false; break; }
        if(ch==';') { extension=true; continue; }
        if(extension) continue;
        int v=ch>='0' && ch<='9' ? ch-'0' : ch>='a' && ch<='f' ? ch-'a'+10 :
              ch>='A' && ch<='F' ? ch-'A'+10 : -1;
        if(v<0 || ++digits>8) return false;
        chunk=chunk*16+size_t(v);
        if(chunk>INBOX_BODY_LIMIT) return false;
      }
      if(!digits) return false;
      if(chunk==0) {
        // Consume bounded trailer lines through the final empty line.
        size_t total=0;
        for(;;) {
          size_t line=0;
          for(;;) {
            int ch=r.read();
            if(ch<0 || ++total>1024) return false;
            if(ch=='\r') { if(r.read()!='\n') return false; break; }
            if(ch=='\n') return false;
            ++line;
          }
          if(!line) { body[used]=0; return true; }
        }
      }
      if(!bytes(chunk) || r.read()!='\r' || r.read()!='\n') return false;
    }
  }
  if(expected>=0) {
    if(!bytes(size_t(expected))) return false;
  } else {
    for(;;) {
      int ch=r.read();
      if(ch<0) { if(!r.closed()) return false; break; }
      if(used==INBOX_BODY_LIMIT) return false;
      body[used++]=char(ch);
    }
  }
  body[used]=0;
  return true;
}
}
