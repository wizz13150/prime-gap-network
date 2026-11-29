"""Local production of the count commitment and sampled opening for one audit."""

from dataclasses import dataclass, field
from hashlib import sha256
from pathlib import Path
from secrets import randbelow
import subprocess

from report_commitment import decimal, hash_text


CENTILES = 100
SAMPLES = 8
# Order of the BLS12-381 scalar field used by the fixed count setup.
SCALAR_ORDER = 0x73EDA753299D7D483339D80809A1D80553BDA402FFFE5BFEFFFFFFFF00000001


def _run(helper, command, arguments, expected_bytes):
    request = " ".join(map(str, arguments)).encode("ascii") + b"\n"
    result = subprocess.run([str(helper), command], input=request, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, timeout=5, check=True,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    try:
        encoded = result.stdout.strip().decode("ascii")
        wire = bytes.fromhex(encoded)
    except (UnicodeError, ValueError) as error:
        raise ValueError("Invalid native count proof") from error
    if len(wire) != expected_bytes or wire.hex() != encoded:
        raise ValueError("Invalid native count proof length or encoding")
    return wire


@dataclass(frozen=True)
class EarlyGoldCountProof:
    helper: Path
    count_root: str
    _commitment: bytes = field(repr=False)
    _counts: tuple[int, ...] = field(repr=False)
    _blind: str = field(repr=False)

    @classmethod
    def create(cls, helper, counts, *, retained=None):
        values = tuple(decimal(value, (1 << 64) - 1) for value in counts)
        if len(values) != CENTILES:
            raise ValueError("Expected the 100 counts of one completed report")
        if retained is None:
            blind = (randbelow(SCALAR_ORDER - 1) + 1).to_bytes(32, "big").hex()
        else:
            if type(retained) is not dict or retained.keys() != {"blind", "count_root"}:
                raise ValueError("Invalid pending count proof")
            blind = hash_text(retained["blind"])
            if not 0 < int(blind, 16) < SCALAR_ORDER:
                raise ValueError("Invalid pending count proof blinding")
        helper = Path(helper)
        commitment = _run(helper, "commit", (blind, *values), 48)
        root = sha256(commitment).hexdigest()
        if retained is not None and root != hash_text(retained["count_root"]):
            raise ValueError("The retained count proof belongs to another report")
        return cls(helper, root, commitment, values, blind)

    def pending_state(self):
        return {"blind": self._blind, "count_root": self.count_root}

    def open(self, samples):
        indices = tuple(samples)
        if (len(indices) != SAMPLES or any(type(index) is not int or not 0 <= index < CENTILES
                                         for index in indices)
                or len(set(indices)) != SAMPLES):
            raise ValueError("Expected eight distinct audit centiles")
        opening = _run(self.helper, "open", (self._blind, *self._counts, *indices), 161)
        counted = b"".join(self._counts[index].to_bytes(8, "little") for index in indices)
        if opening[0] != 0x4B or opening[1:49] != self._commitment or opening[97:] != counted:
            raise ValueError("The count opening differs from the original report commitment")
        return opening
