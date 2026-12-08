"""Tirage des tickets, reversible sans redemarrage : experience du 7 decembre 2026.

L'interrupteur est le fichier work-draw.json, a cote de la base de l'emetteur :
    {"mode": "actuel"}   tirage d'avant l'experience (valeur par defaut)
    {"mode": "parts"}    chaque emetteur propose exactement sa part du pool : meme chance pour chaque ticket
    {"mode": "pouce"}    parts egales, et deux tirages dont on garde le plus ancien
Fichier absent, illisible ou mode inconnu : tirage actuel. Le fichier est relu a chaque tirage :
le remettre a "actuel" (ou le supprimer) ramene l'ancien tirage des la demande suivante.
Le hasard reste celui du systeme (secrets.randbelow), que ni le mineur ni personne d'autre ne peut prevoir.
Chaque ticket distribue par le tirage du pool ajoute une ligne a work-draw.log, a cote de la base :
c'est la matiere des mesures de l'experience (mesures.py). Le journal ne peut jamais bloquer un tirage."""
import json
import sys
from pathlib import Path
from time import time

MODES = ("actuel", "parts", "pouce")
FICHIER = "work-draw.json"
JOURNAL = "work-draw.log"
JOURNAL_MAX = 20 * 1024 * 1024  # environ 60 000 tirages ; l'experience en fait quelques centaines par jour


def mode_tirage(database):
    try:
        # utf-8-sig : le Bloc-notes et PowerShell 5 ajoutent un BOM, qui ne doit pas ramener le tirage actuel en silence.
        valeur = json.loads((Path(database).parent / FICHIER).read_text(encoding="utf-8-sig")).get("mode")
    except (OSError, ValueError, AttributeError):
        return "actuel"
    return valeur if valeur in MODES else "actuel"


def parts_egales(mode):
    return mode in ("parts", "pouce")


def choisir(candidats, plages, mode, randbelow):
    """Un ordinal parmi candidats. plages[ordinal] est le numero de plage (str) : plus petit = plus ancien."""
    if not candidats:
        raise ValueError("Aucun ticket a tirer")
    premier = candidats[randbelow(len(candidats))]
    if mode != "pouce":
        return premier
    second = candidats[randbelow(len(candidats))]
    return min(premier, second, key=lambda ordinal: int(plages[ordinal]))


def noter(database, mode, candidats, plages, choisi, mineur):
    """Une ligne JSON par ticket distribue : heure, mode, mineur, plage tiree et pool trie au moment du tirage.
    Appelee apres le commit du tirage. Au-dela de JOURNAL_MAX octets, le journal passe en .1 (un seul ancien garde)."""
    try:
        ligne = json.dumps({"t": int(time()), "mode": mode, "mineur": str(mineur), "plage": int(plages[choisi]),
                            "pool": sorted(int(plages[ordinal]) for ordinal in candidats)}, separators=(",", ":"))
        chemin = Path(database).parent / JOURNAL
        if chemin.exists() and chemin.stat().st_size > JOURNAL_MAX:
            chemin.replace(chemin.with_name(JOURNAL + ".1"))
        with open(chemin, "a", encoding="utf-8") as journal:
            journal.write(ligne + "\n")
    except (OSError, ValueError, TypeError, KeyError) as erreur:
        # Le journal ne doit jamais bloquer un tirage, mais une ligne perdue se voit dans les journaux de l'emetteur.
        print(f"work-draw.log : ligne non ecrite ({type(erreur).__name__}: {erreur})", file=sys.stderr, flush=True)
