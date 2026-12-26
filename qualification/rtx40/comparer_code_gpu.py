"""R40 : deux images contiennent-elles le meme code GPU ? Sans carte graphique, sous Linux, avec cuobjdump de CUDA 12.8.

  python3 comparer_code_gpu.py <cuobjdump> <image actuelle> <image nouvelle>

Accepte les programmes Windows et Linux : cuobjdump de Linux ne lit pas un .exe, donc les blocs de code GPU (nombre
magique 0xBA55ED50) sont d'abord extraits. Compare, octet par octet, les instructions (.text.*) et les constantes
(.nv.constant*) de chaque fonction ; les numeros de ligne et les tables de noms ne comptent pas.
C'est un complement : l'essai sur la carte (verifier_justesse.py) reste necessaire.
"""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile


def blocs(programme):
    octets, position = Path(programme).read_bytes(), 0
    while (position := octets.find(b"\x50\xed\x55\xba", position)) >= 0:
        _, version, entete, taille = struct.unpack_from("<IHHQ", octets, position)
        if version == 1 and entete == 16 and position + entete + taille <= len(octets):
            yield octets[position:position + entete + taille]
            position += entete + taille
        else:
            position += 4


def sections(cubin):
    """Nom -> contenu des sections de code et de constantes d'un cubin (ELF 64 bits)."""
    octets = Path(cubin).read_bytes()
    debut, = struct.unpack_from("<Q", octets, 40)
    largeur, nombre, noms = struct.unpack_from("<HHH", octets, 58)
    entetes = [struct.unpack_from("<IIQQQQ", octets, debut + i * largeur) for i in range(nombre)]
    table = entetes[noms][4]
    for nom, sorte, _, _, position, taille in entetes:
        texte = octets[table + nom:octets.index(b"\0", table + nom)].decode()
        if texte.startswith((".text.", ".nv.constant")):
            yield texte, octets[position:position + taille] if sorte != 8 else taille  # 8 = section vide


def code(cuobjdump, programme):
    resultat = {}
    with tempfile.TemporaryDirectory() as dossier:
        for numero, bloc in enumerate(blocs(programme)):
            travail = Path(dossier) / str(numero)
            travail.mkdir()
            (travail / "bloc.fatbin").write_bytes(bloc)
            subprocess.run([cuobjdump, "-xelf", "all", "bloc.fatbin"], cwd=travail, capture_output=True, timeout=600)
            for cubin in travail.glob("*.cubin"):
                architecture = cubin.name.split(".sm_")[-1].split(".")[0]
                for nom, contenu in sections(cubin):
                    if resultat.setdefault(("sm_" + architecture, nom), contenu) != contenu:
                        sys.exit("Deux versions de la meme fonction : " + nom)
    return resultat


def noms_communs(image):
    """Un entier de 64 bits s'appelle unsigned long long sous Windows et unsigned long sous Linux : les noms des memes
    fonctions different donc d'un systeme a l'autre. Ils sont ecrits ici d'une seule facon."""
    cles = list(image)
    coupes = [re.match(r"(\.(?:text|nv\.constant\d+)\.)(.*)", nom) for _, nom in cles]
    clairs = subprocess.run(["c++filt"], input="\n".join(coupe[2] if coupe else "" for coupe in coupes), text=True,
                            capture_output=True, check=True, timeout=60).stdout.split("\n")
    communs = {}
    for (architecture, nom), coupe, clair in zip(cles, coupes, clairs):
        clair = re.sub(r"(?<=\d)ull?\b", "", clair.replace("unsigned long long", "unsigned long"))
        cle = architecture, coupe[1] + clair if coupe else nom
        if communs.setdefault(cle, image[architecture, nom]) != image[architecture, nom]:
            sys.exit("Deux fonctions sous le meme nom : " + clair)
    return communs


if __name__ == "__main__":
    actuelle, nouvelle = (noms_communs(code(sys.argv[1], programme)) for programme in sys.argv[2:4])
    if not actuelle or not nouvelle:
        sys.exit("Aucun code GPU lu")
    for titre, image in (("actuelle", actuelle), ("nouvelle", nouvelle)):
        instructions = [contenu for (_, nom), contenu in image.items() if nom.startswith(".text.")]
        print(titre, ":", len(instructions), "fonctions,", sum(map(len, instructions)), "octets d'instructions,",
              sorted({architecture for architecture, _ in image}))
    differentes = [n for n in sorted(actuelle.keys() & nouvelle.keys()) if actuelle[n] != nouvelle[n]]
    for titre, noms in (("seulement dans l'actuelle", sorted(actuelle.keys() - nouvelle.keys())),
                        ("seulement dans la nouvelle", sorted(nouvelle.keys() - actuelle.keys())),
                        ("differentes", differentes)):
        print(titre, ":", len(noms), *[nom for _, nom in noms[:20]])
    identique = actuelle == nouvelle
    print("CODE GPU IDENTIQUE" if identique else "CODE GPU DIFFERENT")
    sys.exit(0 if identique else 1)
