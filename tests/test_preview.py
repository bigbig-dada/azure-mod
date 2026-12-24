import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    exe = Path(sys.argv[1]).resolve()
    generator = Path(__file__).resolve().parents[1] / 'tools' / 'make_character_demo.py'
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        subprocess.run([sys.executable, generator, 'Mods'], cwd=root, check=True)
        match = subprocess.run([exe, 'Mods', 'bench', 'Nova', 'Ember', '--iterations', '6',
                                '--draw', 'a9d00001', '0', '11796', '--draw', 'a9d00001', '0', '11202',
                                '--draw', 'a9d00001', '0', '3'], cwd=root, check=True, stdout=subprocess.PIPE)
        if b'selected_a=2 selected_b=2 unmatched=2' not in match.stdout:
            raise RuntimeError('draw rules did not select the expected meshes')
        preview = [exe, 'Mods', 'preview', 'Nova', 'Ember', '--warp', '--capture']
        subprocess.run([*preview, 'frames'], cwd=root, check=True)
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
        bench = subprocess.run([*preview[:-1], '--bench-skin'], cwd=root, check=True, stdout=subprocess.PIPE)
        if b'dispatches=60' not in bench.stdout or b'gpu_ms=' not in bench.stdout:
            raise RuntimeError('missing GPU skin timing')
        for extra in (['--pose', 'nan'], ['--pose', '1.1'], ['--pose', '0', '--pose', '1'], ['--bench-skin'],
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
