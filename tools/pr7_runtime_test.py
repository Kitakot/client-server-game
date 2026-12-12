"""Build-independent Docker runtime test. Creates/removes only its own container."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--image', default='strategy-server:pr7-ip')
    p.add_argument('--crypto', type=Path, required=True)
    p.add_argument('--output', type=Path, default=ROOT / 'artifacts/pr7-runtime-result.json')
    a = p.parse_args()
    def run(*cmd):
        return subprocess.check_output(cmd, text=True, encoding='utf-8', errors='replace').strip()
    def check(ok, text):
        if not ok:
            raise AssertionError(text)
    def inspect(cid):
        return json.loads(run('docker', 'inspect', cid))[0]
    def wait(predicate, seconds=25):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if predicate():
                return
            time.sleep(0.3)
        raise AssertionError('Docker runtime condition timed out')
    report = {'image': a.image}
    with tempfile.TemporaryDirectory(prefix='pr7-container-') as tmp:
        directory = Path(tmp).resolve()
        private, public = directory / 'server.key', directory / 'public.txt'
        # Вывод содержит только public pin, но не закрытый ключ.
        run(sys.executable, str(ROOT / 'tools/create_server_identity.py'),
            '--dll', str(a.crypto.resolve()), '--private', str(private), '--public', str(public))
        name = 'codex-pr7-test-' + uuid.uuid4().hex[:10]
        cid = None
        try:
            cid = run('docker', 'run', '-d', '--name', name, '--restart', 'unless-stopped',
                '--read-only', '--tmpfs', '/tmp:rw,noexec,nosuid,size=64m',
                '--cap-drop', 'ALL', '--security-opt', 'no-new-privileges:true',
                '-p', '127.0.0.1:54000:54000/udp',
                '--mount', f'type=bind,src={private},dst=/run/secrets/server.key,readonly',
                '-e', 'GAME_SERVER_KEY=/run/secrets/server.key',
                '-e', 'PR7_ENABLE_CRASH_TEST=1', a.image, 'ip')
            wait(lambda: inspect(cid)['State']['Running'] and '[READY]' in run('docker', 'logs', cid))
            report['image_id'] = inspect(cid)['Image']
            report['uid'] = run('docker', 'exec', cid, 'id', '-u')
            check(report['uid'] == '10001', 'runtime must be non-root')
            report['dependencies'] = run('docker', 'exec', cid, 'ldd', '/app/pr7_server')
            check('not found' not in report['dependencies'], 'missing runtime dependencies')
            report['integration'] = run(sys.executable, str(ROOT / 'tests/pr7_ip_integration.py'),
                '--external', '--pin-file', str(public), '--crypto', str(a.crypto.resolve()))
            check('PASS:' in report['integration'], 'cross-platform integration failed')
            before = inspect(cid)['RestartCount']
            run('docker', 'exec', cid, 'touch', '/tmp/pr7-crash-request')
            wait(lambda: inspect(cid)['RestartCount'] > before and inspect(cid)['State']['Running'])
            wait(lambda: run('docker', 'logs', cid).count('[READY]') >= 2)
            report['restart_count'] = inspect(cid)['RestartCount']
            # Новый процесс должен снова принимать реальные игровые подключения.
            report['after_restart'] = run(sys.executable, str(ROOT / 'tests/pr7_ip_integration.py'),
                '--external', '--pin-file', str(public), '--crypto', str(a.crypto.resolve()))
            run('docker', 'stop', '-t', '15', cid)
            report['exit_code'] = inspect(cid)['State']['ExitCode']
            report['server_log'] = run('docker', 'logs', cid)
            check(report['exit_code'] == 0 and '[STOP]' in report['server_log'], 'SIGTERM failed')
            report['status'] = 'PASS'
            a.output.parent.mkdir(parents=True, exist_ok=True)
            a.output.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
            print('PASS: Linux runtime UID10001, Windows-to-Linux encrypted UDP, restart/reconnect, SIGTERM exit0')
            print(a.output.resolve())
        finally:
            if cid:
                subprocess.run(['docker', 'rm', '-f', cid], check=False, stdout=subprocess.DEVNULL)


if __name__ == '__main__':
    main()
