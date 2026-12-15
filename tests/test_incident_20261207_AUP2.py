"""Graceful drain timeouts must not close the only working copy permanently."""
from pathlib import Path
import unittest
from unittest.mock import patch

import test_windows_component_install as windows


class AUP2(unittest.TestCase):
    def test_deadline_then_late_exit_or_cancel(self):
        for cancel in (True, False):
            with self.subTest(cancel=cancel):
                f = windows.WindowsProfileTests()
                f.setUp()
                try:
                    lifecycle = f.lifecycle()
                    try:
                        f.still_closing(lifecycle)
                        if cancel:
                            f.state['pgn_update_shutdown_error'] = 'Closing cancelled'
                        polls = []

                        def exited():
                            polls.append(True)
                            return len(polls) >= 5

                        lifecycle.ui.exited = exited
                        with patch.object(windows.cohort.time, 'sleep'), patch.object(
                                lifecycle, 'launch', return_value=True) as launch:
                            lifecycle.restore_previous(f.fixture.base, Path(f.candidate['cohort']))
                            if cancel:
                                launch.assert_not_called()
                            else:
                                self.assertGreaterEqual(len(polls), 5)
                                launch.assert_called_once_with(f.fixture.base)
                    finally:
                        lifecycle.close()
                finally:
                    f.tearDown()
