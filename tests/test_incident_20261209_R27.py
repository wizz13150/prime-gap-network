"""R27. Native frame requests from actual Qt events, with inert Win32 endpoints."""
import os
import unittest

from incident_display_paths import frame


def rgb(red, green, blue):
    return red | green << 8 | blue << 16


@unittest.skipUnless(os.name == 'nt', 'The native frame uses Win32')
class DarkCaption(unittest.TestCase):
    def test_dark_caption_and_repaint_after_restore_and_handle_change(self):
        palette = [[34, rgb(23, 70, 83)], [35, rgb(1, 10, 15)], [36, rgb(219, 255, 249)]]
        for mode, sequence in frame().items():
            attrs = [[20, 1]] + ([[19, 1]] if mode == 'fallback' else []) + palette
            refresh = attrs + [['redraw', True]]
            recreate = attrs + [['frame', True], ['redraw', True]]
            strangers = [call for call in sequence['frameless'] if call[0] == 'frame']
            self.assertEqual(strangers, [])
            for step in ['show', 'minimize', 'restore', 'activate', 'newWindow', 'dialog']:
                with self.subTest(mode=mode, step=step):
                    calls = sequence[step]
                    first = recreate if step in ['show', 'newWindow', 'dialog'] else refresh
                    self.assertEqual(calls[:len(first)], first)
                    # Multiple display events may be coalesced by Qt. They must
                    # never resize or move the frame or repeat SWP_FRAMECHANGED.
                    for offset in range(len(first), len(calls), len(refresh)):
                        self.assertEqual(calls[offset:offset+len(refresh)], refresh)
