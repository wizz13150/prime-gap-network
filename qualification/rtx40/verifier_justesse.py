"""R40 : l'image RTX 40 trouve-t-elle exactement les memes ecarts que l'image actuelle, sur la RTX 3090 ?

La meme carte calcule deux fois les memes plages, une fois avec chaque image :
  1. une petite plage pour chacune des 29 largeurs (67 a 95 bits), donc tous les calculs specialises de l'image ;
  2. 64 T avec le profil K32, celui des cartes de 8 Go ;
  3. un ticket entier du testnet (250 T) avec le profil K64.
Tout est local : ni reseau, ni rapport, ni portefeuille, ni reglage de la carte. Le mineur doit etre arrete AVANT, par la
personne qui mene l'essai : ce script ne l'arrete pas et refuse de demarrer si la carte travaille deja.

  python verifier_justesse.py --carte GPU-xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx --sortie C:\\...\\resultat

Code de sortie 0 = JUSTE ; 1 = DIFFERENT ou essai incomplet. Ctrl+C arrete proprement le calcul en cours.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

BIN = Path(__file__).resolve().parents[2] / "EngineRuntime/bin"
ACTUELLE = "F0B9F81B3F8B8316BEADAB8F04E90A85C412D6DABE2793548F05D66D1AF80DD5"
T = 10**12
TICKET = 150 * 10**18 + 100 * 250 * T  # ticket 100 du testnet : origine 150e18, largeur 250 T
SEUILS = (954, 960, 982, 994, 1008, 1022, 1036, 1050, 1062, 1076, 1090, 1104, 1116, 1130, 1144, 1158, 1170, 1184, 1198,
          1212, 1224, 1238, 1252, 1266, 1278, 1292, 1306, 1318, 1332)  # engine_specs.h, de 67 a 95 bits
ESSAIS = [(f"{bits}-bits", 64, (1 << (bits - 1)) + 10**15, 3 * T, seuil) for bits, seuil in enumerate(SEUILS, 67)]
ESSAIS += [("k32", 32, TICKET, 64 * T, 954), ("ticket", 64, TICKET, 250 * T, 954)]
LIMITE = 1200  # secondes pour un calcul, quatre fois la duree attendue du ticket
ECART = re.compile(r"GAP merit=\S+ gap=(\d+) lower=(\d+) upper=(\d+) verified=1 ")
COMPTE = re.compile(r"\[pgn-counters\] time_ns=\d+ positions=(\d+) gaps=(\d+) tests=(\d+) ")
DUREE = re.compile(r"\[pgn-gpu-service\] .* elapsed_ms=([\d.]+) ")


def commande(image):
    return [str(image)]


def image(sorte, k):
    return BIN / f"prime-gap-worker-{sorte}-k{k}.exe"


def empreinte(chemin):
    return hashlib.sha256(chemin.read_bytes()).hexdigest().upper()


def occupation(carte):
    """Cinq lectures de la carte a une seconde d'intervalle ; la plus faible, car l'ecran fait des pointes."""
    lectures = []
    for _ in range(5):
        lectures.append(int(subprocess.run(
            ["nvidia-smi", "--id=" + carte, "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"],
            capture_output=True, text=True, timeout=20, check=True).stdout))
        time.sleep(1)
    return min(lectures)


def mineurs_en_marche():
    """Le programme GPU lui-meme : Horizon peut rester ouvert, minage arrete."""
    liste = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True, errors="replace",
                           timeout=30, check=True).stdout
    return sorted({nom for nom in re.findall(r'^"([^"]+)"', liste, re.M)
                   if nom.lower().startswith("prime-gap-worker-")})


def question(programme, environnement, *options):
    resultat = subprocess.run([*commande(programme), *options], env=environnement, capture_output=True, text=True,
                              timeout=300)
    if resultat.returncode:
        raise RuntimeError(f"{programme.name} {' '.join(options)} : code {resultat.returncode}, {resultat.stderr.strip()}")
    return resultat.stdout


def calculer(programme, dossier, environnement, debut, longueur, seuil):
    dossier.mkdir(parents=True)
    arret, journal = dossier / "stop.request", dossier / "sortie.txt"
    ligne = [*commande(programme), "--engine", "walk", "--start", str(debut), "--length", str(longueur),
             "--gap-min", str(seuil), "--emit-min-gap", str(seuil), "--device", "0", "--no-records",
             "--state", str(dossier / "etat.bin"), "--stop-file", str(arret)]
    with journal.open("wb") as sortie:
        calcul = subprocess.Popen(ligne, env=environnement, stdout=sortie, stderr=subprocess.STDOUT)
        try:
            code = calcul.wait(LIMITE)
        except (subprocess.TimeoutExpired, KeyboardInterrupt):
            arret.write_bytes(b"stop\n")  # arret propre du programme GPU
            try:
                calcul.wait(60)
            except subprocess.TimeoutExpired:
                calcul.kill()
                calcul.wait()
            raise
    texte = journal.read_text(encoding="utf-8", errors="replace")
    comptes, duree = COMPTE.findall(texte), DUREE.findall(texte)
    if code or not comptes or not duree or "[phase0-gpu] --- end ---" not in texte or int(comptes[-1][0]) != longueur:
        raise RuntimeError(f"{programme.name} n'a pas fini la plage (code {code}), voir {journal}")
    ecarts = sorted((int(bas), int(haut), int(taille)) for taille, bas, haut in ECART.findall(texte))
    if len(ecarts) != int(comptes[-1][1]) or any(haut - bas != taille for bas, haut, taille in ecarts):
        raise RuntimeError(f"{programme.name} : liste d'ecarts incoherente, voir {journal}")
    return dict(ecarts=ecarts, tests=int(comptes[-1][2]), secondes=float(duree[-1]) / 1000)


def comparer(nom, longueur, avant, apres):
    manquants, en_trop = (set(a["ecarts"]) - set(b["ecarts"]) for a, b in ((avant, apres), (apres, avant)))
    return dict(essai=nom, positions=longueur, ecarts=len(avant["ecarts"]), manquants=sorted(manquants),
                en_trop=sorted(en_trop), memes_tests=avant["tests"] == apres["tests"],
                juste=bool(avant["ecarts"]) and avant["ecarts"] == apres["ecarts"],
                secondes_actuelle=avant["secondes"], secondes_rtx40=apres["secondes"])


def main(arguments=None):
    lecteur = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    lecteur.add_argument("--carte", required=True, help="identifiant GPU-... de la RTX 3090 (nvidia-smi -L)")
    lecteur.add_argument("--sortie", required=True, type=Path, help="dossier neuf pour les journaux et le resultat")
    options = lecteur.parse_args(arguments)
    if not re.fullmatch(r"GPU-[0-9a-fA-F-]{36}", options.carte):
        lecteur.error("identifiant complet de la carte attendu (nvidia-smi -L)")
    nouvelle = empreinte(image("sm89", 64))
    for k in (64, 32):
        if empreinte(image("sm86", k)) != ACTUELLE:
            raise SystemExit("L'image actuelle n'est pas celle des versions publiees : essai refuse.")
        if empreinte(image("sm89", k)) != nouvelle or nouvelle == ACTUELLE:
            raise SystemExit("L'image RTX 40 est absente ou inattendue : essai refuse.")
    marche = mineurs_en_marche()
    if marche:
        raise SystemExit("Le mineur tourne encore, essai refuse : " + ", ".join(marche))
    occupee = occupation(options.carte)
    if occupee > 20:
        raise SystemExit(f"La carte travaille deja ({occupee} %), essai refuse.")
    options.sortie.mkdir(parents=True)
    environnement = dict(os.environ, CUDA_VISIBLE_DEVICES=options.carte, CUDA_DEVICE_ORDER="PCI_BUS_ID")
    resultat = dict(schema="PGN_RTX40_JUSTESSE_V1", image_actuelle=ACTUELLE, image_rtx40=nouvelle,
                    commence=time.strftime("%Y-%m-%d %H:%M:%S"), essais=[], juste=False)
    try:
        capacites, plans = [], []
        for sorte in ("sm86", "sm89"):
            programme = image(sorte, 64)
            capacites.append(question(programme, environnement, "--capabilities"))
            appareil = json.loads(question(programme, environnement, "--device-info"))["devices"]
            if [a["uuid"].lower() for a in appareil] != [options.carte.lower()]:
                raise RuntimeError("Le programme voit une autre carte que celle demandee")
            plan = json.loads(question(programme, environnement, "--plan", "--start", str(TICKET), "--length",
                                       str(250 * T), "--device", "0", "--gap-min", "954"))
            plans.append({nom: valeur for nom, valeur in plan.items() if nom not in (
                "free_device_bytes", "max_descriptor_count_fit", "max_length_fit")})
            question(programme, environnement, "--self-test", "--output-directory", str(options.sortie / ("auto-" + sorte)))
        # Pour information : le verdict ne depend que des ecarts trouves.
        resultat["memes_capacites"], resultat["meme_plan"] = capacites[0] == capacites[1], plans[0] == plans[1]
        for nom, k, debut, longueur, seuil in ESSAIS:
            avant, apres = (calculer(image(sorte, k), options.sortie / nom / sorte, environnement, debut, longueur, seuil)
                            for sorte in ("sm86", "sm89"))
            ligne = comparer(nom, longueur, avant, apres)
            resultat["essais"].append(ligne)
            print(f"{nom:8} : {ligne['ecarts']:5} ecarts, {'identiques' if ligne['juste'] else 'DIFFERENTS'} ; "
                  f"{ligne['secondes_actuelle']:.1f} s puis {ligne['secondes_rtx40']:.1f} s", flush=True)
        resultat["juste"] = all(ligne["juste"] for ligne in resultat["essais"])
    except (RuntimeError, OSError, ValueError, subprocess.SubprocessError, KeyboardInterrupt) as erreur:
        resultat["erreur"] = str(erreur) or type(erreur).__name__
        print("ESSAI INCOMPLET :", resultat["erreur"])
    finally:
        resultat["fini"] = time.strftime("%Y-%m-%d %H:%M:%S")
        (options.sortie / "resultat.json").write_text(json.dumps(resultat, indent=1), encoding="utf-8")
    print("JUSTE" if resultat["juste"] else "NON PROUVE", ":", options.sortie / "resultat.json")
    return 0 if resultat["juste"] else 1


if __name__ == "__main__":
    sys.exit(main())
