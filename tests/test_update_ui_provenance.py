"""F01 promotion tests. The upstream builder can assemble an unqualified UI.

Use the original incident images. No signing material exists in these tests.
"""
import io
import unittest
import zipfile

import incident_updates_packages as pkg
import check_ui_provenance as provenance
import publish_update_metadata as publisher


class Promotion(pkg.Package):
    def test_unqualified_ui_never_reaches_signing_or_reserves_a_sequence(self):
        for platform in (pkg.WIN, pkg.LINUX):
            for source in (pkg.FRESH, pkg.STALE):
                archive, receipt = pkg.builder.build_in_memory(*self.assembled(platform, source))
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
            current, receipt = pkg.builder.build_in_memory(*self.assembled(platform))
            stale, old_receipt = pkg.builder.build_in_memory(*self.assembled(platform, pkg.STALE))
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
