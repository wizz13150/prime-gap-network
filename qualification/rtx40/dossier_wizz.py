"""R40 : prepare sur ALEX le dossier a copier sur WIZZ, dans un zip. N'envoie rien et ne lance rien.

  py -V:Astral/CPython3.11.15 -X utf8 -B qualification/rtx40/dossier_wizz.py <components-N.zip publie> <zip a creer> [rtx40 | turing]

Contenu : les sources et outils du dernier commit, l'image actuelle (K64 et K32) et ses bibliotheques, prises dans le
paquet publie. Sur WIZZ, l'essai ne lit et ne modifie donc rien dans l'installation d'Horizon.
"""
import hashlib
import io
from pathlib import Path
import subprocess
import sys
from zipfile import ZIP_DEFLATED, ZipFile

from verifier_justesse import ACTUELLE

RACINE = Path(__file__).resolve().parents[2]
PAQUET = "payload/gpu/EngineRuntime/"


def main(paquet, sortie, essai="rtx40"):
    depot = subprocess.run(["git", "-C", str(RACINE), "archive", "--format=zip", "HEAD", "src/engine/prime_gap_native",
                            "tools/build_native_cuda.py", "qualification/" + essai], capture_output=True, check=True).stdout
    with ZipFile(sortie, "x", ZIP_DEFLATED) as neuf:
        with ZipFile(io.BytesIO(depot)) as sources:
            for nom in sources.namelist():
                if not nom.endswith("/"):
                    neuf.writestr(nom, sources.read(nom))
        with ZipFile(paquet) as publie:
            for nom in publie.namelist():
                relatif = nom.removeprefix(PAQUET)
                image = relatif in ("bin/prime-gap-worker-sm86-k64.exe", "bin/prime-gap-worker-sm86-k32.exe")
                if image or relatif == "bin/cudart64_12.dll" or relatif.startswith("lib/proof/windows/"):
                    contenu = publie.read(nom)
                    if image and hashlib.sha256(contenu).hexdigest().upper() != ACTUELLE:
                        raise SystemExit("Image actuelle inattendue dans ce paquet : " + nom)
                    neuf.writestr("EngineRuntime/" + relatif, contenu)
        print(len(neuf.namelist()), "fichiers")
    print(sortie, hashlib.sha256(Path(sortie).read_bytes()).hexdigest())


if __name__ == "__main__":
    main(*sys.argv[1:])
