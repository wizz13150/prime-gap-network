"""Mandatory production check. Test the supplied source even when it predates the bench."""
import importlib.abc
import importlib.util
import os
from pathlib import Path
import sys
import unittest


def pin_one_cpu():
    if sys.platform == "win32":
        import ctypes as c
        api = c.WinDLL("kernel32", use_last_error=True)
        mask, system = c.c_size_t(), c.c_size_t()
        if not api.GetProcessAffinityMask(c.c_void_p(-1), c.byref(mask), c.byref(system)):
            raise c.WinError(c.get_last_error())
        if not api.SetProcessAffinityMask(c.c_void_p(-1), c.c_size_t(mask.value & -mask.value)):
            raise c.WinError(c.get_last_error())
    elif hasattr(os, "sched_getaffinity"):
        os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})


class Candidate(importlib.abc.MetaPathFinder):
    """Existing fixtures add their own tree to sys.path. Never mix that engine with the candidate."""
    def __init__(self, source):
        harness = Path(__file__).resolve().parents[1]
        self.files = {}
        for folder in ("src/engine/gold", "src/engine/runtime_host", "src/protocol",
                       "src/engine/cpu_auditor/shared_service", "src/engine/shared_composite"):
            for root in (source, harness):
                for path in (root/folder).glob("*.py"):
                    if path.stem != "__init__":
                        self.files.setdefault(path.stem, source/folder/path.name)

    def find_spec(self, fullname, path=None, target=None):
        if fullname in self.files:
            filename = self.files[fullname]
            if not filename.is_file():
                raise ImportError(f"Source candidate absente — {filename}")
            return importlib.util.spec_from_file_location(fullname, filename)


