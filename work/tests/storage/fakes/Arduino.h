#pragma once
#include <cstdint>
#include <cstring>
#include <string>
class String : public std::string {
 public:
  using std::string::string;
  String() = default;
  String(const std::string &s) : std::string(s) {}
  bool isEmpty() const { return empty(); }
  bool startsWith(const char *p) const { return rfind(p,0)==0; }
  bool endsWith(const char *p) const { size_t n=strlen(p); return size()>=n && compare(size()-n,n,p)==0; }
  int lastIndexOf(char c) const { size_t p=rfind(c); return p==npos ? -1 : int(p); }
  String substring(size_t a, size_t b=npos) const { return substr(a,b==npos ? npos : b-a); }
};
struct FakeSerial { void println(const char *) {} };
inline FakeSerial Serial;
