#include "PipAudio.h"
#include <cstdio>
#include <cstring>
struct FileIO : pip::IO {
  FILE *f;
  FileIO(const char *path, const char *mode) : f(fopen(path,mode)) {}
  ~FileIO() { if(f) fclose(f); }
  size_t read(uint8_t *p, size_t n) override { return fread(p,1,n,f); }
  size_t write(const uint8_t *p, size_t n) override { return fwrite(p,1,n,f); }
  bool seek(uint32_t n) override { return fseek(f,n,SEEK_SET)==0; }
};
int main(int argc,char **argv) {
  if(argc!=4) return 2;
  FileIO in(argv[2],"rb"),out(argv[3],"wb");
  if(!in.f||!out.f) return 2;
  return (strcmp(argv[1],"encode")==0 ? pip::encode(in,out,12345) : pip::decode(in,out)) ? 0 : 1;
}
