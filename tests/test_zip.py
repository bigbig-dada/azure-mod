#!/usr/bin/env python3
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


INI = b"[TextureOverrideBody]\nhash=11111111\n[ResourceMesh]\nfilename=mesh/body.buf\n"
BODY = b"preview-body"


def run(exe, library, archive=None, *extra):
    command = [exe, library, "install-zip"]
    if archive is not None:
        command.append(archive)
    return subprocess.run([*command, *extra], stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def write_zip(path, entries, compression=zipfile.ZIP_STORED):
    with zipfile.ZipFile(path, "w", compression=compression) as package:
        for name, data in entries:
            package.writestr(name, data)


def main():
    exe = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        library = root / "Mods"
        library.mkdir()
        stored = root / "stored.zip"
        write_zip(stored, [("Nova Pack/mod.ini", INI), ("Nova Pack/mesh/body.buf", BODY)])
        result = run(exe, library, stored)
        assert result.returncode == 0, result.stderr
        assert (library / "DISABLED_Nova Pack/mesh/body.buf").read_bytes() == BODY

        deflated = root / "Ember.zip"
        write_zip(deflated, [("mod.ini", INI), ("mesh/body.buf", BODY)], zipfile.ZIP_DEFLATED)
        original = deflated.read_bytes()
        result = run(exe, library, deflated)
        assert result.returncode == 0, result.stderr
        assert b"Installed disabled: DISABLED_Ember" in result.stdout
        assert deflated.read_bytes() == original
        assert not (library / ".apmod-install").exists()

        metadata = root / "metadata.zip"
        write_zip(metadata, [("__MACOSX/junk", b"x"), ("Metadata Mod/mod.ini", INI),
                             ("Metadata Mod/mesh/body.buf", BODY)])
        assert run(exe, library, metadata).returncode == 0
        assert (library / "DISABLED_Metadata Mod/mod.ini").is_file()

        # Cover dynamic Huffman blocks (>4 KiB text), DEFLATE stored blocks (incompressible data),
        # and Windows-style backslash paths.
        large_ini = INI + b"".join(
            f"; comment line {i:03d} abcdefghijklmnopqrstuvwxyz {i * 37}\n".encode() for i in range(200)
        )
        state = 0x12345678
        incompressible = bytearray()
        for _ in range(4096):
            state = (1103515245 * state + 12345) & 0x7fffffff
            incompressible.append((state >> 16) & 0xff)
        complex_zip = root / "complex.zip"
        write_zip(
            complex_zip,
            [(r"ComplexMod\mod.ini", large_ini), (r"ComplexMod\mesh\body.buf", bytes(incompressible))],
            zipfile.ZIP_DEFLATED,
        )
        result = run(exe, library, complex_zip)
        assert result.returncode == 0, result.stderr
        assert (library / "DISABLED_ComplexMod/mod.ini").read_bytes() == large_ini
        assert (library / "DISABLED_ComplexMod/mesh/body.buf").read_bytes() == bytes(incompressible)

        bad = root / "bad.zip"
        write_zip(bad, [("../escape.ini", INI), ("mesh/body.buf", BODY)])
        assert run(exe, library, bad).returncode == 1
        assert not (root / "escape.ini").exists()
        write_zip(bad, [("..\\escape.ini", INI), ("mesh/body.buf", BODY)])
        assert run(exe, library, bad).returncode == 1
        write_zip(bad, [("/absolute.ini", INI), ("mesh/body.buf", BODY)])
        assert run(exe, library, bad).returncode == 1
        write_zip(bad, [("C:/drive.ini", INI), ("mesh/body.buf", BODY)])
        assert run(exe, library, bad).returncode == 1

        with zipfile.ZipFile(bad, "w") as package:
            link = zipfile.ZipInfo("link")
            link.create_system = 3
            link.external_attr = 0o120777 << 16
            package.writestr(link, "target")
        assert run(exe, library, bad).returncode == 1

        write_zip(bad, [("mod.ini", INI), ("mesh/body.buf", BODY)], zipfile.ZIP_DEFLATED)
        damaged = bytearray(bad.read_bytes())
        name_length = int.from_bytes(damaged[26:28], "little")
        extra_length = int.from_bytes(damaged[28:30], "little")
        damaged[30 + name_length + extra_length] ^= 0xff
        bad.write_bytes(damaged)
        assert run(exe, library, bad).returncode == 1
        assert not (library / ".apmod-install").exists()

        write_zip(bad, [("mod.ini", b"[ResourceMesh]\nfilename=missing.buf\n")])
        assert run(exe, library, bad).returncode == 1
        assert run(exe, library, bad, "--unknown").returncode == 2
        assert run(exe, library).returncode == 2
    print("ZIP import tests passed")


if __name__ == "__main__":
    main()
