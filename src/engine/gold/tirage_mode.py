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
from pathlib import Path
from time import time

MODES = ("actuel", "parts", "pouce")
FICHIER = "work-draw.json"
JOURNAL = "work-draw.log"


def mode_tirage(database):
    try:
        valeur = json.loads((Path(database).parent / FICHIER).read_text(encoding="utf-8")).get("mode")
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
    """Une ligne JSON par ticket distribue : heure, mode, mineur, plage tiree et pool trie au moment du tirage."""
    try:
        ligne = json.dumps({"t": int(time()), "mode": mode, "mineur": str(mineur), "plage": int(plages[choisi]),
                            "pool": sorted(int(plages[ordinal]) for ordinal in candidats)}, separators=(",", ":"))
        with open(Path(database).parent / JOURNAL, "a", encoding="utf-8") as journal:
            journal.write(ligne + "\n")
    except Exception:
        pass
