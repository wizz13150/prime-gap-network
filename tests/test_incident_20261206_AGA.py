"""AGA. Replay the delivered and migrated adapters against their respective enrolled miner."""
import ast
import base64
from contextlib import nullcontext
import io
import json
from pathlib import Path, PureWindowsPath
import re
import runpy
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch


DIR = Path(__file__).resolve().parents[1] / 'tools/wizz-paired-transport'
DELIVERED = DIR / 'livre.py'
MIGRATED = DIR / 'pgn-paired-transport.py'


def deployment(adapter):
    """Use the independent before/after migration recipe as data. Never execute it."""
    tree = ast.parse(adapter.read_text(encoding='utf-8'))
    function = next(x for x in tree.body if isinstance(x, ast.FunctionDef) and x.name == 'attach_mining')
    check, = (c for c in ast.walk(function) if isinstance(c, ast.Call)
              and isinstance(c.func, ast.Attribute) and c.func.attr == 'fullmatch')
    # The historical adapters only accept their own literal label. Never access it as a file.
    label = ast.literal_eval(check.args[0])
    layout = {'peer': PureWindowsPath(label).parent / 'peer-continuity'}
    recipe = ast.parse((DIR/'preparer.py').read_text(encoding='utf-8'))
    for statement in recipe.body:
        if not (isinstance(statement, ast.Expr) and isinstance(statement.value, ast.Call)
                and isinstance(statement.value.func, ast.Name) and statement.value.func.id == 'sub'):
            continue
        row = ast.literal_eval(statement.value.args[int(adapter == MIGRATED)]).strip()
        match = re.fullmatch(r'(recovery|launcher|executable) = (peer|recovery) \+ "/([^"]+)"', row)
        if match:
            name, base, tail = match.groups()
            layout[name] = layout[base] / tail
    return label, layout


class PairedHarness:
    def __init__(self, adapter):
        self.adapter = adapter
        self.label, layout = deployment(adapter)
        self.worker = layout['executable']
        self.supervisor = layout['launcher']
        self.receipt = layout['recovery'] / 'started.json'
        self.actions = []
        self.alive = True
        self.received = io.BytesIO()
        self.stopped = False

    def exec_command(self, command, timeout):
        # Capture the adapter's request in memory. Never dispatch any command.
        body = base64.b64decode(command.rsplit(' ', 1)[1]).decode('utf-16le')
        paths = {name: PureWindowsPath(path) for name, path in
                 re.findall(r"^\$(launcher|worker|marker)='([^']+)'", body, re.M)}
        if paths['worker'] != self.worker or paths['marker'] != self.receipt:
            raise AssertionError('The adapter targeted a different miner deployment')
        action = re.search(r"if\('(start|stop)' -eq 'stop'", body)[1]
        self.actions.append(action)
        accepted = paths['launcher'] == self.supervisor
        if accepted and action == 'stop':
            self.alive = False
        out = io.BytesIO(b'OK' if accepted else b'')
        out.channel = SimpleNamespace(recv_exit_status=lambda: 0 if accepted else 1)
        return None, out, io.BytesIO(b'Paired worker has another supervisor')

    def receive(self, size):
        if self.stopped:
            raise AssertionError('Unexpected read after user command')
        self.consume_input()
        return b''.join(json.dumps(dict(schema='PGN_LIGHT_WORKER_V1', phase='computing',
                                        sample=number)).encode() + b'\n' for number in (1, 2))

    def open_sftp(self):
        # The delivered adapter reads an in-memory stream from an initially empty log.
        stream = SimpleNamespace(seek=lambda _: None, tell=lambda: 0, read=self.receive)
        return nullcontext(SimpleNamespace(get_channel=lambda: SimpleNamespace(settimeout=lambda _: None),
            stat=lambda _: SimpleNamespace(st_size=0), open=lambda *_: nullcontext(stream)))

    def get_transport(self):
        # The migrated adapter expects the live marker before accepting undated packets.
        channel = SimpleNamespace(settimeout=lambda _: None, exec_command=lambda _: None,
            recv=lambda size: b'PGN_TAIL_LIVE\n' + self.receive(size), close=lambda: None)
        return SimpleNamespace(open_session=lambda timeout: channel)

    def deferred(self, target, daemon):
        self.consume_input = target
        return SimpleNamespace(start=lambda: None)

    def attach(self, instruction=b'stop\n'):
        with patch.dict(sys.modules, {'paramiko': SimpleNamespace(SSHException=OSError)}):
            attach = runpy.run_path(str(self.adapter))['attach_mining']
        event = SimpleNamespace(set=lambda: setattr(self, 'stopped', True),
                                wait=lambda _: self.stopped, is_set=lambda: self.stopped)
        threads = SimpleNamespace(Event=lambda: event, Thread=self.deferred)
        streams = SimpleNamespace(stdin=SimpleNamespace(buffer=io.BytesIO(instruction)),
                                  stdout=SimpleNamespace(buffer=self.received))
        with patch.dict(attach.__globals__, threading=threads, sys=streams):
            return attach(self if self.adapter == DELIVERED else lambda: self, self.label)


class AGA(unittest.TestCase):
    def test_existing_primary_supervisor_attaches_once_reports_and_stops(self):
        for adapter in (DELIVERED, MIGRATED):
            with self.subTest(adapter=adapter.name):
                peer = PairedHarness(adapter)
                self.assertEqual(peer.attach(), 0)
                self.assertEqual(peer.actions, ['start', 'stop'])
                reports = [json.loads(row) for row in peer.received.getvalue().splitlines()]
                self.assertEqual([(r['phase'], r['sample']) for r in reports],
                                 [('computing', 1), ('computing', 2)])
                self.assertFalse(peer.alive)

    def test_detach_keeps_the_existing_miner(self):
        for adapter in (DELIVERED, MIGRATED):
            with self.subTest(adapter=adapter.name):
                peer = PairedHarness(adapter)
                self.assertEqual(peer.attach(b'detach\n'), 0)
                self.assertEqual(peer.actions, ['start'])
                self.assertTrue(peer.alive)

    def test_foreign_supervisor_never_receives_stop(self):
        before, after = PairedHarness(DELIVERED), PairedHarness(MIGRATED)
        self.assertNotEqual(before.worker, after.worker)
        self.assertNotEqual(before.receipt, after.receipt)
        self.assertNotEqual(before.supervisor, after.supervisor)
        for adapter, foreign in ((MIGRATED, before.supervisor), (DELIVERED, after.supervisor)):
            own = PairedHarness(adapter).supervisor
            for other in (foreign, own.parent/'other'/own.name, own.with_name(foreign.name)):
                with self.subTest(adapter=adapter.name, same_name=other.name == own.name):
                    peer = PairedHarness(adapter)
                    peer.supervisor = other
                    with self.assertRaisesRegex(RuntimeError, 'Paired worker has another supervisor'):
                        peer.attach()
                    self.assertEqual(peer.actions, ['start'])
                    self.assertEqual(peer.received.getvalue(), b'')
                    self.assertTrue(peer.alive)
