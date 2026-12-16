"""A private beta115 Ubuntu UI labelled 1.0.75 still shipped the old revision."""
import unittest
import incident_updates_packages as pkg


class F01(pkg.Package):
    def test_platform_swap_is_rejected(self):
        args = self.assembled(pkg.LINUX, image=pkg.WIN)
        with self.assertRaisesRegex(pkg.stage.StageError, 'Linux x86_64'):
            self.sign_and_prepare(args, ui_release=self.evidence())

    def test_signed_current_ubuntu_ui(self):
        payload = self.sign_and_prepare(self.assembled(pkg.LINUX), ui_release=self.evidence())
        self.assertEqual(payload, self.header[pkg.LINUX] + pkg.FRESH)

    def test_stale_binary_against_correct_inventory_is_rejected(self):
        folder, *rest = self.assembled(pkg.LINUX)
        (folder / 'PGN-Horizon').write_bytes(self.header[pkg.LINUX] + pkg.STALE)
        with self.assertRaisesRegex(pkg.stage.StageError, 'fingerprint'):
            self.sign_and_prepare([folder] + rest, ui_release=self.evidence())

    def test_signed_stale_ui_with_new_inventory_and_intended_source_is_rejected(self):
        for platform in (pkg.WIN, pkg.LINUX):
            with self.subTest(platform=platform):
                with self.assertRaisesRegex(pkg.stage.StageError, 'UI provenance: UI inventory'):
                    self.sign_and_prepare(self.assembled(platform, pkg.STALE), ui_release=self.evidence())


class F01Provenance(pkg.Package):
    def setUp(self):
        super().setUp()
        # A self-consistent release label and SHA are not source provenance.
        try:
            self.prepared = self.sign_and_prepare(self.assembled(pkg.LINUX, pkg.STALE))
        except pkg.stage.StageError as error:
            if 'provenance' not in str(error).lower():
                raise
            self.prepared = None

    def test_relabelled_stale_ui_rejected_before_signing(self):
        self.assertIsNone(self.prepared, 'Older build with no closure wait accepted by the staging chain')
