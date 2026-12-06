#include "PipAudio.h"
#include <opus.h>
#include <stdlib.h>
#include <string.h>
#include <memory>

// Pinned codec-opus uses a single 60 KB heap scratch area. Conversion is
// synchronous on loop(), after recording/download and before HTTPS. Release
// it between files so TLS can reuse this memory. Never call Opus concurrently.
extern "C" { extern char *scratch_ptr; extern char *global_stack; }
namespace pip {
constexpr uint32_t RATE = 16000, MAX_SAMPLES = RATE * 30;
constexpr size_t SCRATCH = 60000, MAX_PACKET = 8192;
struct Scratch {
  bool ready = false;
  Scratch() {
    if (!scratch_ptr && !global_stack) {
      scratch_ptr = static_cast<char *>(malloc(SCRATCH));
      global_stack = scratch_ptr;
      ready = scratch_ptr != nullptr;
    }
  }
  ~Scratch() { if (ready) { free(scratch_ptr); scratch_ptr = global_stack = nullptr; } }
};
uint16_t u16(const uint8_t *p) { return p[0] | (uint16_t(p[1]) << 8); }
uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t(u16(p + 2)) << 16); }
uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t(u32(p + 4)) << 32); }
void p16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }
void p64(uint8_t *p, uint64_t v) { p32(p, v); p32(p + 4, v >> 32); }
uint32_t crcByte(uint32_t crc, uint8_t b) {
  crc ^= uint32_t(b) << 24;
  for (int i = 0; i < 8; ++i) crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0);
  return crc;
}
uint32_t crcBytes(uint32_t crc, const uint8_t *p, size_t n) {
  while (n--) crc = crcByte(crc, *p++);
  return crc;
}
bool readExact(IO &f, uint8_t *p, size_t n) {
  while (n) { size_t got = f.read(p, n); if (!got || got > n) return false; p += got; n -= got; }
  return true;
}
void header(uint8_t *h, uint32_t samples) {
  memset(h, 0, 44); memcpy(h, "RIFF", 4); p32(h+4, samples*2+36);
  memcpy(h+8, "WAVEfmt ", 8); p32(h+16, 16); p16(h+20, 1); p16(h+22, 1);
  p32(h+24, RATE); p32(h+28, RATE*2); p16(h+32, 2); p16(h+34, 16);
  memcpy(h+36, "data", 4); p32(h+40, samples*2);
}
// One packet per output page. Input decoder also handles multi-packet pages
// and packets continued across pages, as produced by Telegram clients.
bool page(IO &out, const uint8_t *packet, size_t n, uint8_t flags,
          uint64_t granule, uint32_t serial, uint32_t seq) {
  uint8_t h[27+255] = {};
  const size_t segments = n/255+1;
  if (segments > 255) return false;
  memcpy(h, "OggS", 4); h[5] = flags; p64(h+6, granule);
  p32(h+14, serial); p32(h+18, seq); h[26] = segments;
  for (size_t i=0; i<segments; ++i) h[27+i] = i+1==segments ? n%255 : 255;
  const size_t hn = 27+segments;
  p32(h+22, crcBytes(crcBytes(0, h, hn), packet, n));
  return out.write(h, hn)==hn && out.write(packet, n)==n;
}
bool encode(IO &wav, IO &ogg, uint32_t serial, Yield tick) {
  uint8_t h[44];
  if (!readExact(wav,h,44) || memcmp(h,"RIFF",4) || memcmp(h+8,"WAVEfmt ",8) ||
      u32(h+16)!=16 || u16(h+20)!=1 || u16(h+22)!=1 || u32(h+24)!=RATE ||
      u16(h+32)!=2 || u16(h+34)!=16 || memcmp(h+36,"data",4)) return false;
  const uint32_t bytes=u32(h+40), samples=bytes/2;
  if (bytes%2 || !samples || samples>MAX_SAMPLES) return false;
  Scratch scratch; if (!scratch.ready) return false;
  int error=0;
  std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> enc(
    opus_encoder_create(RATE,1,OPUS_APPLICATION_RESTRICTED_LOWDELAY,&error), opus_encoder_destroy);
  if (!enc || error!=OPUS_OK) return false;
  if (opus_encoder_ctl(enc.get(),OPUS_SET_BITRATE(24000))!=OPUS_OK ||
      opus_encoder_ctl(enc.get(),OPUS_SET_COMPLEXITY(0))!=OPUS_OK) return false;
  opus_int32 lookahead=0;
  if (opus_encoder_ctl(enc.get(),OPUS_GET_LOOKAHEAD(&lookahead))!=OPUS_OK || lookahead<0 || lookahead>1920) return false;
  uint8_t head[19] = {}; memcpy(head,"OpusHead",8); head[8]=1; head[9]=1;
  p16(head+10,lookahead*3); p32(head+12,RATE);
  uint8_t tags[22] = {}; memcpy(tags,"OpusTags",8); p32(tags+8,6); memcpy(tags+12,"Pipbox",6);
  if (!page(ogg,head,19,2,0,serial,0) || !page(ogg,tags,22,0,0,serial,1)) return false;
  int16_t pcm[320]; uint8_t packet[1276]; uint32_t seq=2, read=0, encoded=0;
  const uint32_t target=samples+lookahead;
  while (encoded<target) {
    memset(pcm,0,sizeof(pcm)); const uint32_t n = samples-read<320 ? samples-read : 320;
    if (!readExact(wav,reinterpret_cast<uint8_t *>(pcm),n*2)) return false;
    read+=n;
    const int size=opus_encode(enc.get(),pcm,320,packet,sizeof(packet));
    if (size<=0) return false;
    encoded+=320; const bool end=encoded>=target;
    if (!page(ogg,packet,size,end?4:0,uint64_t(end?target:encoded)*3,serial,seq++)) return false;
    if (tick) tick();
  }
  uint8_t extra; return wav.read(&extra,1)==0;
}
bool decode(IO &ogg, IO &wav, Yield tick) {
  Scratch scratch; if (!scratch.ready) return false;
  std::unique_ptr<uint8_t[]> packet(new(std::nothrow) uint8_t[MAX_PACKET]);
  std::unique_ptr<int16_t[]> pcm(new(std::nothrow) int16_t[1920*2]);
  if (!packet || !pcm) return false;
  std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> dec(nullptr, opus_decoder_destroy);
  uint32_t serial=0, seq=0, total=0, written=0, packets=0, consumed=0;
  uint16_t preskip=0; uint8_t channels=0; size_t partial=0; bool ended=false;
  uint8_t wh[44]; header(wh,0); if (wav.write(wh,44)!=44) return false;
  while (!ended) {
    uint8_t h[27], lacing[255];
    if (!readExact(ogg,h,27) || memcmp(h,"OggS",4) || h[4]!=0 || (h[5]&~7)) return false;
    if (seq==0) { serial=u32(h+14); if (h[5]!=2) return false; }
    else if (h[5]&2) return false;
    if (u32(h+14)!=serial || u32(h+18)!=seq++ || bool(h[5]&1)!=bool(partial)) return false;
    const uint64_t granule=u64(h+6); const uint32_t expected=u32(h+22); p32(h+22,0);
    uint32_t crc=crcBytes(0,h,27); const size_t count=h[26];
    if (!count || !readExact(ogg,lacing,count)) return false;
    crc=crcBytes(crc,lacing,count); consumed+=27+count;
    const bool eos=h[5]&4;
    if (eos && (granule==UINT64_MAX || granule<uint64_t(total)*3 || granule>uint64_t(MAX_SAMPLES)*3+preskip)) return false;
    for (size_t s=0;s<count;++s) {
      const size_t n=lacing[s]; consumed+=n;
      if (consumed>2000000 || partial+n>MAX_PACKET || !readExact(ogg,packet.get()+partial,n)) return false;
      crc=crcBytes(crc,packet.get()+partial,n); partial+=n;
      if (n==255) continue;
      ++packets;
      if (packets==1) {
        if (partial!=19 || memcmp(packet.get(),"OpusHead",8) || packet[8]!=1 ||
            (packet[9]!=1 && packet[9]!=2) || packet[18]!=0) return false;
        channels=packet[9]; preskip=u16(packet.get()+10); if (preskip>5760) return false;
        int error=0; dec.reset(opus_decoder_create(RATE,channels,&error));
        if (!dec || error!=OPUS_OK || opus_decoder_ctl(dec.get(),OPUS_SET_GAIN(int(int16_t(u16(packet.get()+16)))))!=OPUS_OK) return false;
      } else if (packets==2) {
        if (partial<16 || memcmp(packet.get(),"OpusTags",8)) return false;
      } else {
        if (!partial || packets>1600) return false;
        const int frames=opus_decode(dec.get(),packet.get(),partial,pcm.get(),1920,0);
        if (frames<=0 || total+uint32_t(frames)>MAX_SAMPLES+3840) return false;
        size_t out=0;
        for (int i=0;i<frames;++i) {
          const uint64_t pos=uint64_t(total+i)*3;
          if (pos<preskip || (eos && pos>=granule)) continue;
          if (++written>MAX_SAMPLES) return false;
          const int32_t sample=channels==1 ? pcm[i] : (int32_t(pcm[2*i])+pcm[2*i+1])/2;
          pcm[out++]=sample;
        }
        total+=frames;
        if (out && wav.write(reinterpret_cast<const uint8_t *>(pcm.get()),out*2)!=out*2) return false;
      }
      partial=0; if (tick) tick();
    }
    if (crc!=expected) return false;
    // Ogg Opus granule positions include the OpusHead pre-skip. Decoded
    // frames cover the encoded timeline, so the final granule may be up to
    // `preskip` samples beyond the decoded frame count.
    if (eos) { if (partial || packets<3 || !written || granule>uint64_t(total)*3+preskip) return false; ended=true; }
  }
  uint8_t extra; if (ogg.read(&extra,1)!=0 || !wav.seek(0)) return false;
  header(wh,written); return wav.write(wh,44)==44;
}
}
