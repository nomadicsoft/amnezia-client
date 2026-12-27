import argparse
import glob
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
RUNCLOUD_CONFIG = Path('/etc/nginx-rc/nginx.conf')
RUNCLOUD_BINARY = Path('/usr/local/sbin/nginx-rc')


def nginx_tokens(source):
    return [(match.group(), match.start()) for match in re.finditer(
        r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|\#[^\n]*|[{};]|[^\s{};]+', source)
        if not match.group().startswith('#')]


def server_blocks(source):
    tokens = nginx_tokens(source)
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
                    blocks.append((start, position, names, tls))
                    break
            elif depth == 1:
                if token == ';':
                    if directive and directive[0] == 'server_name':
                        names.extend(directive[1:])
                    if len(directive) > 1 and directive[0] == 'listen':
                        tls = tls or directive[1].split(':')[-1] == '443' or 'ssl' in directive[2:]
                    directive = []
                else:
                    directive.append(token.strip('\'"'))
    return blocks


def tls_server_blocks(source):
    return [(start, end) for start, end, names, tls in server_blocks(source)
            if tls and any(name in ('atmoscompute.com', '.atmoscompute.com') for name in names)]


def detect_nginx():
    if RUNCLOUD_CONFIG.is_file():
        candidates = [str(RUNCLOUD_BINARY), shutil.which('nginx-rc'), '/RunCloud/Packages/nginx-rc/sbin/nginx']
        binary = next((path for path in candidates if path and os.access(path, os.X_OK)), None)
        if not binary:
            raise ValueError('RunCloud configuration exists, but its nginx binary was not found')
        return [binary, '-c', str(RUNCLOUD_CONFIG)], RUNCLOUD_CONFIG
    binary = shutil.which('nginx')
    if not binary:
        raise ValueError('Neither standard nginx nor RunCloud nginx was found')
    return [binary], None


def expanded_config(path, prefix, excluded=None, parents=()):
    path = Path(path).resolve()
    if path == excluded:
        return ''
    if path in parents or len(parents) >= 32:
        raise ValueError('Recursive nginx configuration includes are not supported')
    source = path.read_text()
    tokens = nginx_tokens(source)
    output, start = [], 0
    for index in range(len(tokens) - 2):
        if tokens[index][0] != 'include' or tokens[index + 2][0] != ';':
            continue
        pattern = Path(tokens[index + 1][0].strip('\'"'))
        if not pattern.is_absolute():
            pattern = prefix / pattern
        end = tokens[index + 2][1] + 1
        output.append(source[start:end])
        for child in sorted(glob.glob(str(pattern))):
            output.append('\n' + expanded_config(child, prefix, excluded, parents + (path,)) + '\n')
        start = end
    output.append(source[start:])
    return ''.join(output)


def server_includes(source):
    depth, directive, includes = 0, [], []
    for token, _ in nginx_tokens(source):
        if token == '{':
            depth += 1
            directive = []
        elif token == '}':
            depth -= 1
            directive = []
        elif depth == 0:
            if token == ';':
                if len(directive) == 2 and directive[0] == 'include':
                    includes.append(directive[1])
                directive = []
            else:
                directive.append(token.strip('\'"'))
    return includes


def has_download_route(source):
    directive = []
    for token, _ in nginx_tokens(source):
        if token in ('{', '}', ';'):
            if token == '{' and len(directive) >= 2 and directive[0] == 'location':
                flags = re.IGNORECASE if directive[1] == '~*' else 0
                if re.search(r'/vpn/windows(?![\w-])', directive[-1].strip('\'"'), flags):
                    return True
            directive = []
        else:
            directive.append(token)
    return False


def runcloud_snippet(site_path, config):
    source = expanded_config(site_path or config, config.parent)
    blocks = tls_server_blocks(source)
    if len(blocks) != 1:
        raise ValueError('RunCloud must have one HTTPS server block for atmoscompute.com; use -NginxSite to select its site file')
    start, end = blocks[0]
    candidates = []
    for value in server_includes(source[start:end]):
        pattern = Path(value)
        if not pattern.is_absolute():
            pattern = config.parent / pattern
        if (pattern.parent.resolve() == (config.parent / 'extra.d').resolve()
                and re.fullmatch(r'[A-Za-z0-9_.-]+\.location\.main(?:-before)?\.\*\.conf', pattern.name)):
            candidates.append(pattern.resolve())
    candidates = sorted(set(candidates), key=lambda path: ('main-before' not in path.name, str(path)))
    if not candidates:
        raise ValueError('No RunCloud location.main custom include was found; managed configuration will not be edited')
    pattern = candidates[0]
    full_source = expanded_config(config, config.parent)
    for first, last, names, _ in server_blocks(full_source):
        includes = [(Path(value) if Path(value).is_absolute() else config.parent / value).resolve()
                    for value in server_includes(full_source[first:last])]
        if pattern in includes and (not names or any(
                name not in ('atmoscompute.com', 'www.atmoscompute.com', '.atmoscompute.com') for name in names)):
            raise ValueError('The RunCloud custom include is shared with another domain')
    snippet = pattern.with_name(pattern.name.replace('*', 'atmosvpn-windows-downloads'))
    clean_source = expanded_config(site_path or config, config.parent, excluded=snippet.resolve())
    for first, last in tls_server_blocks(clean_source):
        if has_download_route(clean_source[first:last]):
            raise ValueError('The RunCloud site already has a download route; review the existing configuration')
    return snippet


def add_include(source):
    blocks = tls_server_blocks(source)
    if len(blocks) != 1:
        raise ValueError('The selected site must contain exactly one HTTPS server block for atmoscompute.com')
    start, end = blocks[0]
    body = source[start:end]
    if INCLUDE in body:
        return source
    if has_download_route(body):
        raise ValueError('The site already has a download route. Review it before changing the configuration')
    return source[:end] + f'\n    {INCLUDE}\n' + source[end:]


def nginx_snippet():
    return f'''location = /vpn/windows/stable.json {{
    alias {ROOT}/stable.json;
    default_type application/json;
    add_header Cache-Control "no-store" always;
    add_header X-Content-Type-Options "nosniff" always;
}}
location = /vpn/windows/manual.json {{
    alias {ROOT}/manual.json;
    default_type application/json;
    add_header Cache-Control "no-store" always;
    add_header X-Content-Type-Options "nosniff" always;
}}
location ^~ /vpn/windows/manual/ {{
    alias {ROOT}/manual/;
    autoindex off;
    types {{ text/html html; application/json json; application/octet-stream exe; }}
    default_type application/octet-stream;
    add_header Cache-Control "public, max-age=31536000, immutable";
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
    nginx, runcloud = detect_nginx()
    subprocess.run(nginx + ['-t'], check=True, stdout=subprocess.DEVNULL)
    changes = {}
    if runcloud:
        snippet = runcloud_snippet(site_path, runcloud)
    else:
        site = choose_site(site_path)
        changes[site] = add_include(site.read_text()).encode()
        snippet = SNIPPET
    changes[snippet] = nginx_snippet().encode()
    marker = ROOT / '.hosting.json'
    if ROOT.exists() and not marker.exists():
        raise ValueError('The release directory already exists without an AtmosVPN ownership marker')
    if marker.exists() and json.loads(marker.read_text()).get('product') != 'AtmosVPN':
        raise ValueError('The release directory belongs to another application')
    if snippet.exists() and not marker.exists():
        raise ValueError('The nginx snippet already exists without an AtmosVPN ownership marker')
    user = pwd.getpwnam(os.environ.get('SUDO_USER') or 'root')
    if marker.exists() and json.loads(marker.read_text()).get('owner') != user.pw_name:
        raise ValueError('This download directory was configured for a different SSH account')
    for directory in (ROOT, ROOT / 'releases', ROOT / 'manual', ROOT / '_setup', ROOT / '.incoming'):
        directory.mkdir(parents=True, exist_ok=True)
        os.chown(directory, user.pw_uid, user.pw_gid)
        directory.chmod(0o700 if directory.name == '.incoming' else 0o755)
    marker.write_text(json.dumps({'product': 'AtmosVPN', 'owner': user.pw_name}))
    HELPER.parent.mkdir(parents=True, exist_ok=True)
    atomic_write(HELPER, Path(helper_source).read_bytes(), 0o755)
    snippet.parent.mkdir(parents=True, exist_ok=True)
    previous = {path: path.read_bytes() if path.exists() else None for path in changes}
    modes = {path: path.stat().st_mode & 0o777 if path.exists() else 0o644 for path in changes}
    for path, content in changes.items():
        if previous[path] is not None and previous[path] != content:
            BACKUPS.mkdir(parents=True, mode=0o700, exist_ok=True)
            shutil.copy2(path, BACKUPS / (path.name + '-' + uuid.uuid4().hex))
    try:
        for path, content in changes.items():
            if previous[path] != content:
                atomic_write(path, content, modes[path])
        subprocess.run(nginx + ['-t'], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(nginx + ['-s', 'reload'], check=True)
    except Exception:
        for path, content in previous.items():
            if content is None:
                path.unlink(missing_ok=True)
            else:
                atomic_write(path, content, modes[path])
        subprocess.run(nginx + ['-t'], check=False, stdout=subprocess.DEVNULL)
        subprocess.run(nginx + ['-s', 'reload'], check=False)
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
