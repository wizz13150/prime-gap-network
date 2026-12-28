"""Read-only WDDM engine frequency on the Intel adapter."""

import ctypes as ct
import os
import statistics
import threading
import time
from typing import NamedTuple


# Native layouts from Windows SDK 10.0.26100.0, d3dkmthk.h and d3dkmdt.h.
u32 = ct.c_uint32
u64 = ct.c_uint64
_NODE_METADATA = 25
_PHYSICAL_DEVICE_IDS = 31
_NODE_PERF_DATA = 61
_PROCESS_NODE_STATS = 6
_INVALID_PARAMETER = 0xC000000D
_UNSUPPORTED = {0xC0000002, 0xC0000010, 0xC00000BB}
_PROCESS_STATS_UNAVAILABLE = _UNSUPPORTED | {_INVALID_PARAMETER, 0xC0000008, 0xC0000022}
_ENGINE_TYPES = ("other", "3D", "video decode", "video encode", "video processing",
                 "scene assembly", "copy", "overlay", "crypto", "video codec")


class _Adapter(ct.Structure):
    _fields_ = [("handle", u32), ("luid_low", u32), ("luid_high", ct.c_int32),
                ("source_count", u32), ("precise_regions", ct.c_int32)]


class _Enumeration(ct.Structure):
    _fields_ = [("count", u32), ("adapters", ct.POINTER(_Adapter))]


class _DeviceIDs(ct.Structure):
    _fields_ = [("physical_index", u32), ("vendor_id", u32), ("device_id", u32),
                ("subvendor_id", u32), ("subsystem_id", u32), ("revision_id", u32), ("bus_type", u32)]


class _Metadata(ct.Structure):
    _fields_ = [("node_and_adapter", u32), ("engine_type", ct.c_int32),
                ("name", ct.c_uint16 * 32), ("flags", u32),
                ("gpu_mmu", ct.c_uint8), ("io_mmu", ct.c_uint8)]


class _NodeFrequency(ct.Structure):
    _fields_ = [("node_ordinal", u32), ("physical_index", u32), ("frequency_hz", u64),
                ("max_hz", u64), ("max_overclock_hz", u64), ("voltage", u32),
                ("max_voltage", u32), ("max_overclock_voltage", u32), ("max_transition_latency", u64)]


class _AdapterCounts(ct.Structure):
    _fields_ = [("segments", u32), ("nodes", u32)]


class _StatisticsResult(ct.Union):
    _fields_ = [("adapter_counts", _AdapterCounts), ("running_time", ct.c_int64)]


class _Statistics(ct.Structure):
    # D3DKMT_QUERYSTATISTICS x64 result at 0x18 and input union at 0x320.
    _fields_ = [("kind", ct.c_int32), ("luid_low", u32), ("luid_high", ct.c_int32),
                ("process", ct.c_void_p), ("result", _StatisticsResult),
                ("unused", ct.c_uint8 * (0x320 - 32)), ("node_ordinal", u32)]


class _Query(ct.Structure):
    _fields_ = [("handle", u32), ("kind", ct.c_int32), ("data", ct.c_void_p), ("size", u32)]


class _CloseAdapter(ct.Structure):
    _fields_ = [("handle", u32)]


class FrequencyStats(NamedTuple):
    count: int
    median_mhz: float
    minimum_mhz: float
    maximum_mhz: float


class _Node(NamedTuple):
    ordinal: int
    kind: str
    name: str


def active_node_deltas(before, after):
    """Return positive WDDM RunningTime deltas for two complete snapshots."""
    if before is None or after is None or before.keys() != after.keys():
        return None
    deltas = {node: after[node] - time_before for node, time_before in before.items()}
    if any(delta < 0 for delta in deltas.values()):
        return None
    return {node: delta for node, delta in deltas.items() if delta > 0}


def _function(library, name, argument):
    function = getattr(library, name)
    function.argtypes = [ct.POINTER(argument)]
    function.restype = u32  # Keep the NTSTATUS bit pattern.
    return function


