#pragma once

namespace gallery {

struct Entry {
    const char* group;
    const char* name;
    const char* trigger;
};

inline constexpr Entry catalog[] = {
    {"Haut et bas d’Horizon", "Hauteur de chaîne, tout en bas", "Un nouveau bloc est annoncé, puis ton nœud le valide."},
    {"Explorateur de blocs", "Un bloc arrive dans la liste", "Ton nœud valide un nouveau bloc pendant que tu regardes le haut de la liste."},
    {"Explorateur de blocs", "Comment un bloc se forme", "Tu ouvres un bloc dont Horizon connaît les tickets, les audits et les paiements."},
    {"Explorateur de blocs", "Le bloc qui se construit en direct", "La nouvelle lecture du nœud montre qu’un ticket avance ou qu’un audit est rendu."},
    {"Wallet · Pairs", "Ce qui circule entre les ordinateurs", "Les compteurs d’octets envoyés ou reçus par un pair ont changé."},
    {"Wallet · Pairs", "Un pair arrive, un autre part", "Le nœud voit un nouvel ordinateur, ou un ordinateur quitte la liste des pairs."},
    {"Wallet · Pairs", "Un bloc se propage aux pairs", "Un pair annonce qu’il partage le nouveau bloc avec ton nœud."},
    {"Wallet", "Signature et départ d’un paiement", "Tu confirmes l’envoi, puis Horizon reçoit la signature du wallet et la réponse du nœud."},
    {"Wallet", "Le voyage du paiement jusqu’à six confirmations", "Le nœud apprend que le paiement a été vu, puis compte les blocs qui le confirment."},
    {"Haut et bas d’Horizon", "La lumière sur le bord des grands onglets", "Le wallet se connecte au nœud ou un message arrive dans Social."},
    {"Haut et bas d’Horizon", "Les trois barres de l’état du réseau", "Une nouvelle mesure fait passer le réseau à un autre niveau de charge."},
    {"Haut et bas d’Horizon", "Le bouton des mises à jour se remplit", "La vérification signée répond, puis Horizon reçoit les octets de la mise à jour."},
    {"Haut et bas d’Horizon", "Ton nœud rattrape la chaîne", "Ton nœud valide des blocs pour rejoindre la hauteur annoncée."},
    {"01 · Mining", "Les jauges des cartes de minage", "Une nouvelle mesure de débit arrive du moteur de minage."},
    {"01 · Mining", "Démarrage d’une carte graphique", "Une étape réelle du démarrage se termine et la suivante commence."},
    {"01 · Mining", "Un Gold trouvé sur cet ordinateur", "Le moteur trouve un écart qui dépasse la difficulté Gold."},
    {"01 · Mining", "Le ticket, des audits à la recherche", "Les audits sont validés, puis la carte avance dans les positions à calculer."},
    {"01 · Mining", "Un écart entre dans le tableau BEST", "Le moteur trouve un écart assez grand pour entrer dans le classement."},
    {"01 · Mining", "Ton rapport devient une part d’un bloc", "Ton rapport est rendu, porté par un bloc, puis le ticket est audité."},
    {"01 · Mining", "Les compteurs de la session", "Un écart classé s’ajoute, une plage se termine ou un bloc arrive."},
    {"02 · Network Work", "Un ticket et ses deux audits avancent", "La chaîne enregistre un changement d’étape du ticket ou de l’un de ses audits."},
    {"02 · Network Work", "Les rosettes d’un ticket sont payées", "Un bloc verse les récompenses des rosettes d’un ticket."},
    {"02 · Network Work", "Un nouveau ticket entre dans la table", "La chaîne crée un ticket quand un ordinateur prend le précédent."},
    {"02 · Network Work", "Un trou se comble dans la couverture", "La confirmation du premier ticket manquant fait avancer la couverture."},
    {"02 · Network Work", "Un nouveau point sur le graphe", "Une nouvelle mesure est disponible ou un nouveau bloc est trouvé."},
    {"03 · Number Lens", "Les graphiques se remplissent", "Horizon lit les rapports, puis l’analyse rend les nouvelles valeurs du graphique."},
    {"03 · Number Lens", "Un nouveau meilleur écart", "Un rapport révélé contient un écart de meilleur mérite que le précédent record."},
    {"04 · Benchmark", "Les passes de la mesure du processeur", "Une passe de mesure se termine et sa réponse est vérifiée."},
    {"05 · Diagnostics", "Les verdicts des contrôles", "Les contrôles se terminent et Horizon reçoit leurs verdicts."},
    {"05 · Diagnostics", "L’enregistrement et le fil des événements", "Une seconde de capture s’ajoute ou Horizon observe un fait à inscrire au fil."},
    {"Wallet", "Le grand solde", "Le wallet signale que le solde disponible a changé."},
    {"Wallet", "Une récompense mûrit", "Un nouveau bloc confirme la récompense, qui devient utilisable après 101 blocs."},
    {"Wallet", "Les confirmations dans l’historique", "Le paiement entre dans un bloc ou reçoit une confirmation de plus."},
    {"Wallet", "Une récompense s’ajoute aux gains du jour", "Un bloc vient de verser une récompense au wallet."},
    {"Wallet", "Une demande de paiement est payée", "Le wallet voit un paiement vers l’adresse demandée, puis un bloc le confirme."},
    {"Wallet", "Un contact reconnu ou une adresse sosie", "L’adresse saisie correspond à un contact ou ressemble à une adresse connue."},
    {"Wallet", "Verrouiller, déverrouiller, sauvegarder", "Le wallet confirme l’état du verrou ou la fin de la sauvegarde."},
    {"Wallet", "Exporter l’historique", "Une page d’historique est lue, puis Horizon écrit le fichier et annonce le résultat."},
    {"Wallet", "La console répond", "Le nœud renvoie la réponse ou l’erreur d’une commande."},
    {"Wallet", "Vanity trouve l’adresse recherchée", "La recherche signale une adresse trouvée et vérifiée."},
    {"Explorateur de blocs", "Les compteurs et les deux pots", "Un bloc verse les pots, puis le bloc suivant recommence à les remplir."},
    {"Explorateur de blocs", "Le mérite d’un bloc Gold sur son échelle", "Tu ouvres un bloc Gold, ou un nouveau bloc Gold arrive."},
    {"Social", "Envoyer et recevoir un message", "Le serveur confirme l’enregistrement de ton message ou Horizon lit celui d’un autre mineur."},
    {"Social", "Une réaction se pose", "Tu ajoutes une réaction ou une réaction d’un autre mineur arrive."},
    {"Social", "Un mineur en dépasse un autre", "La nouvelle lecture donne un ordre différent dans le classement."},
    {"Autour d’Horizon", "La carte de la barre système", "La carte est ouverte et Horizon lit une nouvelle valeur de vitesse, de ticket, de bloc ou de pairs."},
    {"Autour d’Horizon", "Le fil du premier lancement", "Au premier démarrage, Horizon constate que le nœud répond, que le wallet est prêt et que le minage a démarré."},
    {"01 · Mining", "Le titre d’un record à soumettre s’éclaire", "Un écart vérifié bat le record connu pour sa longueur et peut être proposé."},
};

}  // namespace gallery
