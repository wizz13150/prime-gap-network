"""PGN Mark W1, CPU side (study of 9 Dec 2026, section 2.2; plan step 3): the table of fixed CPU slices and their
known answers, shipped as data/benchmark/W1-cpu.json.

Each slice is CPU_SLICE positions wide, centred on a real prime gap found by GPU mining on the network: the largest
gap ("best[0]") of a ticket report of the chain. Its answer is what the shipped CPU controller reports for the
slice through its bounded "probe" command: the counts of retained gaps, the completed positions, and through its
"evidence" command the retained gaps themselves. Two checks from outside the controller: the GPU-found gap must be
among the gaps the CPU retains; and a second fabrication on another machine (--check) must give the same file, byte
for byte. (The number of primality tests is not part of the answer: it differs between machines, 10 Dec 2026, ALEX
25408732 and WIZZ 25406256 on the same slice, with the same gaps.)

  build:  py build_benchmark_workload.py --reports <folder of report.json files> --controller <horizon-cpu-controller>
          --out data/benchmark/W1-cpu.json
  check:  py build_benchmark_workload.py --check data/benchmark/W1-cpu.json --controller <horizon-cpu-controller>

The table never depends on the machine: no timing in it. A workspace of its own is used (never the mining one), in a
temporary folder removed afterwards. Nothing touches the network or the chain.
"""
import argparse, hashlib, json, pathlib, queue, shutil, subprocess, sys, tempfile, threading, time

SCHEMA = "PGN_BENCHMARK_WORKLOAD_CPU_V1"
WORKLOAD = "W1"
CPU_SLICE = 10_000_000_000      # positions per slice: about 3 s on a 10-core laptop (ALEX), 20 s on a 2-core one
SLICES = 64
PROBE_SCHEMA = "PGN_CPU_SHARED68_PROBE_REQUEST_V1"
CHAIN = "27fef3c5"              # reports of the current chain only
LOW, HIGH = 1 << 67, 1 << 68    # the controller's domain


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def table_digest(table):
    body = {k: v for k, v in table.items() if k != "sha256"}
    return hashlib.sha256(canonical(body)).hexdigest()


def choose(reports_dir):
    """64 slices around the largest gap of 64 tickets, in ticket order: deterministic for a given folder."""
    seen, picks = set(), []
    for path in sorted(pathlib.Path(reports_dir).glob(CHAIN + "-*.json")):
        body = json.loads(path.read_text(encoding="utf-8"))["body"]
        if body.get("schema") != "PGN_HORIZON_COMPUTED_REPORT_V1" or not body.get("best"):
            continue
        g = max(body["best"], key=lambda b: (int(b["gap"]), -int(b["lower_prime"])))
        lower, gap = int(g["lower_prime"]), int(g["gap"])
        if int(g["upper_prime"]) - lower != gap:
            raise SystemExit("report %s: gap does not match its primes" % path.name)
        start = lower + gap // 2 - CPU_SLICE // 2
        end = start + CPU_SLICE
        if not (LOW <= start and end <= HIGH) or lower in seen:
            continue
        seen.add(lower)
        picks.append((body["ticket_id"], start, end, lower, gap))
    picks.sort()
    if len(picks) < SLICES:
        raise SystemExit("only %d usable reports of chain %s, %d needed" % (len(picks), CHAIN, SLICES))
    return [dict(start=str(s), end=str(e), anchor=dict(ticket=t, lower_prime=str(l), gap=g))
            for t, s, e, l, g in picks[:SLICES]]