def main():
    pin_one_cpu()
    root = Path(sys.argv[1]).resolve(strict=True)
    tests = Path(__file__).resolve().parent
    sys.path[:0] = [str(tests), str(Path.cwd()/"deps14")]
    source = Candidate(root)
    sys.meta_path.insert(0, source)
    print(f"M19 · Cycle de production · {root}", flush=True)
    cycle = "test_gold_production_cycle.ProductionCycle.test_expired_reports_then_gold_child_and_two_audits"
    names = [cycle] if sys.argv[2:] == ["--cycle-production"] else [
        "test_gold_production_cycle", "test_gr_initial_recovery", "test_gr_placed_peer",
        "test_gr_ordinary_receipt", "test_gr_page", "test_gr_perte_accuse",
        "test_production_reservation_history",
        "test_compact_gold_expired_rebind", "test_expired_self_reports", "test_settled_draw",
        "test_placed_draw", "test_placed_draw_race", "test_ticket60_coverage", "test_h22_archived_places",
        "test_h22_report_dialogue", "test_ticket_h22_relay", "test_h22_late_neighbour",
        "test_h22_restart", "test_h22_gap", "test_ack_ordinary", "test_gr_signed_late",
        "test_light_miner_door_client", "test_audit_cold", "test_open_audit_rotation",
        "test_opening_resume_priority", "test_open_audit_recovery", "test_relay_open_audits",
        "test_signed_opening_priority", "test_signed_opening_restart", "test_signed_opening_branches",
        "test_returning_opening_preview", "test_returning_answer_draw",
        "test_d40_reprise", "test_last_opening_peer", "test_ad0_wait_after_progress",
        "test_opening_retry", "test_gateway_clean_exit", "test_opening_locked_restart",
        "test_gateway_warning_bounds", "test_incident_20261211_C22", "test_gold_recovery_preview",
        "test_request_id_never_reissued.ReportSetAside",
        "test_r110a_interruption",
        "test_rosette_late", "test_rosette_budget", "test_dispatch_recovery", "test_reservation_dispatch",
        "test_pillar_registry_probe", "test_regular_audit_priority",
        "test_lab_audit_unavailable", "test_lab_audit_reopen",
    ]
    loader = unittest.TestLoader()
    suite = loader.loadTestsFromNames(names)
    if loader.errors:
        print("\n".join(loader.errors), file=sys.stderr)
        return 1
    # A renamed, skipped or missing cycle must not turn a candidate green.
    def ids(test):
        if isinstance(test, unittest.TestSuite):
            for item in test:
                yield from ids(item)
        else:
            yield test.id()

    required = {cycle}
    if names != [cycle]:
        required.update({
            "test_gr_perte_accuse.LostStageReply.test_control_1354",
            "test_gr_perte_accuse.LostStageReply.test_1354_drop_after_stored",
            "test_gr_perte_accuse.LostStageReply.test_1479_drop_at_e_minus_one",
            "test_gr_perte_accuse.LostStageReply.test_1354_peer_via_merkle",
            "test_gr_perte_accuse.LostStageReply.test_1479_ends_at_e",
            "test_gr_perte_accuse.LostStageReply.test_second_drop_before_a_new_restart",
            "test_gr_perte_accuse.LostStageReply.test_e_crossed_inside_certification",
            "test_gr_perte_accuse.LostStageReply.test_legacy_marker_absent_but_signed_inclusion",
            "test_gr_perte_accuse.LostStageReply.test_legacy_marker_and_signed_inclusion_both_absent",
            "test_gr_perte_accuse.LostStageReply.test_no_retry_with_a_different_generation",
            "test_gr_perte_accuse.LostStageReply.test_new_draw_during_certification_never_reuses_placed_range",
            "test_gr_initial_recovery.FirstClaim.test_1354_interrupted_first_claim_is_recovered_from_the_journal",
            "test_gr_initial_recovery.FirstClaim.test_batch_prepared_before_e_does_not_authorize_a_new_quote_at_e",
            "test_gr_placed_peer.Pair.test_automatic_late_delivery_on_same_head",
            "test_gr_ordinary_receipt.OrdinarySettlement.test_1354_ordinary",
            "test_gr_ordinary_receipt.OrdinarySettlement.test_1479_ordinary",
            "test_gr_page.Review.test_direct_and_ordinary_first_claimed_second_recovers_same_head",
            "test_regular_audit_priority.RegularAuditPriority.test_slow_second_lane_receives_second_regular_audit",
            "test_regular_audit_priority.RegularAuditPriority.test_slow_distinct_lab_actor_receives_second_regular_audit",
            "test_regular_audit_priority.RegularAuditPriority.test_two_recovered_cycles_with_opposite_vacancies_must_not_wait_for_each_other",
            "test_lab_audit_unavailable.LabAuditAvailability.test_denied_permission_is_not_an_empty_pool_and_can_recover",
            "test_lab_audit_reopen.ReopenedLabAudit.test_partial_reopening_does_not_make_both_regular_lanes_defer",
            "test_placed_draw.Selection9.test_whole_batch_light_and_local_before_expiry",
            "test_placed_draw_race.Proposal.test_delivery_of_slice_during_signature",
            "test_ticket60_coverage.Cover.test_real_trim_after_relay_without_local_report",
            "test_ticket60_coverage.Cover.test_rebuild_uses_the_retained_packet_after_upgrade_or_rollback",
            "test_ticket60_coverage.Cover.test_temporary_core_error_is_not_a_permission_to_redraw",
            "test_ticket60_coverage.Cover.test_return_of_placed_branch_during_signature_cannot_leave_a_new_lease",
            "test_ticket60_coverage.Cover.test_writer_contention_requires_fresh_head_for_local_and_light",
            "test_h22_archived_places.LostPlaces.test_before_retiring_a_complete_legacy_cohort",
            "test_h22_archived_places.LostPlaces.test_incomplete_observation_defers_only_this_cohort_for_one_draw",
            "test_h22_archived_places.LostPlaces.test_archived_observation_gap_cannot_reissue_on_restart",
            "test_h22_archived_places.LostPlaces.test_incomplete_coinbase_never_caches_an_absent_root",
            "test_h22_archived_places.LostPlaces.test_restart_after_expiry_restores_paths_and_no_lease",
            "test_h22_archived_places.LostPlaces.test_candidate_on_the_losing_branch_cannot_mask_the_winning_root",
            "test_h22_archived_places.LostPlaces.test_owner_can_open_before_any_new_draw_without_writing_a_place",
            "test_h22_report_dialogue.ArchiveDialogue.test_returning_owner_opens_all_three_and_two_answers_each_reach_the_witness",
            "test_ticket_h22_relay.Provenance.test_exact_packet_on_normal_relay_after_producer_disappears",
            "test_ticket_h22_relay.Provenance.test_no_proof_without_complete_matching_reports",
            "test_h22_late_neighbour.LateNeighbour.test_h23_after_one_header_failure",
            "test_h22_restart.Restart.test_new_neighbour_after_h23_restart",
            "test_h22_restart.Restart.test_canonical_reorg_and_return",
            "test_h22_restart.Restart.test_dense_history_stops_and_does_not_read_old_block_bodies",
            "test_ack_ordinary.Ordinary.test_before_E",
            "test_ack_ordinary.Ordinary.test_after_E",
            "test_last_opening_peer.LastOpeningPeer.test_idle_writer",
            "test_last_opening_peer.LastOpeningPeer.test_writer_holding_reserved_lock",
            "test_last_opening_peer.LastOpeningPeer.test_writer_holding_exclusive_lock",
            "test_last_opening_peer.LastOpeningPeer.test_locked_receiver_does_not_ack_local_owner_before_rechecking",
            "test_last_opening_peer.LastOpeningPeer.test_locked_receiver_keeps_preferred_prior_opening",
            "test_ad0_wait_after_progress.WaitingAfterProgress.test_same_refusal_is_announced_once_per_wait_after_real_progress",
            "test_d40_reprise.D40Caller.test_partial_second_slot_allows_search_then_reuses_only_complete_first_slot",
            "test_returning_opening_preview.TestReturningOpeningPreview.test_returning_archive_retries_without_a_new_block",
            "test_returning_opening_preview.TestReturningOpeningPreview.test_relocked_archive_retry_is_nonblocking_and_keeps_the_exact_key",
            "test_returning_opening_preview.TestReturningOpeningPreview.test_persistent_failure_waits_after_one_retry_and_other_draw_keeps_working",
            "test_returning_answer_draw.TestReturningAnswer.test_returning_answer_gets_one_same_head_retry",
            "test_request_id_never_reissued.ReportSetAside.test_expiry_behind_a_slow_cursor_does_not_file_the_same_aside_again",
            "test_request_id_never_reissued.ReportSetAside.test_plan_change_does_not_claim_that_the_hour_has_passed",
            "test_request_id_never_reissued.ReportSetAside.test_report_set_aside_is_filed_only_after_its_hour",
            "test_r110a_interruption.InterruptedPages.test_restart_after_every_failed_second_page",
            "test_returning_answer_draw.TestReturningAnswer.test_persistent_draw_waits_for_another_head",
            "test_gr_signed_late.LegacyAtSameHeight.test_1354_same_head",
            "test_gr_signed_late.LegacyAtSameHeight.test_1479_same_head",
            "test_gr_signed_late.LegacyAtSameHeight.test_first_proof_near_deadline",
            "test_gr_signed_late.LegacyAtSameHeight.test_merkle_never_authorizes_a_claim_and_only_settlement_checked_at_expiry",
            "test_h22_gap.Gap.test_skip",
            "test_h22_gap.Gap.test_missed_body",
            "test_h22_gap.BusyHistory.test_busy_history_does_not_suspend_verified_tip",
            "test_h22_late_neighbour.LateNeighbour.test_suspend_then_recover_or_detach_without_lending_the_packet",
            "test_signed_opening_priority.SignedOpeningPriority.test_completed_subject_at_real_capacity_replays_before_unanswered_ones",
            "test_signed_opening_restart.SignedOpeningRestart.test_owner_service_crash_before_any_relay_does_not_require_miner_resigning",
            "test_signed_opening_branches.SignedOpeningBranches.test_sixth_branch_admits_a_fresh_opening_and_returns_to_evicted_signed_pair",
            "test_opening_retry.OpeningRetry.test_owner_can_leave_before_first_step_even_with_another_writer",
            "test_opening_retry.OpeningRetry.test_pending_delivery_rechecks_branch_before_recovering_place",
            "test_gateway_clean_exit.GatewayCleanExit.test_gateway_exits_even_with_a_daemon_holding_the_log_lock",
            "test_gateway_warning_bounds.StalledExit.test_real_worker_exit_codes",
            "test_opening_locked_restart.LockedOpeningRestart.test_long_lock_probes_once_per_turn_and_recovers_without_waiting_for_a_block",
            "test_opening_locked_restart.LockedOpeningRestart.test_writer_after_first_of_two_archived_draws_replays_the_same_page",
            "test_incident_20261211_C22.SignedReservation.test_a_lagging_peer_cannot_spend_or_replace_the_live_signed_reservation",
            "test_incident_20261211_C22.QuotedHead.test_recheck_crossing_e_does_not_send_a_late_report",
            "test_rosette_late.Reorg.test_reorg_only_the_rosette_block",
            "test_rosette_budget.ReadyReceipt.test_full_batch_makes_room_for_the_ready_receipt",
            "test_dispatch_recovery.DispatchRecovery.test_light_replay_cannot_submit_after_its_signed_hour",
            "test_reservation_dispatch.Dispatch.test_return_to_door_holding_finished_ticket_does_not_block_next_one",
            "test_pillar_registry_probe.RegistryWindow.test_136_window_and_two_later_incidents_from_h503",
            "test_pillar_registry_probe.RegistryWindow.test_incomplete_report_is_not_green_even_without_a_receipt",
            "test_pillar_registry_probe.RegistryWindow.test_ordinary_audit_of_identical_report_does_not_cover_the_gold",
        })
    missing = required.difference(ids(suite))
    if missing:
        raise RuntimeError(f"Scénarios de production introuvables — {sorted(missing)}")
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    for name in ("compact_audit_worker", "compact_gold_batches", "light_ticket_cycle",
                 "light_work_client", "planned_gold_settlement", "relay_open_audits",
                 "relay_self_reservations", "self_reservations", "merit_policy"):
        if name not in sys.modules or Path(sys.modules[name].__file__).resolve() != source.files[name].resolve():
            raise RuntimeError(f"Mélange de versions du moteur — {name}")
    return int(not result.wasSuccessful() or not result.testsRun or bool(result.skipped or result.expectedFailures))


if __name__ == "__main__":
    sys.exit(main())
