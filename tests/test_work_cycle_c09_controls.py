"""C09, WIZZ 18:48–19:00. Controlled counterfactuals, not an attribution.

The register records the gap only. There is no sampled process/head/control
trace for the historical pause. Inject a moving branch and separately a GPU
OFF or an engine exit in the same position of a synthetic search.
"""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import tempfile
import threading
import unittest
from unittest.mock import patch

from horizon_gpu_queue import ResidentGpuQueue
from horizon_mining_flow import MiningFlow
from horizon_network_worker import NetworkWorker
from planned_work_gateway import HeadChanged
from test_chain_claims_pages import Gateway, HEAD


class EndOfSample(Exception):
    pass


class InterruptedSearch(unittest.TestCase):
    def replay(self, cause):
        worker = NetworkWorker.__new__(NetworkWorker)
        worker.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        worker.running = threading.Event()
        worker.running.set()
        worker.quitting = threading.Event()
        worker.pause_acknowledged = threading.Event()
        worker.output_lock = threading.Lock()
        ticket = {"ticket_id":"ab"*32,"start":"100","end":"200"}
        worker.current = ticket
        flow = MiningFlow.__new__(MiningFlow)
        flow.worker = worker
        marks, failed, attempts, finished = [], [], [], []
        worker.release_device = lambda: marks.append("release")
        worker.progress = lambda event: marks.append(event["phase"])

        def control(action):
            def lines():
                yield json.dumps({"action":action})+"\n"
                # Avoid EOF, which means a different event, controller loss.
                raise EndOfSample
            with patch("sys.stdin",lines()), self.assertRaises(EndOfSample):
                worker.controls()
            self.assertEqual(json.loads((worker.root/"last-control.json").read_bytes())["action"],action)
            marks.append(action)

        def advance_head():
            # A read against a moving head must be retried. The GPU still
            # has its independent local work until the explicit interruption.
            gateway = Gateway(0,0)
            call = gateway._call
            def moved(method,args):
                result = call(method,args)
                result["state"]["bestblockhash"] = "ee"*32
                return result
            with patch.object(gateway,"_call",moved), self.assertRaises(HeadChanged):
                gateway.work_view(dict(kind="tickets",offset=0,limit=1,head_hash=HEAD))
            marks.append("changed")

        class Device:
            def run_ticket(self, current, limit):
                attempts.append((current,limit))
                if len(attempts)==1:
                    marks.append(10)
                    advance_head()
                    marks.append(20)
                    if cause=="pause":
                        control("pause")
                        return {"state":"PAUSED"}
                    if cause=="exit":
                        raise ChildProcessError("fixture engine terminated")
                marks.append(100)
                return dict(state="COMPLETE",ticket_id=current["ticket_id"])

        def paused():
            flow.paused()
            self.assertTrue(worker.pause_acknowledged.is_set())
            self.assertFalse(worker.running.is_set())
            self.assertFalse(future.done())
            self.assertIs(queue.jobs[ticket["ticket_id"]].future, future)
            self.assertEqual((worker.root/"pause.request").exists(), cause=="pause")
            out = io.StringIO()
            with redirect_stdout(out):
                worker.emit(dict(schema="PGN_HORIZON_MINING_VIEW_V1", phase="Searching", speed_rate="1"))
            frame = json.loads(out.getvalue())
            self.assertEqual((frame["phase"],frame["speed_rate"]),("Paused",None))
            control("resume")
            self.assertFalse(worker.pause_acknowledged.is_set())
            self.assertFalse((worker.root/"pause.request").exists())

        def finish(job, result):
            finished.append(job.future)
            worker.quitting.set()

        def failed_job(error):
            marks.append(type(error).__name__)
            failed.append(error)

        def run():
            try:
                queue.run()
            except Exception as exc:
                failed.append(exc)

        queue = ResidentGpuQueue(Device(),worker.running,worker.quitting,
                                 lambda job:None,finish,paused,failed_job)
        worker.request_pause_ack = queue.request_pause_ack
        future = queue.submit(ticket,dict(role="search"),100)
        thread = threading.Thread(target=run, daemon=True)
        thread.start()
        try:
            thread.join(3)
            self.assertFalse(thread.is_alive(),marks)
        finally:
            worker.quitting.set()
            queue.wake()
            thread.join(1)
        self.assertEqual([type(e) for e in failed],[ChildProcessError] if cause=="exit" else [],failed)
        expected = ["pause" if cause=="pause" else "ChildProcessError","release","PAUSED_ACK","resume"]
        self.assertEqual(marks,[10,"changed",20]+(expected if cause else [])+[100])
        self.assertEqual(attempts,[(ticket,100)]*(2 if cause else 1))
        self.assertEqual(finished,[future])
        self.assertEqual(future.result(timeout=0)["ticket_id"],ticket["ticket_id"])

    def test_head_read_interrupted_only(self):
        self.replay(None)

    def test_pause_resume_after_head_change(self):
        self.replay("pause")

    def test_engine_exit_and_requested_resume_after_head_change(self):
        self.replay("exit")
