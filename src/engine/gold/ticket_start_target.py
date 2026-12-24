"""One target for all the gaps of a ticket: the one of the moment its card started (Alex, 24 Dec 2026).

Core owns the rule (ticket_start_target.h) and tells the targets of the last blocks (getpgngoldticketplan); a node passes
them to its miners in its status. Nothing is told before the rule holds: a ticket then keeps the rule of its block."""


def read_ticket_targets(told):
    """((time, target q16), ...), newest block first, or None. A run of blocks with one target is one row."""
    if type(told) is not list or not 0 < len(told) <= 1000:
        return None
    rows = []
    for row in told:
        if type(row) is dict:
            row = row.get("time"), row.get("merit_target_q16")
        if (type(row) not in (list, tuple) or len(row) != 2 or any(type(value) is not int for value in row)
                or row[0] <= 0 or not 3 * 65536 < row[1] <= 64 * 65536):
            return None
        if rows and rows[-1][1] == row[1]:
            rows[-1] = min(rows[-1][0], row[0]), row[1]
        else:
            rows.append(tuple(row))
    return tuple(rows)


def ticket_target(targets, start):
    """The target q16 of a ticket whose card started at this time: the one after the last block not later than it."""
    if not targets:
        return None
    return next((target for time, target in targets if time <= start), targets[-1][1])
