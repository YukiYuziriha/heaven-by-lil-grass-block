"""Compile an NSIS installer from the exact binaries in a HEAVEN Windows ZIP."""

import argparse
import hashlib
import json
import ntpath
from pathlib import Path, PureWindowsPath
import re
import shutil
import subprocess
import tempfile
import zipfile


SETUP_SCRIPT = Path(__file__).with_name('HEAVEN-Setup.nsi').resolve()
is_reserved = getattr(ntpath, 'isreserved', lambda name: PureWindowsPath(name).is_reserved())
PRODUCT = 'HEAVEN by lil grass block'
BINARIES = {
    f'Windows-x64/CLAP/{PRODUCT}.clap',
    f'Windows-x64/VST3/{PRODUCT}.vst3/Contents/x86_64-win/{PRODUCT}.vst3',
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--windows-zip', type=Path, required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--output-directory', type=Path, required=True)
    parser.add_argument('--makensis', help='Path to NSIS 3.11+ makensis.exe (default: search PATH)')
    args = parser.parse_args()
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+', args.version):
        parser.error('Expected major.minor.patch version')
    compiler = shutil.which(args.makensis or 'makensis')
    if compiler is None:
        parser.error('Install NSIS 3.11+ or pass --makensis with the path to its compiler')

    output = args.output_directory.resolve() / f'HEAVEN-{args.version}-Windows-x64-Setup.exe'
    checksum_path = output.with_suffix('.exe.sha256')
    if output.exists() or checksum_path.exists():
        raise RuntimeError(f'Refusing to overwrite {output} or its checksum')
    output.parent.mkdir(parents=True, exist_ok=True)

    prefix = f'HEAVEN-{args.version}/'
    with tempfile.TemporaryDirectory(prefix='heaven-setup-', dir=output.parent) as temp, \
         zipfile.ZipFile(args.windows_zip) as archive:
        temporary = Path(temp)
        seen = set()
        for entry in archive.infolist():
            if entry.is_dir() or not entry.filename.startswith(prefix + 'Windows-x64/'):
                continue
            name = entry.filename.removeprefix(prefix)
            if (name.casefold() in seen or '\\' in name
                    or any(part in ('', '.', '..') or part.endswith((' ', '.'))
                           or is_reserved(part) or re.search(r'[<>:"|?*\x00-\x1f]', part)
                           for part in name.split('/'))):
                raise RuntimeError(f'Unsafe or duplicate Windows payload member: {name}')
            seen.add(name.casefold())
            target = temporary / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(entry) as src, target.open('xb') as dest:
                shutil.copyfileobj(src, dest)
        payload = temporary / 'Windows-x64'
        provenance = json.loads((payload / 'BUILD-PROVENANCE.json').read_text(encoding='utf-8'))
        hashes = provenance['packaged_binaries_sha256']
        extra_binaries = {p.relative_to(temporary).as_posix() for p in payload.rglob('*')
                          if p.is_file() and p.suffix.lower() in ('.clap', '.vst3', '.dll', '.exe')}
        if (provenance['version'] != args.version or provenance['build_exit_code'] != 0
                or set(hashes) != BINARIES or extra_binaries != BINARIES):
            raise RuntimeError('Installer payload does not match expected version, build or binary inventory')
        for name, expected in hashes.items():
            if hashlib.sha256((temporary / name).read_bytes()).hexdigest() != expected:
                raise RuntimeError(f'Installer binary hash differs from build provenance: {name}')

        staging_output = temporary / output.name
        subprocess.run([str(Path(compiler).resolve()), '-WX', '-V2', f'-DVERSION={args.version}',
                        f'-DPAYLOAD={payload}', f'-DSETUP_OUTPUT={staging_output}', str(SETUP_SCRIPT)], check=True)
        with staging_output.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        staging_output.rename(output)
    checksum_path.write_text(f'{digest}  {output.name}\n', encoding='ascii', newline='\n')
    print(f'{digest}  {output}', flush=True)


if __name__ == '__main__':
    main()
