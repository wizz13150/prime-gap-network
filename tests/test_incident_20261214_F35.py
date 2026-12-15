"""Use the HTML listeners and the Linux webview bridge exactly as shipped."""
import unittest

from incident_updates_probe import run_probe
from incident_updates_scene import ASSETS, LINUX, SCENE, code, run_scene


def forwarded_messages():
    handlers = code(ASSETS / 'network-animation.html', "for(const type of ['error','unhandledrejection'])", '</script>')
    bridge = code(LINUX, 'window.chrome = window.chrome || {};', 'const localModel =')
    native = code(SCENE, 'function native(value)', 'function names()')
    return run_scene("""
const events={},received=[],handlers={};
const window={addEventListener:(key,handler)=>handlers[key]=handler};
const console={info:message=>received.push(message)};
""" + bridge + handlers + native + """
native({event:'error',message:'initialization'});
events.init=received.splice(0);
handlers.error({message:'scene'});
events.global=received.splice(0);
handlers.unhandledrejection({reason:new Error('late')});
events.async=received.splice(0);
process.stdout.write(JSON.stringify(events));
""")


class F35(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        messages = forwarded_messages()
        cls.results = {kind: run_probe('surface', messages=items) for kind, items in messages.items()}

    def test_initialization_path_emits_once(self):
        before, after = self.results['init']
        self.assertEqual(before['signals'], ['initialization'])
        self.assertEqual(after['signals'], before['signals'])
        self.assertEqual(after['animation'], '')
        self.assertTrue(after['frame'])

    @unittest.expectedFailure
    def test_defaut_ouvert_f35_global_error_reaches_linux_once(self):
        before, after = self.results['global']
        self.assertEqual(before['signals'], ['scene'])
        self.assertEqual(after['signals'], before['signals'])
        self.assertEqual((after['renderer'], after['animation']), ('', ''))

    @unittest.expectedFailure
    def test_defaut_ouvert_f35_rejected_promise_reaches_linux_once(self):
        before, after = self.results['async']
        self.assertEqual(before['signals'], ['late'])
        self.assertEqual(after['signals'], before['signals'])
        self.assertEqual((after['renderer'], after['animation']), ('', ''))
