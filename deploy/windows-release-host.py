import argparse
import contextlib
import datetime
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import uuid

ROOT = Path('/srv/atmosvpn-releases')
PUBLIC = 'https://atmoscompute.com/vpn/windows'


def version_parts(version):
    if not isinstance(version, str) or not re.fullmatch(r'(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){3}', version):
        raise ValueError('Invalid release version')
    parts = tuple(map(int, version.split('.')))
    if max(parts) > 65535:
        raise ValueError('Release version component exceeds 65535')
    return parts


def read_manifest(path):
    if path.is_symlink() or path.stat().st_size > 65536:
        raise ValueError('Manifest exceeds 64 KiB')
    value = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(value, dict):
        raise ValueError('Manifest must be an object')
    version_parts(value.get('version'))
    name = f"AtmosVPN_{value['version']}_windows_x64.exe"
    installer = value.get('installer', {})
    if not isinstance(installer, dict):
        raise ValueError('Installer metadata must be an object')
    if (value.get('schema') != 1 or value.get('product') != 'AtmosVPN'
            or value.get('platform') != 'windows-x64' or value.get('channel') != 'stable'
            or not re.fullmatch('[a-f0-9]{40}', value.get('commit', ''))
            or installer.get('url') != f"{PUBLIC}/releases/{value['version']}/{name}"
            or not re.fullmatch('[a-f0-9]{64}', installer.get('sha256', ''))
            or type(installer.get('size')) is not int or not 1 <= installer['size'] <= 2 * 1024**3):
        raise ValueError('Invalid release manifest')
    datetime.date.fromisoformat(value['releaseDate'])
    return value, name


def verify_file(path, manifest):
    if path.is_symlink() or path.stat().st_size != manifest['installer']['size']:
        raise ValueError('Installer size differs from the manifest')
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    if digest.hexdigest() != manifest['installer']['sha256']:
        raise ValueError('Installer SHA-256 differs from the manifest')


class ReleaseHost:
    def __init__(self, root):
        self.root = Path(root)

    @contextlib.contextmanager
    def locked(self):
        with (self.root / '.publish.lock').open('a') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            yield

    def incoming(self, session):
        if not re.fullmatch('[a-f0-9]{32}', session):
            raise ValueError('Invalid upload session')
        path = self.root / '.incoming' / session
        if path.is_symlink():
            raise ValueError('Upload sessions cannot be symlinks')
        return path

    def prepare(self):
        session = uuid.uuid4().hex
        path = self.incoming(session)
        path.mkdir(mode=0o700)
        return {'session': session, 'directory': str(path)}

    def discard(self, session):
        path = self.incoming(session)
        if path.exists():
            shutil.rmtree(path)
        return {'removed': True}

    def stage(self, session):
        incoming = self.incoming(session)
        manifest, name = read_manifest(incoming / 'stable.json')
        verify_file(incoming / name, manifest)
        with self.locked():
            destination = self.root / 'releases' / manifest['version']
            if destination.exists():
                previous, _ = read_manifest(destination / 'manifest.json')
                if previous != manifest:
                    raise ValueError('This version already exists with different contents')
                verify_file(destination / name, manifest)
            else:
                if set(p.name for p in incoming.iterdir()) != {'stable.json', name}:
                    raise ValueError('Unexpected files in the release upload')
                (incoming / 'stable.json').rename(incoming / 'manifest.json')
                for path in incoming.iterdir():
                    path.chmod(0o644)
                incoming.chmod(0o755)
                incoming.rename(destination)
        return {'version': manifest['version'], 'sha256': manifest['installer']['sha256']}

    def publish(self, version, expected_hash):
        version_parts(version)
        with self.locked():
            source = self.root / 'releases' / version / 'manifest.json'
            manifest, name = read_manifest(source)
            if manifest['version'] != version or manifest['installer']['sha256'] != expected_hash:
                raise ValueError('Prepared release does not match the requested publication')
            verify_file(source.parent / name, manifest)
            current_path = self.root / 'stable.json'
            if current_path.exists():
                current, _ = read_manifest(current_path)
                if version_parts(current['version']) > version_parts(version):
                    raise ValueError('Refusing to replace a newer public release')
                if current['version'] == version:
                    if current != manifest:
                        raise ValueError('This version is already published with different contents')
                    return {'published': True, 'version': version}
            descriptor, temporary = tempfile.mkstemp(prefix='.stable-', dir=self.root)
            try:
                with os.fdopen(descriptor, 'wb') as stream:
                    stream.write(source.read_bytes())
                    stream.flush()
                    os.fsync(stream.fileno())
                    os.fchmod(stream.fileno(), 0o644)
                os.replace(temporary, current_path)
            finally:
                if os.path.exists(temporary):
                    os.unlink(temporary)
        return {'published': True, 'version': version}

    def probe(self, session, remove=False):
        self.incoming(session)
        path = self.root / '_setup' / f'{session}.txt'
        if remove:
            path.unlink(missing_ok=True)
        else:
            with path.open('x', encoding='ascii') as stream:
                stream.write(session)
            path.chmod(0o644)
        return {'ok': True}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=['prepare', 'discard', 'stage', 'publish', 'probe', 'remove-probe'])
    parser.add_argument('values', nargs='*')
    args = parser.parse_args()
    host = ReleaseHost(ROOT)
    actions = {
        'prepare': host.prepare, 'discard': host.discard, 'stage': host.stage, 'publish': host.publish,
        'probe': host.probe, 'remove-probe': lambda session: host.probe(session, remove=True)
    }
    try:
        print(json.dumps(actions[args.action](*args.values)))
    except (ValueError, KeyError, TypeError, OSError) as error:
        print(str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
