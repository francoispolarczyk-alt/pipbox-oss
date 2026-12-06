from pathlib import Path
import math, struct, wave, subprocess, os
r=Path(__file__).resolve().parents[2]
build=r/'build/native-codec'
r=build
def run(*args):
    return subprocess.run(list(map(str,args)),check=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
def make_wav(path, seconds):
    with wave.open(str(path),'wb') as f:
        f.setparams((1,2,16000,0,'NONE','not compressed'))
        f.writeframes(b''.join(struct.pack('<h',int(11000*math.sin(2*math.pi*440*i/16000))) for i in range(round(seconds*16000))))
for seconds in (0.11,1,7.23,30):
    wav=r/f'tone-{seconds}.wav'; make_wav(wav,seconds)
    encoded=r/f'tone-{seconds}.ogg'; decoded=r/'decoded.wav'
    run(r/'audio_host','encode',wav,encoded)
    run('ffmpeg','-v','error','-y','-i',encoded,'-ac','1','-ar','16000','-f','s16le',r/'ffmpeg.pcm')
    assert (r/'ffmpeg.pcm').stat().st_size==round(seconds*16000)*2
    run(r/'audio_host','decode',encoded,decoded)
    with wave.open(str(decoded)) as f: assert f.getnframes()==round(seconds*16000)
    print(f'PASS own encode -> FFmpeg and own decoder: {seconds}s, {encoded.stat().st_size} bytes')
for channels,app in ((1,'voip'),(2,'audio')):
    ogg=r/f'ffmpeg-{channels}.ogg'
    run('ffmpeg','-v','error','-y','-i',r/'tone-30.wav','-ac',channels,'-c:a','libopus','-application',app,'-b:a','32k',ogg)
    run(r/'audio_host','decode',ogg,r/'decoded.wav')
    with wave.open(str(r/'decoded.wav')) as f: assert f.getnframes()==480000 and f.getnchannels()==1
    print(f'PASS FFmpeg {app}/{channels} channels -> own decoder: 30s')
valid=(r/'ffmpeg-1.ogg').read_bytes()
for label, data in [('bad-crc',valid[:100]+bytes([valid[100]^1])+valid[101:]),('truncated',valid[:-1]),('chained',valid+valid)]:
    invalid=r/f'{label}.ogg'; invalid.write_bytes(data)
    result=subprocess.run([str(r/'audio_host'),'decode',str(invalid),str(r/'invalid.wav')],capture_output=True)
    assert result.returncode==1,(label,result.returncode,result.stderr)
    print(f'PASS rejects {label}')
make_wav(r/'too-long.wav',31)
run('ffmpeg','-v','error','-y','-i',r/'too-long.wav','-c:a','libopus',r/'too-long.ogg')
assert subprocess.run([str(r/'audio_host'),'decode',str(r/'too-long.ogg'),str(r/'invalid.wav')],capture_output=True).returncode==1
print('PASS rejects >30 seconds')
