"""Paired adapter against an inert transport. No command, thread or host is started."""
from base64 import b64decode
import io
import json
from pathlib import Path, PureWindowsPath
import re
import runpy
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch


ADAPTER = Path(__file__).resolve().parents[1] / 'tools/wizz-paired-transport/pgn-paired-transport.py'
# This is a label passed to the historical adapter. No filesystem operation uses it.
LABEL = 'C:/Users/wizz/AppData/Local/Temp/pgn-7fb1c946-seq67-wizz/light-worker'


class PairedHarness:
    def __init__(self, supervisor):
        self.supervisor = supervisor
        self.actions = []
        self.alive = True
        self.received = io.BytesIO()

    def exec_command(self, command, timeout):
        # Read the request issued by attach_mining. Never execute it.
        body = b64decode(command.rsplit(' ', 1)[1]).decode('utf-16le')
        requested = PureWindowsPath(re.search(r"\$launcher='([^']+)'", body)[1]).name
        action = re.search(r"if\('(start|stop)' -eq 'stop'", body)[1]
        self.actions.append(action)
        accepted = requested == self.supervisor
        if accepted and action == 'stop':
            self.alive = False
        out = io.BytesIO(b'OK' if accepted else b'')
        out.channel = SimpleNamespace(recv_exit_status=lambda: 0 if accepted else 1)
        return None, out, io.BytesIO(b'Paired worker has another supervisor')

    def get_transport(self):
        def receive(size):
            self.consume_input()
            return (b'PGN_TAIL_LIVE\n{"schema":"PGN_LIGHT_WORKER_V1","phase":"computing"}\n')
        channel = SimpleNamespace(settimeout=lambda x: None, exec_command=lambda cmd: None,
                                  recv=receive, close=lambda: None)
        return SimpleNamespace(open_session=lambda timeout: channel)

    def deferred(self, target, daemon):
        self.consume_input = target
        return SimpleNamespace(start=lambda: None)

    def attach(self):
        with patch.dict(sys.modules, {'paramiko': SimpleNamespace(SSHException=OSError)}):
            adapter = runpy.run_path(str(ADAPTER))
        with patch.object(adapter['threading'], 'Thread', self.deferred), \
                patch.object(sys, 'stdin', SimpleNamespace(buffer=io.BytesIO(b'stop\n'))), \
                patch.object(sys, 'stdout', SimpleNamespace(buffer=self.received)):
            try:
                return adapter['attach_mining'](lambda: self, LABEL)
            except RuntimeError as error:
                if str(error) != 'Paired worker has another supervisor':
                    raise
                return str(error)


class AGA(unittest.TestCase):
    def setUp(self):
        # Control: an existing session with the adapter's expected launcher.
        current = PairedHarness('lanceur.py')
        self.assertEqual(current.attach(), 0)
        self.assertEqual(current.actions, ['start', 'stop'])
        self.assertEqual(json.loads(current.received.getvalue())['phase'], 'computing')
        self.assertFalse(current.alive)

    @unittest.expectedFailure
    def test_defaut_ouvert_aga_original_primary_launcher_not_honoured(self):
        # Private h81 adapter not in this checkout. Only the versioned adapter is tested.
        primary = PairedHarness('run-beta56-signed-alex-primary.py')
        self.assertEqual(primary.attach(), 0)
        self.assertEqual(primary.actions, ['start', 'stop'])
        self.assertFalse(primary.alive)
