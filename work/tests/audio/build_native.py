from pathlib import Path
import subprocess, concurrent.futures
root = Path(__file__).resolve().parents[2]
lib = root/'libraries/codec-opus/src'
firmware = root/'firmware/voice_box_telegram_v1'
build = root/'build/native-codec'
build.mkdir(parents=True, exist_ok=True)
sources = list(lib.rglob('*.c'))
def compile_one(src):
    obj=build/(str(src.relative_to(lib)).replace('/','_')+'.o')
    subprocess.run(['clang','-c','-O1','-g','-fsanitize=address,undefined','-fno-sanitize=shift,signed-integer-overflow',
                    '-DHAVE_CONFIG_H','-DARDUINO','-I'+str(lib),str(src),'-o',str(obj)],check=True)
    return str(obj)
with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
    objects=list(pool.map(compile_one,sources))
subprocess.run(['clang++','-std=c++17','-O1','-g','-fsanitize=address,undefined',
               '-fno-sanitize=shift,signed-integer-overflow','-I'+str(lib),'-I'+str(firmware),
               str(root/'tests/audio/audio_host.cpp'),str(firmware/'PipAudio.cpp'),*objects,
               '-o',str(build/'audio_host')],check=True)
print('Native codec built with address and undefined-behavior sanitizers.')
