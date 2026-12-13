#!/usr/bin/env python3
"""Render a synthetic Original-interface demo with built open-source theme assets.

No device configuration or personal footage is read. The 30-fps host-rendered
animation illustrates navigation; it is not a hardware performance measurement.
"""
import argparse
import json
import pathlib
import shutil
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--renderer', required=True, type=pathlib.Path)
    parser.add_argument('--theme-package', required=True, type=pathlib.Path,
                        help='built open-source dark theme (fonts/icons/LICENSES.md)')
    parser.add_argument('--out', required=True, type=pathlib.Path)
    args = parser.parse_args()
    out = args.out.resolve()
    if out.exists() and any(out.iterdir()):
        parser.error("--out must be an empty directory")
    data = out / 'root' / 'data'
    frames = out / 'frames'
    frames.mkdir(parents=True, exist_ok=True)
    (data / 'themes').mkdir(parents=True, exist_ok=True)
    shutil.copytree(args.theme_package, data / 'themes' / 'dark', dirs_exist_ok=True)
    activities = [('Watch TV', 'watchtv'), ('Play console', 'game'),
                  ('Listen to music', 'music'), ('Watch films', 'movie'),
                  ('Listen to radio', 'hifi'), ('Stream video', 'smarttv'),
                  ('Watch sports', 'watchtv')]
    commands = [('Home', 'home'), ('Guide', 'guide'), ('Subtitles', 'subtitle'),
                ('Menu', 'menu'), ('Input', 'input'), ('Info', 'info'),
                ('Picture', 'picture'), ('Options', 'menu')]
    config = {'version': 1, 'slot': 1,
              'activities': [{'id': str(i + 1), 'name': name, 'icon': icon}
                             for i, (name, icon) in enumerate(activities)],
              'devices': [{'id': 'tv', 'name': 'Television', 'icon': 'watchtv'},
                          {'id': 'audio', 'name': 'Sound system', 'icon': 'receiver'},
                          {'id': 'console', 'name': 'Game console', 'icon': 'game'}],
              'buttons': [{'ctx': '2', 'ctype': 1, 'atype': 1, 'bidx': i,
                           'label': name, 'icon': icon}
                          for i, (name, icon) in enumerate(commands)]}
    (data / 'remote_rf_config.json').write_text(json.dumps(config, indent=2) + '\n')
    with (out / 'render.log').open('w') as log:
        subprocess.run([str(args.renderer.resolve()), 'demo', '--root', str(data.parent),
                        '--theme', 'dark', '--active', '2', '--time', '12:00',
                        '-o', str(frames)], check=True, stdout=log, stderr=log)
    mp4, gif = out / 'original-interface-demo.mp4', out / 'original-interface-demo.gif'
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-framerate', '30',
                    '-i', str(frames / 'frame-%04d.png'), '-c:v', 'libx264', '-pix_fmt',
                    'yuv420p', '-movflags', '+faststart', '-y', str(mp4)], check=True)
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-i', str(mp4),
                    '-vf', 'fps=15,split[a][b];[a]palettegen[p];[b][p]paletteuse',
                    '-y', str(gif)], check=True)
    print(mp4)
    print(gif)


if __name__ == '__main__':
    main()
