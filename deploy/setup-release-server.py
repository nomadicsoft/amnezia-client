import argparse
import json
import os
from pathlib import Path
import pwd
import re
import shutil
import subprocess
import sys
import uuid

ROOT = Path('/srv/atmosvpn-releases')
HELPER = Path('/usr/local/lib/atmosvpn-release-host.py')
SNIPPET = Path('/etc/nginx/snippets/atmosvpn-windows-downloads.conf')
BACKUPS = Path('/var/backups/atmosvpn')
INCLUDE = f'include {SNIPPET};'


def tls_server_blocks(source):
    tokens = [(match.group(), match.start()) for match in re.finditer(
        r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|\#[^\n]*|[{};]|[^\s{};]+', source)
        if not match.group().startswith('#')]
    blocks = []
    for index in range(len(tokens) - 1):
        if tokens[index][0] != 'server' or tokens[index + 1][0] != '{':
            continue
        depth, directive, names, tls = 1, [], [], False
        start = tokens[index + 1][1] + 1
        for token, position in tokens[index + 2:]:
            if token == '{':
                depth += 1
                directive = []
            elif token == '}':
                depth -= 1
                directive = []
                if depth == 0:
                    if tls and any(name in ('atmoscompute.com', '.atmoscompute.com') for name in names):
                        blocks.append((start, position))
                    break
            elif depth == 1:
                if token == ';':
                    if directive and directive[0] == 'server_name':
                        names.extend(directive[1:])
                    if len(directive) > 1 and directive[0] == 'listen':
                        tls = tls or directive[1].split(':')[-1] == '443'
                    directive = []
                else:
                    directive.append(token.strip('\'"'))
    return blocks


def add_include(source):
    blocks = tls_server_blocks(source)
    if len(blocks) != 1:
        raise ValueError('The selected site must contain exactly one HTTPS server block for atmoscompute.com')
    start, end = blocks[0]
    body = source[start:end]
    if INCLUDE in body:
        return source
    if '/vpn/windows' in body:
        raise ValueError('The site already has a download route. Review it before changing the configuration')
    return source[:end] + f'\n    {INCLUDE}\n' + source[end:]


def nginx_snippet():
    return f'''location = /vpn/windows/stable.json {{
    alias {ROOT}/stable.json;
    default_type application/json;
    add_header Cache-Control "no-store" always;
    add_header X-Content-Type-Options "nosniff" always;
}}
location ^~ /vpn/windows/releases/ {{
    alias {ROOT}/releases/;
    autoindex off;
    default_type application/octet-stream;
    add_header Cache-Control "public, max-age=31536000, immutable";
    add_header X-Content-Type-Options "nosniff" always;
}}
location ^~ /vpn/windows/_setup/ {{
    alias {ROOT}/_setup/;
    autoindex off;
    default_type text/plain;
    add_header Cache-Control "no-store" always;
    add_header X-Content-Type-Options "nosniff" always;
}}
location ^~ /vpn/windows/ {{
    return 404;
}}
'''


def choose_site(explicit):
    if explicit:
        paths = {Path(explicit).resolve()}
    else:
        paths = {path.resolve() for directory in ('/etc/nginx/sites-enabled', '/etc/nginx/conf.d')
                 for path in Path(directory).glob('*') if path.is_file()}
    matches = [path for path in paths if tls_server_blocks(path.read_text())]
    if len(matches) != 1:
        raise ValueError('Could not select one nginx site automatically. Rerun Windows setup with -NginxSite /path/to/the/site')
    return matches[0]


def atomic_write(path, data, mode=0o644):
    temporary = path.with_name(path.name + '.atmosvpn-' + uuid.uuid4().hex)
    try:
        temporary.write_bytes(data)
        temporary.chmod(mode)
        if path.exists():
            stat = path.stat()
            os.chown(temporary, stat.st_uid, stat.st_gid)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def install(helper_source, site_path=None):
    if os.geteuid() != 0:
        raise ValueError('The initial server setup requires root or passwordless sudo')
    subprocess.run(['nginx', '-t'], check=True, stdout=subprocess.DEVNULL)
    site = choose_site(site_path)
    original = site.read_bytes()
    updated = add_include(original.decode()).encode()
    marker = ROOT / '.hosting.json'
    if ROOT.exists() and not marker.exists():
        raise ValueError('The release directory already exists without an AtmosVPN ownership marker')
    if marker.exists() and json.loads(marker.read_text()).get('product') != 'AtmosVPN':
        raise ValueError('The release directory belongs to another application')
    if SNIPPET.exists() and not marker.exists():
        raise ValueError('The nginx snippet already exists without an AtmosVPN ownership marker')
    user = pwd.getpwnam(os.environ.get('SUDO_USER') or 'root')
    if marker.exists() and json.loads(marker.read_text()).get('owner') != user.pw_name:
        raise ValueError('This download directory was configured for a different SSH account')
    for directory in (ROOT, ROOT / 'releases', ROOT / '_setup', ROOT / '.incoming'):
        directory.mkdir(parents=True, exist_ok=True)
        os.chown(directory, user.pw_uid, user.pw_gid)
        directory.chmod(0o700 if directory.name == '.incoming' else 0o755)
    marker.write_text(json.dumps({'product': 'AtmosVPN', 'owner': user.pw_name}))
    HELPER.parent.mkdir(parents=True, exist_ok=True)
    atomic_write(HELPER, Path(helper_source).read_bytes(), 0o755)
    SNIPPET.parent.mkdir(parents=True, exist_ok=True)
    previous_snippet = SNIPPET.read_bytes() if SNIPPET.exists() else None
    if updated != original:
        BACKUPS.mkdir(parents=True, mode=0o700, exist_ok=True)
        shutil.copy2(site, BACKUPS / (site.name + '-' + uuid.uuid4().hex))
    try:
        atomic_write(SNIPPET, nginx_snippet().encode())
        atomic_write(site, updated, site.stat().st_mode & 0o777)
        subprocess.run(['nginx', '-t'], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['nginx', '-s', 'reload'], check=True)
    except Exception:
        atomic_write(site, original, site.stat().st_mode & 0o777)
        if previous_snippet is None:
            SNIPPET.unlink(missing_ok=True)
        else:
            atomic_write(SNIPPET, previous_snippet)
        subprocess.run(['nginx', '-t'], check=False, stdout=subprocess.DEVNULL)
        subprocess.run(['nginx', '-s', 'reload'], check=False)
        raise
    return {'configured': True, 'transport': 'ssh', 'publicBaseUrl': 'https://atmoscompute.com/vpn/windows'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--helper', required=True)
    parser.add_argument('--nginx-site')
    args = parser.parse_args()
    try:
        print(json.dumps(install(args.helper, args.nginx_site)))
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        print(str(error), file=sys.stderr)
        sys.exit(1)