class FrequencySampler:
    """Poll a selected Intel engine during a benchmark using Gdi32."""

    def __init__(self, interval=0.005, engine_ordinal=None):
        if engine_ordinal is not None and (type(engine_ordinal) is not int or not 0 <= engine_ordinal < 65536):
            raise ValueError("WDDM engine ordinal must be an integer between 0 and 65535")
        self.interval = interval
        self.diagnostic = None
        self.driver_error = False
        self.engine_kind = None
        self.engine_ordinal = None
        self.engine_name = None
        self.node_diagnostic = None
        self.process_diagnostic = None
        self._requested_engine = engine_ordinal
        self._node_count = None
        self._adapter = None
        self._adapters = []
        self._thread = None
        self._stop = threading.Event()
        self._samples = []

    def __enter__(self):
        if os.name != "nt" or ct.sizeof(ct.c_void_p) != 8:
            self.diagnostic = "WDDM frequency sampling requires 64-bit Windows"
            return self
        try:
            library = ct.WinDLL("gdi32.dll", winmode=0x800)  # LOAD_LIBRARY_SEARCH_SYSTEM32
            enumerate_adapters = _function(library, "D3DKMTEnumAdapters2", _Enumeration)
            self._query = _function(library, "D3DKMTQueryAdapterInfo", _Query)
            self._statistics = _function(library, "D3DKMTQueryStatistics", _Statistics)
            self._close = _function(library, "D3DKMTCloseAdapter", _CloseAdapter)
        except (AttributeError, OSError) as error:
            self.diagnostic = str(error)
            return self

        enumeration = _Enumeration()
        status = enumerate_adapters(ct.byref(enumeration))
        if status:
            self._error("D3DKMTEnumAdapters2", status)
            return self
        adapters = (_Adapter * enumeration.count)()
        enumeration.adapters = adapters
        status = enumerate_adapters(ct.byref(enumeration))
        if status:
            self._error("D3DKMTEnumAdapters2", status)
            return self
        self._adapters = [entry.handle for entry in adapters[:enumeration.count]]

        intel = []
        for adapter in adapters[:enumeration.count]:
            ids = _DeviceIDs()
            status = self._read(adapter.handle, _PHYSICAL_DEVICE_IDS, ids)
            if status in _UNSUPPORTED or status == _INVALID_PARAMETER:
                continue
            if status:
                self._error("D3DKMT_QUERY_DEVICE_IDS", status)
                return self
            if ids.vendor_id == 0x8086:
                intel.append(adapter)
        if len(intel) != 1:
            self.diagnostic = f"Expected one Intel WDDM adapter, found {len(intel)}"
            return self

        self._adapter = intel[0]
        node = self._select_engine(self._adapter)
        if node is not None:
            self.engine_kind, self.engine_ordinal, self.engine_name = node.kind, node.ordinal, node.name
            self._thread = threading.Thread(target=self._sample, args=(self._adapter.handle, node.ordinal), daemon=True)
            self._thread.start()
        return self

    def _select_engine(self, adapter):
        nodes = []
        status = 0
        for ordinal in range(64):
            metadata = _Metadata(node_and_adapter=ordinal)
            status = self._read(adapter.handle, _NODE_METADATA, metadata)
            if status == _INVALID_PARAMETER or status in _UNSUPPORTED:
                break
            if status:
                self._error("D3DKMT_NODEMETADATA", status)
                return None
            name = bytes(metadata.name).decode("utf-16-le", errors="replace").split("\0", 1)[0].strip()
            engine_type = metadata.engine_type
            kind = _ENGINE_TYPES[engine_type] if 0 <= engine_type < len(_ENGINE_TYPES) else f"type {engine_type}"
            if kind == "other" and "compute" in name.casefold():
                kind = "compute"
            nodes.append(_Node(ordinal, kind, name))

        if status == _INVALID_PARAMETER and nodes:
            self._node_count = len(nodes)
        if not nodes:
            self.node_diagnostic = f"No engine metadata (NTSTATUS 0x{status:08x})"
            count = self._count_nodes()
            if count is None:
                return None
            self.node_diagnostic += f", adapter reports {count} nodes"

        if nodes:
            labels = [f"{node.ordinal}:{node.kind}" + (f"/{node.name}" if node.name else "")
                      for node in nodes[:8]]
            self.node_diagnostic = ", ".join(labels)
            if len(nodes) > len(labels):
                self.node_diagnostic += f", +{len(nodes) - len(labels)} more"
            if status != _INVALID_PARAMETER:
                self.node_diagnostic += f" (incomplete list, NTSTATUS 0x{status:08x})"

        if self._requested_engine is not None:
            count = self._count_nodes()
            if count is None:
                return None
            if not self._requested_engine < count:
                self.diagnostic = f"Engine ordinal {self._requested_engine} is outside the {count} WDDM nodes"
                return None
            self.node_diagnostic += f" (explicit node {self._requested_engine})"
            for node in nodes:
                if node.ordinal == self._requested_engine:
                    return node
            return _Node(self._requested_engine, "explicit unclassified engine", "")
        if not nodes and self._node_count == 1:
            return _Node(0, "unclassified single engine", "")

        for kind in ("compute", "3D"):
            for node in nodes:
                if node.kind == kind:
                    return node
        universal = [node for node in nodes if node.kind == "other" and "universal" in node.name.casefold()]
        if len(universal) == 1:
            node = universal[0]
            return _Node(node.ordinal, "other universal engine", node.name)
        if len(nodes) == 1 and status == _INVALID_PARAMETER and nodes[0].kind == "other":
            node = nodes[0]
            return _Node(node.ordinal, "other single engine", node.name)
        self.diagnostic = f"No unambiguous compute or 3D engine ({self.node_diagnostic})"
        return None

    def _count_nodes(self):
        if self._node_count is None:
            stats = _Statistics(luid_low=self._adapter.luid_low, luid_high=self._adapter.luid_high)
            status = self._statistics(ct.byref(stats))
            if status:
                self._error("D3DKMTQueryStatistics(adapter)", status)
                return None
            self._node_count = stats.result.adapter_counts.nodes
        return self._node_count

    def process_node_times(self, pid=None):
        """Snapshot a benchmark process's raw WDDM counters while it is alive."""
        if pid is not None and (type(pid) is not int or not 0 < pid < 2**32):
            raise ValueError("Process ID must be a positive Windows PID")
        self.process_diagnostic = None
        if self._adapter is None or self._stop.is_set() or self.driver_error:
            self.process_diagnostic = "No active Intel WDDM adapter"
            return None
        count = self._count_nodes()
        if not count:
            self.process_diagnostic = "No WDDM nodes to query"
            return None
        kernel = ct.WinDLL("kernel32.dll", winmode=0x800, use_last_error=True)
        open_process = kernel.OpenProcess
        open_process.argtypes = [u32, ct.c_int32, u32]
        open_process.restype = ct.c_void_p
        close_handle = kernel.CloseHandle
        close_handle.argtypes = [ct.c_void_p]
        close_handle.restype = ct.c_int32
        process = open_process(0x0400, False, os.getpid() if pid is None else pid)  # PROCESS_QUERY_INFORMATION
        if not process:
            self.process_diagnostic = f"OpenProcess failed with Win32 error {ct.get_last_error()}"
            return None
        try:
            counters = {}
            for ordinal in range(count):
                stats = _Statistics(kind=_PROCESS_NODE_STATS, luid_low=self._adapter.luid_low,
                                    luid_high=self._adapter.luid_high, process=process,
                                    node_ordinal=ordinal)
                status = self._statistics(ct.byref(stats))
                if status:
                    self.process_diagnostic = f"D3DKMTQueryStatistics(process node {ordinal}) returned 0x{status:08x}"
                    if status not in _PROCESS_STATS_UNAVAILABLE:
                        self._error("D3DKMTQueryStatistics(process node)", status)
                    return None
                counters[ordinal] = stats.result.running_time
            return counters
        finally:
            close_handle(process)

    def __exit__(self, exc_type, exc_value, traceback):
        self._stop.set()
        if self._thread is not None:
            self._thread.join()
        for handle in self._adapters:
            status = self._close(ct.byref(_CloseAdapter(handle)))
            if status:
                self._error("D3DKMTCloseAdapter", status)
        if not self._samples and self.diagnostic is None:
            self.diagnostic = "D3DKMT did not report a positive engine frequency"

    def _error(self, operation, status):
        driver_error = status not in _UNSUPPORTED
        if self.diagnostic is None or (driver_error and not self.driver_error):
            self.diagnostic = f"{operation} returned NTSTATUS 0x{status:08x}"
        self.driver_error |= driver_error

    def _read(self, handle, kind, data):
        query = _Query(handle, kind, ct.addressof(data), ct.sizeof(data))
        return self._query(ct.byref(query))

    def _sample(self, handle, ordinal):
        while not self._stop.is_set():
            frequency = _NodeFrequency(node_ordinal=ordinal)
            start = time.perf_counter()
            status = self._read(handle, _NODE_PERF_DATA, frequency)
            end = time.perf_counter()
            if status:
                self._error("D3DKMT_NODE_PERFDATA", status)
                return
            if frequency.frequency_hz > 0:
                self._samples.append(((start + end) / 2, frequency.frequency_hz / 1e6))
            self._stop.wait(self.interval)

    def summary(self, start=None, end=None):
        """Return stats for an optional perf_counter() interval, or None."""
        samples = [mhz for timestamp, mhz in self._samples[:]
                   if (start is None or timestamp >= start) and (end is None or timestamp <= end)]
        if samples:
            return FrequencyStats(len(samples), statistics.median(samples), min(samples), max(samples))
        return None
