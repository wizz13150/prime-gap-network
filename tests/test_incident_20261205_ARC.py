"""ARC: a failed catalogue refresh must leave a healthy cohort usable."""
from unittest.mock import patch

from incident_update_path import UpdatePath
from tuf.api.exceptions import DownloadHTTPError, LengthOrHashMismatchError


class RetryCatalog(UpdatePath):
    def test_404(self):
        self.retry(404)

    def test_454(self):
        self.retry(454)

    def retry(self, status):
        old = self.call("check")
        self.assertTrue(old["publisher_authenticated"])
        self.release(3)
        f = self.f
        catalog = f.target + "components.json"
        original = f.transport._fetch
        seen = []

        def missing(url):
            seen.append(url)
            if url == catalog:
                raise DownloadHTTPError("catalog unavailable", status)
            yield from original(url)

        with patch.object(f.transport, "_fetch", missing):
            with self.assertRaises(DownloadHTTPError) as failed:
                self.call("check")
            self.assertEqual(failed.exception.status_code, status)
        self.assertEqual(seen.count(catalog), 1)
        self.assertNotIn(f.target + "components.zip", seen)
        self.unchanged()
        self.assertFalse(self.store.exists())
        fresh = f.transport.files[catalog]
        f.transport.files[catalog] = fresh[:-1] + b"X"
        with self.assertRaises(LengthOrHashMismatchError):
            self.call("check")
        self.unchanged()
        f.transport.files[catalog] = fresh
        recovered = self.call("check")
        self.assertTrue(recovered["publisher_authenticated"])
        self.assertEqual(recovered["sequence"], 3)
        self.assertNotEqual(recovered["catalog_sha256"], old["catalog_sha256"])
        self.assertFalse(recovered["installation_performed"])
        self.unchanged()
