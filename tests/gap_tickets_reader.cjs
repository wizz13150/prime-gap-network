// Reads the packets of channels "gap-tickets" and "gap-tickets-own" (src/science/gap_counts.h), as a page of the Lens has to:
// this is the code to copy into the page that will draw them. It needs nothing but a browser.
//
//   const tickets = gapTickets(() => lensSend("gap-tickets"));    then hand it every packet of both channels
//   tickets.receive(packet)      true when a whole state is in: draw then
//   tickets.list                 [{number, start, owner, own, sizes: [gap, count, gap, count…]}], in the order of the number line
//   tickets.audited(from, to)    how many audited tickets there are from one number to another, both included
//   tickets.total                {gaps, counted, audited, off_grid} of the whole project
//   tickets.own                  {audited, counted, gaps} of this person on every computer, or null as long as nobody knows
function gapTickets(ask) {
  let held = new Map(), parts = [], generation = 0, runs = [], mine = null;
  const within = (pairs, from, to) => { let n = 0; for (let i = 0; i < pairs.length; i += 2) n += Math.max(0, Math.min(to, pairs[i] + pairs[i + 1] - 1) - Math.max(from, pairs[i]) + 1); return n; };
  const has = (pairs, n) => n > 0 && within(pairs, n, n) === 1;
  const unpack = packet => {
    const bytes = Uint8Array.from(atob(packet.data), c => c.charCodeAt(0)), origin = BigInt(packet.origin || 0), width = BigInt(packet.width || 0);
    let at = 0, last = 0;
    const whole = () => { let value = 0, unit = 1, byte; do { if (at >= bytes.length) throw Error("cut short"); byte = bytes[at++]; value += (byte & 127) * unit; unit *= 128; } while (byte & 128); return value; };
    const out = [];
    while (at < bytes.length) {
      let number, start;
      if (whole()) { number = whole(); const size = whole(); start = String.fromCharCode(...bytes.subarray(at, at += size)); }
      else { number = last += whole(); start = String(origin + BigInt(number - 1) * width); }
      const owner = packet.owners[whole()], sizes = [];
      if (owner === undefined) throw Error("unknown owner");
      for (let n = whole(), size = 0; n > 0; n--) { size += 2 * whole(); sizes.push(size, whole()); }
      out.push({number, start, owner, sizes});
    }
    return out;
  };
  const mark = me => { for (const ticket of me.list) ticket.own = !!mine && has(mine, ticket.number); };
  return {
    list: [], total: null, own: null,
    audited: (from, to) => within(runs, from, to),
    receive(packet) {
      if (packet.channel === "gap-tickets-own") {
        mine = packet.status === "ready" ? packet.runs : null;
        this.own = mine && {audited: packet.audited, counted: packet.counted, gaps: packet.gaps};
        mark(this);
        return !!this.total;
      }
      if (packet.channel !== "gap-tickets" || packet.status !== "ready" || packet.generation < generation) return false;
      if (packet.generation > generation) { generation = packet.generation; parts = []; }
      parts[packet.page] = packet;
      if (parts.filter(Boolean).length < packet.pages) return false;
      const next = packet.reset ? new Map() : new Map(held);
      let good = true;
      try { for (const part of parts) for (const ticket of unpack(part)) next.set(ticket.start, ticket); } catch { good = false; }
      parts = [];
      let gaps = 0;
      for (const {sizes} of next.values()) for (let i = 1; i < sizes.length; i += 2) gaps += sizes[i];
      // The totals come with every state. When they disagree, everything is asked again; a whole state that disagrees is not drawn.
      if (!good || next.size !== packet.counted || gaps !== packet.gaps) { if (!packet.reset) ask?.(); return false; }
      held = next;
      runs = packet.runs;
      this.list = [...held.values()].sort((a, b) => a.start.length - b.start.length || (a.start < b.start ? -1 : 1));
      this.total = {gaps, counted: packet.counted, audited: packet.audited, off_grid: packet.off_grid};
      mark(this);
      return true;
    }
  };
}
if (typeof module !== "undefined") module.exports = {gapTickets};
