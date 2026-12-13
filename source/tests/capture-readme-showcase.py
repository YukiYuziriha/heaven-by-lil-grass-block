"""Render and verify the README's offscreen UI showcases."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

PROJECT = Path(__file__).resolve().parents[2]
MEDIA = PROJECT / 'docs/showcase'
DEFAULT_EXE = PROJECT / 'source/build/VocalStackEditorTests_artefacts/Release/VocalStackEditorTests.exe'
GIF_FRAME_DELAY_SECONDS = .08
FRAME_COUNT, WIDTH, HEIGHT = 100, 1600, 1060
SCENES = {
    'multiband': ('multiband-routing', 22),
    'granular': ('granular-routing', 37),
    'neon': ('neon-routing', None),
    'grass': ('grass-block-stack', None),
}


def run(*command, **kwargs):
    return subprocess.run(command, check=True, timeout=100, **kwargs)


def verify(gif, png):
    def probe(path):
        result = run('ffprobe', '-v', 'error', '-count_frames', '-select_streams', 'v:0',
                     '-show_entries', 'stream=width,height,nb_read_frames,duration',
                     '-of', 'json', path, capture_output=True, text=True)
        return json.loads(result.stdout)['streams'][0]

    video = probe(gif)
    streams = [(gif, video, FRAME_COUNT)]
    if png is not None:
        streams.append((png, probe(png), 1))
    for path, stream, count in streams:
        if (stream['width'], stream['height'], int(stream['nb_read_frames'])) != (WIDTH, HEIGHT, count):
            raise RuntimeError(f'{path.name}: unexpected image geometry or frame count: {stream}')
    if abs(float(video['duration']) - FRAME_COUNT * GIF_FRAME_DELAY_SECONDS) > .01:
        raise RuntimeError(f'{gif.name}: unexpected duration: {video}')
    if b'NETSCAPE2.0\x03\x01\x00\x00' not in gif.read_bytes():
        raise RuntimeError(f'{gif.name}: missing infinite loop extension')
    result = run('ffmpeg', '-v', 'error', '-i', gif, '-f', 'framemd5', '-',
                 capture_output=True, text=True)
    hashes = [line.rsplit(',', 1)[-1].strip() for line in result.stdout.splitlines()
              if line and not line.startswith('#')]
    if len(set(hashes)) < FRAME_COUNT * .8:
        raise RuntimeError(f'{gif.name}: too few distinct decoded frames')
    print(f'{gif.name}: {WIDTH}×{HEIGHT}, {len(hashes)} frames, {len(set(hashes))} distinct, '
          f'{video["duration"]} s, {gif.stat().st_size:,} bytes', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=DEFAULT_EXE)
    parser.add_argument('--scene', choices=SCENES, action='append')
    args = parser.parse_args()
    if not args.exe.is_file():
        parser.error(f'Build VocalStackEditorTests first: {args.exe}')
    for tool in ('ffmpeg', 'ffprobe'):
        if not shutil.which(tool):
            parser.error(f'{tool} is required on PATH')

    with tempfile.TemporaryDirectory(prefix='heaven-showcase-') as temp:
        scratch = Path(temp)
        assets = []
        for slug in args.scene or SCENES:
            name, poster = SCENES[slug]
            frames = scratch / slug
            run(args.exe.resolve(), '--render-readme-showcase', slug, frames, cwd=PROJECT)
            if len(list(frames.glob('frame-*.png'))) != FRAME_COUNT:
                raise RuntimeError(f'{slug}: incomplete capture')
            gif = scratch / f'{name}.gif'
            png = None
            run('ffmpeg', '-v', 'error', '-y', '-framerate', str(1 / GIF_FRAME_DELAY_SECONDS), '-i', frames / 'frame-%03d.png',
                '-filter_complex', 'split[a][b];[a]palettegen=stats_mode=full[p];'
                '[b][p]paletteuse=dither=bayer:bayer_scale=4:diff_mode=rectangle',
                '-loop', '0', gif)
            if poster is not None:
                png = scratch / f'{name}.png'
                shutil.copyfile(frames / f'frame-{poster:03d}.png', png)
                assets.append(png)
            verify(gif, png)
            assets.append(gif)
        for asset in assets:
            shutil.copyfile(asset, MEDIA / asset.name)


if __name__ == '__main__':
    main()
