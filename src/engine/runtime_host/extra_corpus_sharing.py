"""Send the miner's retained Gold reports to a full node, in the background."""

import os
from queue import Empty, Queue
import sys
from threading import get_native_id

from extra_corpus_wire import decode, parse_indices, parse_report, parse_token
from light_peer_client import PeerConnection


WRITE_INTERVAL = .25
CONNECTION_RETRY_SECONDS = 15


def _lower_thread_priority():
    try:
        if os.name == 'nt':
            import ctypes
            from ctypes import wintypes
            kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            kernel.GetCurrentThread.restype = wintypes.HANDLE
            kernel.SetThreadPriority.argtypes = [wintypes.HANDLE, ctypes.c_int]
            kernel.SetThreadPriority(kernel.GetCurrentThread(), 0x00010000)  # THREAD_MODE_BACKGROUND_BEGIN
        elif sys.platform == 'linux':
            os.setpriority(os.PRIO_PROCESS, get_native_id(), 10)
    except OSError:
        pass


def _reply(reports, payload):
    try:
        request = decode(payload.decode('ascii'))
        if request.keys() != {'t', 'r', 'i', 'q'} or request['t'] != 'ask':
            return iter(())
        identity = parse_report(request['r'])
        indices = parse_indices(request['i'])
        token = parse_token(request['q'])
    except (ValueError, RecursionError):
        return iter(())
    return reports.reply(identity, frozenset(indices), token)


def _share_connection(connection, inbox, reports, stop):
    push = answer = iter(())
    while not stop.is_set() and not connection.closed.is_set():
        frame = next(answer, None)
        if frame is None:
            try:
                payload = inbox.get_nowait()
            except Empty:
                payload = None
            if payload is not None:
                answer = _reply(reports, payload)
                frame = next(answer, None)
        if frame is None:
            frame = next(push, None)
            if frame is None:
                report = reports.next_push()
                if report is not None:
                    push = reports.frames('push', report)
                    frame = next(push, None)
        if frame is not None:
            connection.send_corpus(frame)
        stop.wait(WRITE_INTERVAL if frame is not None else 1)


def share_light_corpus(finder, reports, stop):
    """The miner sends without requesting lists or waiting for their receipt."""
    _lower_thread_priority()
    while not stop.is_set():
        endpoint = finder.corpus_peer()
        if endpoint is None:
            stop.wait(5)
            continue
        inbox = Queue(maxsize=8)
        connection = None
        try:
            connection = PeerConnection(*endpoint, corpus_inbox=inbox)
            _share_connection(connection, inbox, reports, stop)
        except OSError:
            pass
        finally:
            if connection is not None:
                connection.close()
        stop.wait(CONNECTION_RETRY_SECONDS)
