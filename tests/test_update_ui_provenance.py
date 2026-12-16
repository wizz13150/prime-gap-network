"""F01 promotion tests. Both assembly and publication require independent build evidence.

Use the original incident images. No signing material exists in these tests.
"""
import io
import json
import unittest
import zipfile

import incident_updates_packages as pkg
import check_ui_provenance as provenance
import publish_update_metadata as publisher


class Promotion(pkg.Package):
    def test_omitting_evidence_cannot_export_either_ui_even_before_signing(self):
        for platform in (pkg.WIN, pkg.LINUX):
            for source in (pkg.STALE, pkg.FRESH):
                args = self.assembled(platform, source)
                target = self.root / (platform + ".zip")
                with self.subTest(platform=platform, source=source, mode="memory"):
                    with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance: missing"):
                        pkg.builder.build_in_memory(*args)
                with self.subTest(platform=platform, source=source, mode="file"):
                    with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance: missing"):
                        pkg.builder.build(*args[:2], target, *args[2:])
                    self.assertFalse(target.exists())
                target.unlink(missing_ok=True)

    def test_qualified_ui_matches_both_builds_before_exposure(self):
        release = self.evidence()
        for platform in (pkg.WIN, pkg.LINUX):
            with self.subTest(platform=platform):
                args = self.assembled(platform)
                zip_bytes, receipt = pkg.builder.build_in_memory(*args, ui_release=release)
                self.assertEqual(pkg.stage.sha(zip_bytes), receipt["archive_sha256"])
                with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance"):
                    pkg.builder.build_in_memory(*args, ui_release=None)
                old = self.assembled(platform, pkg.STALE)
                target = self.root / (platform + ".zip")
                with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance: UI inventory"):
                    pkg.builder.build(*old[:2], target, *old[2:], ui_release=release)
                self.assertFalse(target.exists())

    def test_other_platform_from_a_different_revision_blocks_qualification(self):
        release = self.evidence()
        entry = json.loads(release.linux_receipt.read_text())
        entry["commit"] = "a" * 40
        release.linux_receipt.write_text(json.dumps(entry))
        with self.assertRaisesRegex(pkg.stage.StageError, "Windows and Ubuntu must both match"):
            pkg.builder.build_in_memory(*self.assembled(pkg.WIN), ui_release=release)

    def test_unqualified_ui_never_reaches_signing_or_reserves_a_sequence(self):
        for platform in (pkg.WIN, pkg.LINUX):
            for source in (pkg.FRESH, pkg.STALE):
                archive, receipt = pkg.builder.build_in_memory(*self.assembled(platform, source), ui_release=self.evidence(source))
                path = self.root / "payload.zip"
                path.write_bytes(archive)
                directory = self.root / "empty"
                directory.mkdir(exist_ok=True)
                output = self.root / "public"
                for publish, payload in ((publisher.publish, path),
                                         (publisher.publish_in_memory, archive)):
                    with self.subTest(platform=platform, source=source, publish=publish.__name__):
                        with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance: missing"):
                            publish(directory, payload, receipt, output, 136)
                        self.assertFalse(output.exists())
                        self.assertFalse((directory / "publication-state.json").exists())

    def test_exact_image_and_inventory_must_both_match_independent_build_bytes(self):
        for platform in (pkg.WIN, pkg.LINUX):
            reference = self.header[platform] + pkg.FRESH
            expected = pkg.stage.sha(reference)
            current, receipt = pkg.builder.build_in_memory(*self.assembled(platform), ui_release=self.evidence())
            stale, old_receipt = pkg.builder.build_in_memory(*self.assembled(platform, pkg.STALE), ui_release=self.evidence(pkg.STALE))
            ui = receipt["manifest"]["components"][0]
            other = old_receipt["manifest"]["components"][0]
            with zipfile.ZipFile(io.BytesIO(current)) as archive:
                self.assertEqual(provenance._check_image(archive, ui, expected, len(reference)), expected)
            with zipfile.ZipFile(io.BytesIO(stale)) as archive:
                with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance: UI inventory"):
                    provenance._check_image(archive, other, expected, len(reference))
                with self.assertRaisesRegex(pkg.stage.StageError, "UI provenance: UI payload"):
                    provenance._check_image(archive, ui, expected, len(reference))


if __name__ == "__main__":
    unittest.main()
