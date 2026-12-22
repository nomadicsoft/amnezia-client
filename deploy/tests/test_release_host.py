import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch


def load_module(name, filename):
    spec = importlib.util.spec_from_file_location(name, Path(__file__).parents[1] / filename)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


host_module = load_module('release_host', 'windows-release-host.py')
setup_module = load_module('release_setup', 'setup-release-server.py')


class ReleaseHostTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for name in ('.incoming', 'releases', '_setup'):
            (self.root / name).mkdir()
        self.host = host_module.ReleaseHost(self.root)

    def upload(self, version='5.1.1.12', content=b'installer bytes'):
        session = self.host.prepare()
        directory = Path(session['directory'])
        name = f'AtmosVPN_{version}_windows_x64.exe'
        manifest = {
            'schema': 1, 'product': 'AtmosVPN', 'platform': 'windows-x64', 'channel': 'stable',
            'version': version, 'commit': 'a' * 40, 'releaseDate': '2026-12-22',
            'installer': {'url': f'{host_module.PUBLIC}/releases/{version}/{name}',
                          'size': len(content), 'sha256': hashlib.sha256(content).hexdigest()}
        }
        (directory / name).write_bytes(content)
        (directory / 'stable.json').write_text(json.dumps(manifest))
        return session['session'], manifest, directory

    def test_stage_does_not_publish_manifest(self):
        session, manifest, _ = self.upload()
        self.host.stage(session)
        self.assertFalse((self.root / 'stable.json').exists())
        self.assertTrue((self.root / 'releases/5.1.1.12/manifest.json').exists())
        self.host.publish(manifest['version'], manifest['installer']['sha256'])
        self.assertEqual(json.loads((self.root / 'stable.json').read_text()), manifest)
        self.host.discard(session)

    def test_repeat_upload_and_publication_are_idempotent(self):
        for _ in range(2):
            session, manifest, _ = self.upload()
            self.host.stage(session)
            self.host.publish(manifest['version'], manifest['installer']['sha256'])
            self.host.discard(session)
        self.assertEqual(list((self.root / '.incoming').iterdir()), [])

    def test_version_cannot_be_overwritten(self):
        session, _, _ = self.upload()
        self.host.stage(session)
        other, _, _ = self.upload(content=b'different installer')
        with self.assertRaises(ValueError):
            self.host.stage(other)

    def test_downgrade_and_changed_hash_are_rejected(self):
        newer, newer_manifest, _ = self.upload('5.1.1.13')
        older, older_manifest, _ = self.upload()
        self.host.stage(newer)
        self.host.stage(older)
        self.host.publish('5.1.1.13', newer_manifest['installer']['sha256'])
        for version, digest in [('5.1.1.12', older_manifest['installer']['sha256']), ('5.1.1.13', '0' * 64)]:
            with self.assertRaises(ValueError):
                self.host.publish(version, digest)
        self.assertEqual(json.loads((self.root / 'stable.json').read_text())['version'], '5.1.1.13')

    def test_failed_replace_keeps_previous_manifest(self):
        session, manifest, _ = self.upload()
        self.host.stage(session)
        self.host.publish(manifest['version'], manifest['installer']['sha256'])
        original = (self.root / 'stable.json').read_bytes()
        session, manifest, _ = self.upload('5.1.1.13')
        self.host.stage(session)
        with patch.object(host_module.os, 'replace', side_effect=OSError('disk error')):
            with self.assertRaises(OSError):
                self.host.publish(manifest['version'], manifest['installer']['sha256'])
        self.assertEqual((self.root / 'stable.json').read_bytes(), original)
        self.assertEqual(list(self.root.glob('.stable-*')), [])

    def test_corrupt_upload_is_not_staged(self):
        session, manifest, directory = self.upload()
        (directory / 'AtmosVPN_5.1.1.12_windows_x64.exe').write_bytes(b'wrong')
        with self.assertRaises(ValueError):
            self.host.stage(session)
        self.assertEqual(list((self.root / 'releases').iterdir()), [])

    def test_sessions_cannot_escape_incoming_directory(self):
        for session in ('../stable.json', '', '/tmp', 'z' * 32):
            with self.assertRaises(ValueError):
                self.host.discard(session)

    def test_probe_is_unique_and_cleaned(self):
        session = 'b' * 32
        self.host.probe(session)
        self.assertEqual((self.root / '_setup' / (session + '.txt')).read_text(), session)
        with self.assertRaises(FileExistsError):
            self.host.probe(session)
        self.host.probe(session, remove=True)
        self.assertEqual(list((self.root / '_setup').iterdir()), [])

    def test_manifest_validation(self):
        for field, value in [('product', 'Other'), ('platform', 'linux'), ('version', '5.1.1.65536'),
                             ('commit', 'short'), ('installer', None), ('installer', [])]:
            with self.subTest(field=field):
                session, manifest, directory = self.upload()
                manifest[field] = value
                (directory / 'stable.json').write_text(json.dumps(manifest))
                with self.assertRaises(ValueError):
                    self.host.stage(session)
        for version in ('5.1', '05.1.1.12', '5.1.1.12-beta'):
            with self.assertRaises(ValueError):
                host_module.version_parts(version)