class Controller:
    def __init__(self, program):
        self.workspace = pathlib.Path(tempfile.mkdtemp(prefix="pgn-bench-w1-"))
        self.p = subprocess.Popen([str(program), "--workspace", str(self.workspace), "--piece-positions", "100000000"],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.lines, self.n, self.gen = queue.Queue(), 0, 0
        threading.Thread(target=lambda: [self.lines.put(l) for l in self.p.stdout], daemon=True).start()

    def send(self, action, **fields):
        self.n += 1
        self.p.stdin.write(json.dumps(dict(id=self.n, action=action, **fields)) + "\n")
        self.p.stdin.flush()
        deadline = time.monotonic() + 300
        while time.monotonic() < deadline:
            try:
                v = json.loads(self.lines.get(timeout=1))
            except queue.Empty:
                if self.p.poll() is not None:
                    raise SystemExit("controller exited: " + self.p.stderr.read()[-300:])
                continue
            if v.get("id") == self.n:
                if not v.get("ok"):
                    raise SystemExit("controller refused %s: %s" % (action, v.get("error")))
                return v
        raise SystemExit("no reply to " + action)

    def probe(self, start, end, threads, affinity):
        v = self.send("probe", request=dict(schema=PROBE_SCHEMA, start=start, end=end))
        digest = v["status"]["request_sha256"]
        self.gen += 1
        t0 = time.monotonic()
        self.send("configure", enabled=True, threads=threads, affinity=affinity, generation=self.gen)
        while not self.send("status")["status"].get("result_ready"):
            time.sleep(0.05)
        seconds = time.monotonic() - t0
        r = self.send("result")["result"]
        e = self.send("evidence")["evidence"]
        self.gen += 1
        self.send("pause", generation=self.gen)
        self.send("ack_result", request_sha256=digest)
        return r, e, seconds

    def close(self):
        try:
            self.send("close", drain=True)
        except BaseException:
            pass
        try:
            self.p.stdin.close()
            self.p.wait(timeout=30)
        except BaseException:
            self.p.terminate()
        shutil.rmtree(self.workspace, ignore_errors=True)


def answer(controller, slices):
    c = Controller(controller)
    try:
        inv = c.send("inventory")["inventory"]
        threads = inv["maximum_workers"]
        affinity = inv["available_cpus"][:threads]
        print("CPU %s, %d workers" % (inv.get("cpu_name"), threads), flush=True)
        out = []
        for i, s in enumerate(slices):
            r, e, seconds = c.probe(s["start"], s["end"], threads, affinity)
            if r.get("state") != "PROBE_COMPLETE" or int(r["completed_positions"]) != CPU_SLICE:
                raise SystemExit("slice %d: incomplete probe %s" % (i, r))
            if e.get("request_sha256") != r.get("request_sha256") or e.get("completed_positions") != r["completed_positions"]:
                raise SystemExit("slice %d: the evidence is not the probe's" % i)
            counts = [str(x) for x in r["counts"]]
            gaps = [dict(lower_prime=str(g["lower_prime"]), gap=int(g["gap"])) for g in e.get("best") or []]
            anchor = dict(lower_prime=s["anchor"]["lower_prime"], gap=s["anchor"]["gap"])
            if anchor not in gaps or len(gaps) != min(sum(int(x) for x in counts), 100):
                raise SystemExit("slice %d: the GPU-found gap %s is not among the CPU's %s" % (i, anchor, gaps))
            out.append(dict(s, counts=counts, gaps=gaps))
            print("%2d  %s  counts %s  tests %s  %.2f s" % (i, s["start"], counts, e["candidate_tests"], seconds), flush=True)
        return out
    finally:
        c.close()


def table_of(slices):
    t = dict(schema=SCHEMA, workload=WORKLOAD, chain_reports=CHAIN, slice_positions=str(CPU_SLICE),
             minimum_merit="20.5", probe_schema=PROBE_SCHEMA, slices=slices)
    t["sha256"] = table_digest(t)
    return t


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--controller", required=True)
    a.add_argument("--reports")
    a.add_argument("--out")
    a.add_argument("--check")
    o = a.parse_args()
    if o.check:
        old = json.loads(pathlib.Path(o.check).read_text(encoding="utf-8"))
        if old.get("sha256") != table_digest(old):
            raise SystemExit("the table's sha256 does not match its contents")
        bare = [{k: v for k, v in s.items() if k not in ("counts", "gaps")} for s in old["slices"]]
        new = table_of(answer(o.controller, bare))
        if canonical(new) != canonical(old):
            diff = [(i, sorted(k for k in x if x[k] != y.get(k)))
                    for i, (x, y) in enumerate(zip(new["slices"], old["slices"])) if x != y]
            raise SystemExit("DIFFERENT answers on slices %s" % diff)
        print("SAME TABLE %s" % old["sha256"])
        return
    if not (o.reports and o.out):
        raise SystemExit("--reports and --out are needed to build")
    t = table_of(answer(o.controller, choose(o.reports)))
    out = pathlib.Path(o.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(json.dumps(t, indent=1, sort_keys=True).encode("ascii") + b"\n")
    print("W1 CPU TABLE %s -> %s" % (t["sha256"], out))


if __name__ == "__main__":
    main()
