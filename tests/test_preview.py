import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path


def check_library_paths(exe, root):
    data = root / '应用 数据'
    cache = root / '本地 缓存'
    env = dict(os.environ, APPDATA=str(data), LOCALAPPDATA=str(cache))
    if os.name != 'nt':
        env['WSLENV'] = 'APPDATA/p:LOCALAPPDATA/p'

    def run(folder, *args):
        return subprocess.check_output([exe, folder, *args], cwd=root, env=env)

    run('Mods', 'scan')
    if b'cache=hit:2/miss:0' not in run(r'Mods\.', 'scan') or len(list(cache.rglob('*.cache'))) != 1:
        raise RuntimeError('equivalent library paths must reuse the same cache')
    run('Mods', 'preset', 'save', '外观 A')
    if not list(data.rglob('*.presets')):
        raise RuntimeError('preset written outside the requested data directory')
    run(r'Mods\.', 'preset', 'backup', 'original.apbak')
    restore = root / '导入 预设'
    env['APPDATA'] = str(restore)
    run('Mods', 'preset', 'restore', 'original.apbak', '--dry-run')
    if restore.exists():
        raise RuntimeError('dry run created a data directory')
    run('Mods', 'preset', 'restore', 'original.apbak')
    run('Mods', 'preset', 'backup', 'restored.apbak')
    if (root / 'original.apbak').read_bytes() != (root / 'restored.apbak').read_bytes():
        raise RuntimeError('restored presets differ from the original')


