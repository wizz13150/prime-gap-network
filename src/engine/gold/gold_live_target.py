"""The live Gold target, Core gold_live_target.h bit for bit: integers only, no chain and no clock.

steps: newest first, contiguous; each is (time of its parent, its time, audited tickets it settles, target_q16 its
Gold proves). The newest is block A: the last block of the branch dated before the ticket started.
"""

GRID, WINDOW, NET_AFTER, NET_TENTH = 600, 3600, 1800, 60
SLICES = (32, 16, 8, 4, 2, 1)  # the last ten minutes first
GAPS, TICKETS = 15400, 2557    # Robert's count at merit 25
REFERENCE = 2500               # merit 25, in hundredths
_Q, _P = 64, 120
_ROOT = 1344133725530590546898625815436336401  # floor((61/20)^(1/100) x 2^120)

_table = [1 << _P]
for _ in range(99):
    _table.append((_table[-1] * _ROOT) >> _P)


def power(k):
    """(61 / 20)^(k / 100) in Q120."""
    return _table[k % 100] * 61 ** (k // 100) // 20 ** (k // 100)


def tenths(steps, minimum, maximum):
    if not steps or steps[0][1] < GRID:
        return minimum
    end = steps[0][1] // GRID * GRID
    tickets = known = proved = 0
    for since, until, count, target_q16 in steps:
        since = min(since, until - 1)
        for i, weight in enumerate(SLICES):
            part = min(until, end - i * GRID) - max(since, end - (i + 1) * GRID)
            if part > 0:
                tickets += (count << _Q) * weight * part // (until - since)
                known += weight * part
        if end - WINDOW < until <= end:
            merit = (target_q16 * 100 + 32768) // 65536
            proved += power(merit - REFERENCE) >> (_P - _Q) if merit > REFERENCE else 1 << _Q
    declared = tickets * GAPS * GRID // (TICKETS * known) if known else 0
    rate = max(declared, proved // (2 * WINDOW // GRID)) << (_P - _Q)
    low, high = minimum, maximum
    while low < high:
        middle = low + (high - low + 1) // 2
        if power(middle * 10 - REFERENCE - 5) <= rate:
            low = middle
        else:
            high = middle - 1
    return low


def relief(waited):
    return min((waited - NET_AFTER) // NET_TENTH, 1 << 20) if waited > NET_AFTER else 0


def quote(steps, start, newest, minimum_q16, maximum_q16):
    """target_q16 of a ticket that started at `start` on top of the newest step; None outside the policy."""
    minimum, maximum = (minimum_q16 * 10 + 65535) // 65536, maximum_q16 * 10 // 65536
    if minimum <= REFERENCE // 10 or maximum < minimum:
        return None
    merit = tenths(steps, minimum, maximum)
    if newest and steps:
        merit = max(minimum, merit - relief(start - steps[0][1]))
    return min(maximum_q16, (merit * 65536 + 9) // 10)
