"""Two builds with one sequence. Change the common input after the Linux inventory."""
import io
import unittest
import zipfile

import incident_updates_packages as pkg


class G18(pkg.Package):
    def setUp(self):
        super().setUp()
        source = self.root / 'build-source'
        source.write_bytes(pkg.FRESH)
        windows, first = pkg.builder.build_in_memory(*self.assembled(pkg.WIN, source.read_bytes()))
        linux = self.assembled(pkg.LINUX, source.read_bytes())
        prepared = pkg.builder._prepare(*linux)
        with zipfile.ZipFile(io.BytesIO(windows)) as z:
            self.windows = z.read(first['manifest']['components'][0]['primary'])
        source.write_bytes(pkg.STALE)
        ui = linux[0] / 'PGN-Horizon'
        ui.write_bytes(self.header[pkg.LINUX] + source.read_bytes())
        output = io.BytesIO()
        try:
            second = pkg.builder._build_archive(output, prepared)
        except pkg.stage.StageError as error:
            if 'fingerprint' not in str(error).lower():
                raise
            self.mixed = False
            return
        self.assertEqual(first['manifest']['sequence'], second['manifest']['sequence'])
        row = second['manifest']['components'][0]
        with zipfile.ZipFile(output) as z:
            blob = z.read(row['primary'])
        self.assertTrue(self.windows.endswith(pkg.FRESH))
        self.mixed = not blob.endswith(pkg.FRESH) or pkg.stage.sha(blob) != row['files'][0]['sha256']

    @unittest.expectedFailure
    def test_defaut_ouvert_g18_source_changes_during_second_build(self):
        self.assertFalse(self.mixed, 'Linux archive emitted after its verified input changed')