def main():
    exe = Path(sys.argv[1]).resolve()
    generator = Path(__file__).resolve().parents[1] / 'tools' / 'make_character_demo.py'
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        subprocess.run([sys.executable, generator, 'Downloads'], cwd=root, check=True)
        (root / 'Mods').mkdir()
        for folder in ('Nova', 'DISABLED_Ember'):
            subprocess.run([exe, 'Mods', 'install', Path('Downloads') / folder], cwd=root, check=True)
        subprocess.run([exe, 'Mods', 'enable', 'Nova', '--check'], cwd=root, check=True)
        subprocess.run([exe, 'Mods', 'uninstall', 'Ember'], cwd=root, check=True)
        subprocess.run([exe, 'Mods', 'restore', 'Ember'], cwd=root, check=True)
        check_library_paths(exe, root)
        for source in (root / 'Downloads').glob('*/*'):
            installed = root / 'Mods' / source.relative_to(root / 'Downloads')
            if installed.read_bytes() != source.read_bytes():
                raise RuntimeError('installed asset differs from source: ' + source.name)
        match = subprocess.run([exe, 'Mods', 'bench', 'Nova', 'Ember', '--iterations', '6',
                                '--draw', 'a9d00001', '0', '11796', '--draw', 'a9d00001', '0', '11202',
                                '--draw', 'a9d00001', '0', '3'], cwd=root, check=True, stdout=subprocess.PIPE)
        if b'selected_a=2 selected_b=2 unmatched=2' not in match.stdout:
            raise RuntimeError('draw rules did not select the expected meshes')
        preview = [exe, 'Mods', 'preview', 'Nova', 'Ember', '--warp', '--capture']
        for mode in (['--capture', 'limited'], ['--bench-skin'], []):
            limited = subprocess.run([*preview[:-1], *mode, '--gpu-budget-mib', '1'], cwd=root,
                                     stderr=subprocess.PIPE, timeout=15)
            if limited.returncode != 1 or b'GPU budget exceeded (combined peak)' not in limited.stderr:
                raise RuntimeError(f'GPU budget did not prevent preview: {mode}')
        if (root / 'limited').exists():
            raise RuntimeError('over-budget preview created a capture directory')
        captured = subprocess.run([*preview, 'frames', '--gpu-budget-mib', '16'], cwd=root, check=True, stdout=subprocess.PIPE)
        usage = re.search(rb'resident=(\d+) staging=(\d+) peak=(\d+) uma=([01]) local_available=(\d+)', captured.stdout)
        if not usage:
            raise RuntimeError('missing GPU budget report')
        resident, staging, peak, uma, local = map(int, usage.groups())
        if not resident or not staging or peak != resident + staging or not 2**20 < peak <= 16 * 2**20:
            raise RuntimeError('invalid character allocation sizes')
        if (uma and peak > local) or (not uma and b'nonlocal_available=' not in captured.stdout):
            raise RuntimeError('missing or inconsistent memory segment budget')
        frames = root / 'frames'
        a, b, restored = [(frames / name).read_bytes() for name in ('01-A.bmp', '02-B.bmp', '03-A.bmp')]
        if a == b or a != restored:
            raise RuntimeError('expected two distinct characters and an exact return to A')
        for frame in (a, b):
            if frame[:2] != b'BM' or len(frame) != 54 + 640 * 640 * 4 or frame[54:] == frame[54:58] * (640 * 640):
                raise RuntimeError('invalid or empty preview bitmap')
        posed = subprocess.run([*preview, 'posed', '--pose', '-1'], cwd=root, check=True, stdout=subprocess.PIPE)
        if b'dispatches=2 reused=1' not in posed.stdout:
            raise RuntimeError('A should reuse its skinned vertices after B')
        for name, original in [('01-A.bmp', a), ('02-B.bmp', b), ('03-A.bmp', a)]:
            if (root / 'posed' / name).read_bytes() == original:
                raise RuntimeError('pose did not deform ' + name)
        reverse = ['--draw', 'a9d00001', '0', '11202', '--draw', 'a9d00001', '0', '11796']
        matched = subprocess.run([*preview, 'reverse', '--pose', '-1', *reverse], cwd=root,
                                 check=True, stdout=subprocess.PIPE)
        if b'hits=1 misses=2' not in matched.stdout:
            raise RuntimeError('expected a cached draw on return')
        for f, original in [('01-A.bmp', '02-B.bmp'), ('02-B.bmp', '01-A.bmp'), ('03-A.bmp', '02-B.bmp')]:
            if (root / 'reverse' / f).read_bytes() != (root / 'posed' / original).read_bytes():
                raise RuntimeError('matched skin and texture did not follow the draw key')
        if subprocess.run([*preview, 'unknown', *reverse[:-1], '3'], cwd=root).returncode != 1 or (root / 'unknown').exists():
            raise RuntimeError('unmatched draw was rendered')
        bench = subprocess.run([*preview[:-1], '--bench-skin', '--gpu-budget-mib', '16384'],
                               cwd=root, check=True, stdout=subprocess.PIPE)
        if b'dispatches=60' not in bench.stdout or b'gpu_ms=' not in bench.stdout:
            raise RuntimeError('missing GPU skin timing')
        for extra in (['--pose', 'nan'], ['--pose', '1.1'], ['--pose', '0', '--pose', '1'], ['--bench-skin'],
                      ['--gpu-budget-mib'], ['--gpu-budget-mib', '0'], ['--gpu-budget-mib', '-1'],
                      ['--gpu-budget-mib', '1.5'], ['--gpu-budget-mib', '16385'], ['--gpu-budget-mib', '4294967297'],
                      ['--gpu-budget-mib', '2'] * 2,
                      reverse[:4], reverse + reverse[:4], ['--draw', 'xyz', '0', '3']):
            if subprocess.run([*preview, 'invalid', *extra], cwd=root).returncode != 2:
                raise RuntimeError('accepted invalid preview options')
        if not (root / 'Mods' / 'DISABLED_Ember').is_dir():
            raise RuntimeError('preview changed the disabled mod')
        if subprocess.run(preview, cwd=root).returncode != 2:
            raise RuntimeError('missing capture path was accepted')
        if subprocess.run([*preview, 'frames'], cwd=root).returncode != 1:
            raise RuntimeError('existing capture directory was accepted')


if __name__ == '__main__':
    main()
