"""Build the local selector-pose archive from the player's Arcade Future Tone files."""

import argparse
import gzip
from pathlib import Path
import re
import struct


SET_NAME = 'ALL_SELECTOR_POSE'
SET_ID = 588
MOTION_NAME = f'mot_{SET_NAME}'
RECORD = struct.Struct('<4I')
EMPTY_RECORD = bytes(RECORD.size)


def cstring(data, offset):
    return data[offset:data.index(0, offset)].decode('ascii')


def unpack(path, expected):
    data = path.read_bytes()
    if data[:4] != b'FArC' or cstring(data, 12) != expected:
        raise ValueError(f'Unexpected FARC format or entry in {path}')
    entry_metadata = 13 + len(expected)
    header_end = 8 + struct.unpack_from('>I', data, 4)[0]
    offset, stored, size = struct.unpack_from('>3I', data, entry_metadata)
    if header_end != entry_metadata + 12 or offset < header_end or offset + stored > len(data):
        raise ValueError(f'Invalid single-entry FARC directory in {path}')
    payload = gzip.decompress(data[offset:offset + stored])
    if len(payload) != size:
        raise ValueError(f'Incorrect unpacked length in {path}')
    return payload


def load_index(rob):
    data = unpack(rob / 'mot_db.farc', 'mot_db.bin')
    version, sets, set_ids, set_count, bones, bone_count = struct.unpack_from('<6I', data)
    if version != 1:
        raise ValueError(f'Unsupported motion database version in {rob}')
    for index, set_id in enumerate(struct.unpack_from(f'<{set_count}I', data, set_ids)):
        if set_id == SET_ID:
            name, names, count, ids = RECORD.unpack_from(data, sets + index * RECORD.size)
            if cstring(data, name) == SET_NAME:
                break
    else:
        raise ValueError(f'Missing {SET_NAME} in {rob}')

    def names_at(offset, count):
        return [cstring(data, pointer) for pointer in struct.unpack_from(f'<{count}I', data, offset)]

    motions = list(zip(struct.unpack_from(f'<{count}I', data, ids), names_at(names, count)))
    if len({motion_id for motion_id, _ in motions}) != count:
        raise ValueError(f'Duplicate selector motion IDs in {rob}')
    return motions, names_at(bones, bone_count)


def align_motions(payload, arcade, steam):
    old_header_size = (len(arcade) + 1) * RECORD.size
    new_header_size = (len(steam) + 1) * RECORD.size
    delta = new_header_size - old_header_size
    if payload[old_header_size - RECORD.size:old_header_size] != EMPTY_RECORD:
        raise ValueError('Arcade motion count does not match its database')
    by_id = {}
    for index, (motion_id, _) in enumerate(arcade):
        record = RECORD.unpack_from(payload, index * RECORD.size)
        if any(offset < old_header_size or offset >= len(payload) for offset in record):
            raise ValueError(f'Invalid motion offsets at arcade ID {motion_id}')
        by_id[motion_id] = RECORD.pack(*(offset + delta for offset in record))

    body = payload[old_header_size:]
    # Retain the retail indices for absent clothes using a one-frame, trackless record.
    # Only IDs with a source record are included in the playable outfit index.
    padding = bytes(-(new_header_size + len(body)) % 4)
    empty_offset = new_header_size + len(body) + len(padding)
    missing = RECORD.pack(empty_offset, empty_offset + 4, empty_offset + 4, empty_offset + 8)
    table = b''.join(by_id.get(motion_id, missing) for motion_id, _ in steam)
    return table + EMPTY_RECORD + body + padding + struct.pack('<6H', 0, 1, 0, 0, 0, 0)


def pack(name, payload):
    packed = gzip.compress(payload, mtime=0)
    encoded_name = name.encode('ascii') + b'\0'
    header_size = 4 + len(encoded_name) + 12
    return (b'FArC' + struct.pack('>2I', header_size, 1) + encoded_name +
            struct.pack('>3I', header_size + 8, len(packed), len(payload)) + packed)


