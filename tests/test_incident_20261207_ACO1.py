"""Legacy forwarding regression. No port, certificate, daemon or remote connection."""
import asyncio
import importlib.util
import unittest
from unittest.mock import AsyncMock, Mock, patch
from incident_native import ROOT

FILE = ROOT / 'tools/horizon-work-recovery/pgn-work-public-current.py'


class LegacyForward(unittest.IsolatedAsyncioTestCase):
    async def test_forward_success_and_refusal_without_losing_prefix_or_continuation(self):
        spec = importlib.util.spec_from_file_location('legacy_forward', FILE)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        journal = module.JOURNAL = Mock()
        relay = object.__new__(module.Relay)
        relay.routes = {('GET','/v1/status'):0}
        relay.work_port, relay.client_host = 0, 'local.invalid'
        relay.certificate = object()
        relay.light_slots = asyncio.BoundedSemaphore(1)
        for status, body in [(b'200 OK', b'{"ok":1}'), (b'400 Bad Request', b'{"error":"unavailable"}')]:
            with self.subTest(status=status):
                request = asyncio.StreamReader()
                request.feed_data(b' /v1/status HTTP/1.1\r\nHost: local.invalid\r\n\r\n')
                request.feed_eof()
                response = b'HTTP/1.1 '+status+b'\r\nContent-Length: '+str(len(body)).encode()+b'\r\n\r\n'+body
                source = Mock(read=AsyncMock(side_effect=[response[:-2],response[-2:],b'']))
                upstream = Mock(drain=AsyncMock(), wait_closed=AsyncMock())
                sent=bytearray()
                client=Mock(write=sent.extend,drain=AsyncMock(),can_write_eof=lambda:False)
                with patch.object(module.asyncio,'open_connection',AsyncMock(return_value=(source,upstream))):
                    await relay.work(b'GET',request,client)
                self.assertEqual(bytes(sent),response)
                self.assertEqual(journal.note.call_args.args[0],'ok' if status.startswith(b'2') else 'passerelle-400')
                upstream.wait_closed.assert_awaited_once()
                self.assertFalse(relay.light_slots.locked())
