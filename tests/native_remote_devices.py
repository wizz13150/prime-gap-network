"""Two computers of one person and a stranger between them: three real nodes, two real device services.

    python3 native_remote_devices.py --core DIR_OF_RIECOIND

The two computers have no connection to each other. Every step a person takes is written to the service as Horizon does.
"""
import argparse
import json
from pathlib import Path
import queue
import socket
import statistics
import subprocess
import sys
import tempfile
import threading
import time

HOST = Path(__file__).resolve().parents[1] / 'src/engine/runtime_host/horizon_engine_host.py'
CARD = 'a1' * 16


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


class Node:
    def __init__(self, core, root, name, lane=True):
        self.core, self.data, self.port, self.rpc = core, root / name, free_port(), free_port()
        self.data.mkdir()
        self.process = subprocess.Popen([core / 'riecoind', '-testnet', f'-datadir={self.data}', f'-port={self.port}', f'-rpcport={self.rpc}',
                                         f'-bind=127.0.0.1:{self.port}', '-listenonion=0', '-dnsseed=0', '-fixedseeds=0', '-discover=0',
                                         f'-pgndevice={int(lane)}'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(200):
            if subprocess.run(self._cli('getblockcount'), capture_output=True).returncode == 0:
                return
            time.sleep(0.1)
        raise RuntimeError('The node did not start')

    def _cli(self, *words):
        return [self.core / 'riecoin-cli', '-testnet', f'-datadir={self.data}', f'-rpcport={self.rpc}', *map(str, words)]

    def call(self, *words):
        out = subprocess.run(self._cli(*words), capture_output=True, text=True, check=True).stdout.strip()
        return json.loads(out) if out[:1] in ('[', '{') else out

    def stop(self):
        self.call('stop')
        self.process.wait(30)


class Computer:
    def __init__(self, root, name, node, network):
        self.speaking = threading.Lock()
        self.name, self.events, self.heard, self.directory = name, [], queue.Queue(), root / (name + '-service')
        self.process = subprocess.Popen([sys.executable, HOST, '--remote-devices', '--directory', self.directory, '--network', network,
                                         '--core-port', str(node.rpc), '--core-credential', node.data / 'testnet/.cookie'],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        threading.Thread(target=self._listen, daemon=True).start()

    def _listen(self):
        for line in self.process.stdout:
            self.heard.put(json.loads(line))

    def say(self, **line):
        with self.speaking:
            self.process.stdin.write(json.dumps(line).encode() + b'\n')
            self.process.stdin.flush()

    def until(self, wanted, what, seconds=30):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                event = self.heard.get(timeout=0.2)
            except queue.Empty:
                continue
            self.events.append(event)
            if wanted(event):
                return event
        raise AssertionError(f'{self.name}: {what} did not happen in {seconds} s; last: {self.events[-2:]}')

    def step(self, step, seconds=30):
        return self.until(lambda each: each['event'] == 'state' and each['step'] == step, step, seconds)

    def close(self):
        self.process.stdin.close()
        return self.process.wait(10)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--core', type=Path, required=True)
    args = parser.parse_args()
    began = time.monotonic()

    def tell(text):
        print(f'{time.monotonic() - began:6.1f} s  {text}', flush=True)

    with tempfile.TemporaryDirectory() as place:
        root, nodes = Path(place), []
        try:
            nodes = [Node(args.core, root, name) for name in ('alex', 'stranger', 'wizz')]
            here, stranger, there = nodes
            for node in (here, there):
                node.call('addnode', f'127.0.0.1:{stranger.port}', 'onetry')
            for _ in range(100):
                peers = stranger.call('getpeerinfo')
                if sum(int(row['services'], 16) >> 27 & 1 for row in peers) == 2:
                    break
                time.sleep(0.1)
            else:
                raise AssertionError(f'the lane is not announced: {[row["services"] for row in peers]}')
            network = here.call('getblockhash', 0)
            relay = Computer(root, 'stranger', stranger, network)
            alex, wizz = Computer(root, 'ALEX', here, network), Computer(root, 'WIZZ', there, network)
            mining = [False]

            def cards():
                wizz.say(op='cards', cards=[dict(id=CARD, name='RTX 3090', mining=mining[0], stopping=False, view=dict(watts=300, state='x' * 3000))])
            alex.say(op='me', name='ALEX', subject='0014' + 'aa' * 20)
            wizz.say(op='me', name='WIZZ', subject='0014' + 'bb' * 20)
            relay.say(op='me', name='stranger', subject='')
            cards()
            silent = threading.Event()

            def speak():
                while not silent.wait(1):  # Horizon says its cards every second
                    cards()
            speaker = threading.Thread(target=speak, daemon=True)
            speaker.start()
            tell('three nodes, three services')
            for each in (alex, wizz):
                each.say(op='add')
            code = wizz.step('code')['code']
            alex.say(op='join', code=code)
            numbers = [each.step('compare')['number'] for each in (alex, wizz)]
            assert numbers[0] == numbers[1] and len(numbers[0]) == 11, numbers
            tell('same number on both screens')
            for each in (alex, wizz):
                each.say(op='compared', same=True)
                each.step('allow')
            alex.say(op='allow', cards=[])
            wizz.say(op='allow', cards=[dict(id=CARD, see=True, command=True)])
            for each in (alex, wizz):
                each.until(lambda row: row['event'] == 'linked', 'the link')
            tell('linked')
            for each in (alex, wizz):
                each.say(op='finish')
            alex.say(op='watch', on=True)
            ages, gaps, before = [], [], None
            while len(ages) < 8:
                event = alex.until(lambda row: row['event'] == 'cards' and row['cards'] and row['cards'][0]['view'], 'the cards', 20)
                now = time.monotonic()
                ages.append(event['age_ms'])
                gaps.append(now - before if before else 0)
                before = now
            tell(f'cards: age {statistics.median(ages)} ms at most {max(ages)} ms, one answer every {statistics.median(gaps[1:]):.1f} s')
            assert max(ages) < 15000
            for action in ('start', 'stop'):
                asked = time.monotonic()
                alex.say(op='order', device=event['device'], card=CARD, action=action, id=action)
                order = wizz.until(lambda row: row['event'] == 'order', 'the order')
                reached = time.monotonic() - asked
                assert (order['card'], order['action'], order['name']) == (CARD, action, 'ALEX'), order
                mining[0] = action == 'start'
                cards()
                wizz.say(op='order_result', id=order['id'], done=True, reason='')
                receipt = alex.until(lambda row: row['event'] == 'receipt', 'the receipt')
                assert receipt['id'] == action and receipt['state'] == 'done', receipt
                tell(f'{action}: reached the card in {reached:.1f} s, confirmed in {time.monotonic() - asked:.1f} s')
                alex.until(lambda row: row['event'] == 'cards' and row['cards'][0]['mining'] == mining[0], 'the new state', 20)
            (wizz.directory / 'remote-access-off').touch()
            alex.until(lambda row: row['event'] == 'cards' and not row['cards'], 'the refusal', 20)
            tell('remote access off: nothing is shown any more')
            alex.say(op='remove', device=event['device'])
            alex.until(lambda row: row['event'] == 'state' and len(row['computers']) == 1, 'the removal here')
            (wizz.directory / 'remote-access-off').unlink()
            wizz.until(lambda row: row['event'] == 'unlinked', 'the removal')
            tell('removed on one side while the other was closed to everybody, gone on both')
            assert not [row for row in relay.events if row['event'] in ('cards', 'order', 'linked')], 'the stranger learnt something'
            silent.set()
            speaker.join()
            assert [each.close() for each in (alex, wizz, relay)] == [0, 0, 0]
        finally:
            for node in nodes:
                node.stop()
    tell('PASS native remote devices')


if __name__ == '__main__':
    main()