def prepare(arcade_rob, steam_rob, output):
    arcade, arcade_bones = load_index(arcade_rob)
    steam, steam_bones = load_index(steam_rob)
    if not arcade_bones or arcade_bones != steam_bones:
        raise ValueError('Arcade and Steam motion bone tables differ')
    steam_names = dict(steam)
    if any(steam_names.get(motion_id) != name for motion_id, name in arcade):
        raise ValueError('Arcade selector IDs do not all identify the same motions in Steam')

    name = MOTION_NAME + '.bin'
    archive = MOTION_NAME + '.farc'
    payload = unpack(arcade_rob / archive, name)
    aligned = align_motions(payload, arcade, steam)
    # The order lets the plugin verify the running database before using the archive.
    order = ','.join(str(motion_id) for motion_id, _ in steam)
    outfit_names = {name: motion_id for motion_id, name in arcade
                    if re.fullmatch(r'[A-Z]{3}ITM[0-9]{3}', name)}
    outfits = '\n'.join(f'{name}={motion_id}' for name, motion_id in sorted(outfit_names.items()))
    frames_by_id = {}
    for index, (motion_id, _) in enumerate(arcade):
        info_offset = RECORD.unpack_from(payload, index * RECORD.size)[0]
        frame_count = struct.unpack_from('<H', payload, info_offset + 2)[0]
        if frame_count == 0:
            raise ValueError(f'Arcade motion {motion_id} contains no frames')
        frames_by_id[motion_id] = frame_count - 1
    frames = '\n'.join(f'{name}={frames_by_id[motion_id]}' for name, motion_id in sorted(outfit_names.items()))

    output.mkdir(parents=True, exist_ok=True)
    (output / archive).write_bytes(pack(name, aligned))
    (output / 'index.ini').write_text(
        f'[Selector]\nOrder={order}\n\n[Outfits]\n{outfits}\n\n[Frames]\n{frames}\n', encoding='ascii')
    print(f'{len(arcade)} arcade motions, {len(steam)} Steam slots, {len(outfit_names)} direct outfit matches')
    print(f'Pose files: {output}')


def choose_sources(mod_dir):
    try:
        import tkinter
        from tkinter import filedialog
    except ImportError as exc:
        raise ValueError('Folder selection requires Python with Tkinter. See BUILD.md for the command line.') from exc

    window = tkinter.Tk()
    window.withdraw()
    try:
        arcade = filedialog.askdirectory(
            parent=window, title='Arcade Future Tone: select the game folder or its rom/rob folder')
        if not arcade:
            return None
        arcade_rob = Path(arcade)
        if (arcade_rob / 'rom' / 'rob').is_dir():
            arcade_rob = arcade_rob / 'rom' / 'rob'

        steam_rob = mod_dir.parent.parent / 'rom' / 'rob'
        if not (steam_rob / 'mot_db.farc').is_file():
            selected = filedialog.askdirectory(
                parent=window, title='Steam Mega Mix+: select the folder containing Steam mot_db.farc')
            if not selected:
                return None
            steam_rob = Path(selected)
        return arcade_rob, steam_rob
    finally:
        window.destroy()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', action='store_true', help='choose local game files and install beside the mod')
    parser.add_argument('arcade_rob', type=Path, nargs='?')
    parser.add_argument('steam_rob', type=Path, nargs='?')
    parser.add_argument('output', type=Path, nargs='?')
    args = parser.parse_args()
    paths = (args.arcade_rob, args.steam_rob, args.output)

    try:
        if args.install:
            if any(paths):
                parser.error('--install opens a folder picker and takes no positional paths')
            mod_dir = Path(__file__).resolve().parent.parent
            if not (mod_dir / 'MikuStage.dll').is_file():
                raise ValueError('Extract the mod folder before running Install-Arcade-Poses.cmd.')
            sources = choose_sources(mod_dir)
            if sources is None:
                print('Pose installation cancelled.')
                return
            prepare(*sources, mod_dir / 'selector-poses')
        else:
            if not all(paths):
                parser.error('provide both rom/rob directories and an output directory, or use --install')
            prepare(*paths)
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, f'Could not install arcade poses: {exc}\n')


if __name__ == '__main__':
    main()
