"""Build and run tests/report_pack_check.c (the problem report's JPEG, deflate, AVI and zip writers), then open what it
wrote: the zip with Python's zipfile (every CRC and the deflated text) and the AVI with ffprobe when it is on PATH.

    python tests/report_pack_check.py [--cc clang]

No game files, no build of the game.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / ('report_pack_check' + ('.exe' if os.name == 'nt' else ''))
        src = [ROOT / 'tests' / 'report_pack_check.c'] + [ROOT / 'runtime' / f for f in
                                                          ('jpeg_enc.c', 'report_pack.c', 'deflate_fixed.c')]
        cmd = [args.cc, '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Wno-unused-function', '-I', str(ROOT / 'runtime'),
               *map(str, src), '-o', str(exe)]
        if os.name != 'nt':
            cmd.append('-lm')
        subprocess.run(cmd, check=True)
        if subprocess.run([str(exe), tmp]).returncode:
            return 1
        failures = 0
        with zipfile.ZipFile(Path(tmp) / 'check.zip') as z:
            bad = z.testzip()
            if bad:
                print(f'FAIL zip: bad CRC in {bad}')
                failures += 1
            names = z.namelist()
            if names != ['video.avi', 'log.txt', 'empty.txt', 'sub/ünï.txt']:
                print(f'FAIL zip names: {names}')
                failures += 1
            if z.read('log.txt') != (Path(tmp) / 'check.txt').read_bytes():
                print('FAIL zip: log.txt differs')
                failures += 1
            if z.getinfo('log.txt').compress_type != zipfile.ZIP_DEFLATED:
                print('FAIL zip: log.txt not deflated')
                failures += 1
            if z.read('video.avi') != (Path(tmp) / 'check.avi').read_bytes():
                print('FAIL zip: video.avi differs')
                failures += 1
        ffprobe = shutil.which('ffprobe')
        if ffprobe:
            out = subprocess.run([ffprobe, '-v', 'error', '-count_frames', '-select_streams', 'v:0', '-show_entries',
                                  'stream=codec_name,width,height,nb_read_frames,r_frame_rate', '-of', 'csv=p=0',
                                  str(Path(tmp) / 'check.avi')], capture_output=True, text=True)
            got = out.stdout.strip()
            print(f'ffprobe: {got} {out.stderr.strip()}')
            if got != 'mjpeg,320,180,1000000/66667,30' or out.stderr.strip():
                print('FAIL avi: ffprobe expected mjpeg,320,180,1000000/66667,30')
                failures += 1
            out_av = subprocess.run([ffprobe, '-v', 'error', '-count_frames', '-select_streams', 'v:0', '-show_entries',
                                     'stream=codec_name,width,height,nb_read_frames,r_frame_rate', '-of', 'csv=p=0',
                                     str(Path(tmp) / 'check_audio.avi')], capture_output=True, text=True)
            got_av = out_av.stdout.strip()
            print(f'ffprobe audio avi v:0: {got_av} {out_av.stderr.strip()}')
            if got_av != 'mjpeg,320,180,1000000/66667,30' or out_av.stderr.strip():
                print('FAIL avi+audio v:0: ffprobe expected mjpeg,320,180,1000000/66667,30')
                failures += 1
            out_a = subprocess.run([ffprobe, '-v', 'error', '-select_streams', 'a:0', '-show_entries',
                                    'stream=codec_name,sample_rate,channels,nb_frames', '-of', 'csv=p=0',
                                    str(Path(tmp) / 'check_audio.avi')], capture_output=True, text=True)
            got_a = out_a.stdout.strip()
            print(f'ffprobe audio avi a:0: {got_a} {out_a.stderr.strip()}')
            if got_a != 'pcm_s16le,24000,1,48000' or out_a.stderr.strip():
                print('FAIL avi+audio a:0: ffprobe expected pcm_s16le,24000,1,48000')
                failures += 1
        else:
            print('ffprobe not on PATH: AVI not opened')
        print('report_pack_check.py: ' + (f'{failures} failures' if failures else 'ok'))
        return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
