"""Run a Qt test that plays its own HTTPS nodes, with a certificate of localhost made for this run only.

Usage: python run_with_local_certificate.py <test program> [more arguments]
The key lives in a temporary folder and goes away with it. Exit code 77: no tool here can make a certificate.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from incident_native import loopback_fixture


def with_openssl(tool, folder):
    config, key, certificate = folder/'local.cnf', folder/'local.pem', folder/'localhost.crt'
    config.write_text('[req]\ndistinguished_name=name\nx509_extensions=ext\nprompt=no\n[name]\nCN=localhost\n'
                      '[ext]\nsubjectAltName=DNS:localhost,IP:127.0.0.1\n', encoding='ascii')
    for command in (['ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', key],
                    ['req', '-x509', '-new', '-config', config, '-key', key, '-days', '1', '-out', certificate]):
        subprocess.run([tool, *map(str, command)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return certificate, key


def main():
    program = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as directory:
        folder = Path(directory)
        try:
            pair = loopback_fixture(folder)
        except ImportError:
            git = Path(os.environ.get('ProgramFiles', ''))/'Git/usr/bin/openssl.exe'
            tool = shutil.which('openssl') or (str(git) if git.is_file() else None)
            if not tool:
                print('No tool here can make a certificate: cryptography and openssl are both missing.')
                return 77
            pair = with_openssl(tool, folder)
        env = dict(os.environ, QT_QPA_PLATFORM='offscreen')
        return subprocess.run([program, *map(str, pair), *sys.argv[2:]], env=env, timeout=300).returncode


if __name__ == '__main__':
    sys.exit(main())
