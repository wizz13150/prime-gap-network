"""F25 — the same miner with no chain timestamp seen by two different clients."""
from functools import lru_cache
import unittest
from incident_gold_probe import native, probe


@lru_cache(maxsize=1)
def readings():
    source = (native.TESTS / "incident_social_card.cpp").read_text(encoding="utf-8")
    headers = [native.ROOT / "src" / name for name in (
        "social/social_leaderboard.h", "social/social_data.h", "social/social_chain_cards.h",
        "social/social_timeline.h", "ui/social_chat_list.h", "ui/social_message_delegate.h")]
    return probe("incident_social_card", source, headers)


class F25(unittest.TestCase):
    def setUp(self):
        data = readings()
        self.assertEqual(data["chainDated"][0], 1000)
        self.observed = [data[k] for k in ("observed2030", "observed2100")]

    def test_heure_locale_sans_indication_de_provenance(self):
        for timestamp, local_label in self.observed:
            self.assertTrue(timestamp == -1 or local_label,
                            f"F25 · heure locale présentée comme celle du premier travail {self.observed}")

    def test_decoded_block_and_real_dates_reach_the_chat_card(self):
        data = readings()
        self.assertEqual(data["block"], (1, 1, 1, 1))
        self.assertEqual(data["missing"], (1, 1))
        self.assertEqual(data["dated"], (1, 1, 1))
