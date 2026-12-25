"""No initial light door. Once a full node is visible use a signed reservation."""
from incident_audits_grants import Grants, f, exp
from light_work_client import WorkServiceUnavailable


class FirstDoor(Grants):
    def test_cold_light_request_then_first_discovered_door(self):
        g = self.gateway(f.OTHER)
        g.window = [1052]
        g.light_door = exp.LightDoor(clock=lambda: exp.ISSUE)
        tickets = exp.LightReservations(None, g.genesis, f.OWNER)
        client = object.__new__(exp.LightWorkClient)
        client.genesis, known = g.genesis, []
        client._gateways, client._preferred = known, None

        def exchange(gateway, route, payload, head, key):
            if not known:
                raise WorkServiceUnavailable("No known full node")
            node, = known
            self.assertEqual(head, node.tip)
            return (node.service.offer(payload) if key == 'offer' else node.service.deposit(payload)), node

        client._door_exchange = exchange
        args = tickets, g.tip, exp.ANCHOR, f.OWNER, lambda msg: exp.sign(f.OWNER, msg), exp.ISSUE
        with self.assertRaises(WorkServiceUnavailable):
            client._door_offer(*args)
        self.assertEqual(tickets.exclusions(exp.ISSUE), [])
        known.append(g)
        piece, door = client._door_offer(*args)
        self.assertIs(door, g)
        self.assertEqual(piece.request, exp.lane_request(g.genesis, exp.ANCHOR, 1052))
        self.assertEqual(piece.owner, f.OWNER)
        self.assertEqual(piece.deadline, exp.ISSUE + exp.HOUR)
        self.stage(g, piece)