class NginxSetupTest(unittest.TestCase):
    site = '''server { listen 80; server_name atmoscompute.com; return 301 https://$host$request_uri; }
server {
    listen [::]:443 ssl;
    server_name atmoscompute.com www.atmoscompute.com;
    location / { try_files $uri $uri/ /index.php?$query_string; }
    location ~ "^/api/[0-9]{2}$" { return 404; }
}
server { listen 443 ssl; server_name cloudcompute.ru; location / { return 200; } }
'''

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        directory = Path(self.temporary.name)
        self.site_path = directory / 'sites-enabled' / 'atmoscompute'
        self.site_path.parent.mkdir()
        self.site_path.write_text(self.site)
        self.helper_source = directory / 'helper.py'
        self.helper_source.write_text('import sys\n')
        for name, value in {'ROOT': directory / 'downloads', 'HELPER': directory / 'lib/helper.py',
                            'SNIPPET': directory / 'snippets/downloads.conf',
                            'BACKUPS': directory / 'backups'}.items():
            patcher = patch.object(setup_module, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        for patcher in (
            patch.object(setup_module, 'INCLUDE', f'include {setup_module.SNIPPET};'),
            patch.object(setup_module.os, 'geteuid', return_value=0),
            patch.object(setup_module.os, 'chown'),
            patch.object(setup_module.pwd, 'getpwnam',
                         return_value=SimpleNamespace(pw_name='publisher', pw_uid=os.getuid(), pw_gid=os.getgid()))
        ):
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_only_the_en_https_server_changes(self):
        changed = setup_module.add_include(self.site)
        self.assertEqual(changed.count(setup_module.INCLUDE), 1)
        self.assertEqual(changed.split('server { listen 443 ssl; server_name cloudcompute.ru;')[1],
                         self.site.split('server { listen 443 ssl; server_name cloudcompute.ru;')[1])
        self.assertEqual(setup_module.add_include(changed), changed)

    def test_existing_route_or_ambiguous_site_is_rejected(self):
        for source in (self.site.replace('location / { try_files', 'location /vpn/windows/ { try_files'),
                       self.site + 'server { listen 443 ssl; server_name atmoscompute.com; }',
                       'server { listen 80; server_name atmoscompute.com; }'):
            with self.assertRaises(ValueError):
                setup_module.add_include(source)

    def test_snippet_has_no_site_root_change_or_public_upload_path(self):
        snippet = setup_module.nginx_snippet()
        self.assertIn('Cache-Control "no-store"', snippet)
        self.assertNotIn('.incoming', snippet)
        self.assertNotIn('root ', snippet)
        self.assertIn('location ^~ /vpn/windows/ {\n    return 404;', snippet)

    def test_setup_is_repeatable_and_keeps_backups_outside_nginx_includes(self):
        with patch.object(setup_module.subprocess, 'run') as command:
            for _ in range(2):
                result = setup_module.install(self.helper_source, self.site_path)
                self.assertTrue(result['configured'])
        self.assertEqual(self.site_path.read_text().count(setup_module.INCLUDE), 1)
        self.assertEqual(list(self.site_path.parent.iterdir()), [self.site_path])
        backups = list(setup_module.BACKUPS.iterdir())
        self.assertEqual(len(backups), 1)
        self.assertEqual(backups[0].read_text(), self.site)
        self.assertEqual((setup_module.ROOT / '.incoming').stat().st_mode & 0o777, 0o700)
        self.assertEqual(command.call_count, 6)

    def assert_setup_failure_restores_config(self, failed_call, existing_snippet):
        if existing_snippet is not None:
            setup_module.SNIPPET.parent.mkdir()
            setup_module.SNIPPET.write_bytes(existing_snippet)
            setup_module.ROOT.mkdir()
            (setup_module.ROOT / '.hosting.json').write_text(
                json.dumps({'product': 'AtmosVPN', 'owner': 'publisher'}))
        calls = []

        def run(arguments, **kwargs):
            calls.append(arguments)
            if len(calls) == failed_call:
                raise subprocess.CalledProcessError(1, arguments)

        with patch.object(setup_module.subprocess, 'run', side_effect=run):
            with self.assertRaises(subprocess.CalledProcessError):
                setup_module.install(self.helper_source, self.site_path)
        self.assertEqual(self.site_path.read_text(), self.site)
        if existing_snippet is None:
            self.assertFalse(setup_module.SNIPPET.exists())
        else:
            self.assertEqual(setup_module.SNIPPET.read_bytes(), existing_snippet)
        self.assertEqual(calls[-2:], [['nginx', '-t'], ['nginx', '-s', 'reload']])
        self.assertEqual(list(self.site_path.parent.iterdir()), [self.site_path])

    def test_nginx_validation_failure_restores_original_site(self):
        self.assert_setup_failure_restores_config(2, None)

    def test_nginx_reload_failure_restores_existing_snippet(self):
        self.assert_setup_failure_restores_config(3, b'location = /vpn/windows/old { return 404; }\n')

    def test_setup_refuses_to_change_release_owner(self):
        setup_module.ROOT.mkdir()
        (setup_module.ROOT / '.hosting.json').write_text(
            json.dumps({'product': 'AtmosVPN', 'owner': 'another-account'}))
        with patch.object(setup_module.subprocess, 'run'):
            with self.assertRaisesRegex(ValueError, 'different SSH account'):
                setup_module.install(self.helper_source, self.site_path)
        self.assertEqual(self.site_path.read_text(), self.site)
        self.assertFalse(setup_module.SNIPPET.exists())


if __name__ == '__main__':
    unittest.main()
