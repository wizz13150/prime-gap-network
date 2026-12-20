"""Two real relay senders and one recipient, with in-memory Core transport."""
import unittest
import test_work_relay as fx


class Rejoin(unittest.TestCase):
    def test_delivery_preference_is_per_request_and_reversible(self):
        sim=fx.Sim([1,2,3],[(1,2),(1,3)])
        receiver=sim.relays[1]
        first=receiver._peer(2)
        # Replay the prior empty answers through the actual settlement path.
        for i in range(fx.work_relay.MISS_LIMIT):
            payload=fx.signed(str(i).encode())
            fx.answered(receiver,2,{fx.piece_id("audit",payload):len(payload)})
        receiver.clock=sim.clock
        key,=sim.publish(2,1)
        self.assertEqual(sim.publish(3,1),[key])
        asks=[]
        def capture(src,dst,frame):
            if src==1 and frame["t"]=="get":
                asks.append(dst)
            return src==2 and dst==1 and frame["t"]=="data"
        sim.net.drop=capture
        sim.run_until(lambda:receiver.has(key),dt=.1)
        self.assertEqual(asks,[3])
        self.assertEqual(sim.net.data_sent[3,1,key],1)
        self.assertFalse(first.strikes)
        sim.clock.t+=fx.work_relay.STRIKE_WINDOW+1
        sim.net.drop=None
        second,=sim.publish(2,1,prefix=b'ready')
        sim.run_until(lambda:receiver.has(second),dt=.1)
        self.assertEqual(sim.net.data_sent[2,1,second],1)

    def test_silent_sender_then_delivery_by_second_then_first_returns(self):
        sim=fx.Sim([1,2,3],[(1,2),(1,3)])
        key,=sim.publish(2,1)
        events=[]
        def record(src,dst,frame):
            kind=frame['t']
            if kind in ('inv','get','data'):
                events.append((src,dst,kind))
            return src==2 and dst==1 and kind=='data'
        sim.net.drop=record
        sim.run_until(lambda:(2,1,'data') in events)
        self.assertFalse(sim.relays[1].has(key))
        self.assertEqual(sim.publish(3,1),[key])
        sim.run_until(lambda:sim.relays[1].has(key),dt=.1)
        self.assertIn((3,1,'inv'),events)
        self.assertIn((1,3,'get'),events)
        self.assertIn((3,1,'data'),events)
        self.assertEqual(list(sim.arrivals[1]),[key])
        self.assertFalse(sim.relays[1]._peers[2].strikes)
        sim.net.drop=None
        other,=sim.publish(2,1,prefix=b'return')
        sim.run_until(lambda:sim.relays[1].has(other),dt=.1)
        self.assertEqual(sim.net.data_sent[2,1,other],1)
        self.assertCountEqual(sim.arrivals[1],[key,other])
