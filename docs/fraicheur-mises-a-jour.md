# Fraîcheur des mises à jour signées (tâche RS)

## Le problème

Chaque publication signe `timestamp.json` pour 14 jours. Sans nouvelle publication
pendant 14 jours, l'outil de mise à jour de tous les testeurs refuse de travailler
(« timestamp.json is expired »). Voir `AUDIT-UP.md`, section 2(b) et constat I10.

## Ce que fait l'outil

`tools/refresh_update_freshness.py --metadata <dossier metadata du canal> --keys <dossier des clés>`

- écrit un nouveau `timestamp.json` : version en ligne + 1, expiration maintenant + 14 jours,
  même description du snapshot ;
- si `snapshot.json` expire dans moins de 10 jours, le re-signe aussi : version + 1,
  même description de `targets.json`, + 30 jours, écrit en `snapshot.json` et `<v>.snapshot.json` ;
- ne touche jamais `targets.json` ni `root.json` ;
- ne lit ni n'écrit la réservation de publication (`publication-state.json`) et ne prend
  pas le verrou de publication : un rafraîchissement n'est pas une publication ;
- refuse (code 2, message clair) si `targets.json` expire dans moins de 7 jours :
  il faut alors une vraie publication ;
- avant d'écrire, rejoue le passage ancien → nouveau avec les règles du client python-tuf
  contre `root.json` (signatures, versions strictement croissantes, rien d'expiré).
  En cas d'échec, rien n'est écrit.

`--dry-run` signe et vérifie sans rien écrire.

## Le lanceur quotidien

`tools/run_daily_freshness.py` : récupère `main` (git fetch), lit les métadonnées du canal
depuis ce commit dans un dossier temporaire, lance le rafraîchissement, crée un commit qui
ne contient que ces fichiers (index temporaire, `git commit-tree`), puis pousse sur `main`
avec `--force-with-lease=refs/heads/main:<commit récupéré>`. Le dossier de travail, l'index
et les branches du dépôt local ne sont jamais modifiés. Journal ajouté dans `--log`.

- ne fait rien si le timestamp a été renouvelé il y a moins de 20 h (`--min-hours`) :
  on peut donc le lancer deux fois par jour sans créer de commit en double ;
- ne fait rien tant que le fichier `--pause-file` existe (pendant une publication) ;
- écrit `ALERTE` dans le journal si le timestamp en ligne expire dans moins de 3 jours,
  ou si `targets.json` expire dans moins de 14 jours (publication à prévoir) ;
- codes de sortie : 0 fait ou rien à faire, 2 refus (publication nécessaire), 1 erreur.

## AVANT d'activer : côté publication

Sans ces changements, une publication faite après des rafraîchissements aurait un timestamp
de version inférieure ou égale à celui en ligne : les testeurs la refuseraient (version
inférieure) ou l'ignoreraient (version égale). Les correctifs sont dans `tools/patches/` :

1. `live-publish_update_metadata.patch` : copie de signature utilisée pour les publications
   (ajoute `live_role_versions` et `release_role_versions` ; `_publish` prend `live_metadata`).
2. `live-stage_verified_names_release.patch` : c'est ce script (`sign()`) qui signe vraiment
   via `preparer.py` ; timestamp et snapshot = max(séquence, version en ligne + 1),
   targets = séquence.
3. `publier.patch` : la vérification L51 accepte timestamp/snapshot ≥ SEQUENCE (targets reste
   == SEQUENCE) et L85 envoie `<version du snapshot>.snapshot.json`.

À chaque publication ensuite :

1. créer le fichier de pause (`C:\PGN\atelier\fraicheur\PAUSE`) ;
2. `git pull` dans `C:\PGN\atelier\prime-gap-network` (les métadonnées en ligne servent au calcul
   des versions) et mettre `BASE_PUBLIQUE` de `publier.py` sur ce `main` à jour ;
3. `preparer.py`, `controler.py`, `publier.py --publier` comme d'habitude ;
4. supprimer le fichier de pause.

Si un rafraîchissement passe quand même entre la signature et l'envoi, `publier.py` échoue
proprement (main a bougé, push refusé) : refaire la signature.

## Installation de la tâche planifiée Windows

Copier dans `C:\PGN\atelier\fraicheur\outil\` les quatre fichiers de cette branche :
`tools/refresh_update_freshness.py`, `tools/run_daily_freshness.py`,
`tools/publish_update_metadata.py`, `tools/stage_component_bundle.py`.

Essais à la main d'abord (PowerShell, même compte Windows que les clés) :

```powershell
$py = 'C:\Users\toto\AppData\Roaming\uv\python\cpython-3.11.15-windows-x86_64-none\python.exe'
$outil = 'C:\PGN\atelier\fraicheur\outil'
$deps = 'C:\Users\toto\Documents\Codex\2026-11-30\hey\work\pgn-reprise\updater-signer\qualification-win-deps'
$commun = @("$outil\run_daily_freshness.py", '--repo', 'C:\PGN\atelier\prime-gap-network',
  '--keys', "$env:LOCALAPPDATA\PGN-Horizon-Gold-Updater-Keys", '--deps', $deps,
  '--log', 'C:\PGN\atelier\fraicheur\fraicheur.log', '--pause-file', 'C:\PGN\atelier\fraicheur\PAUSE')
& $py @commun --dry-run --min-hours 0     # signe et vérifie, n'écrit rien
& $py @commun --no-push --min-hours 0     # crée le commit localement, ne pousse pas
```

Puis la tâche, deux fois par jour (la deuxième ne fait rien si la première a réussi) :

```powershell
$arguments = ($commun | ForEach-Object { '"' + $_ + '"' }) -join ' '
$action = New-ScheduledTaskAction -Execute $py -Argument $arguments -WorkingDirectory $outil
$declencheurs = @((New-ScheduledTaskTrigger -Daily -At 09:00), (New-ScheduledTaskTrigger -Daily -At 21:00))
$reglages = New-ScheduledTaskSettingsSet -StartWhenAvailable -RunOnlyIfNetworkAvailable -ExecutionTimeLimit (New-TimeSpan -Minutes 10)
$compte = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive
Register-ScheduledTask -TaskPath '\PGN\' -TaskName 'Fraicheur mises a jour' -Action $action -Trigger $declencheurs -Settings $reglages -Principal $compte
```

`-LogonType Interactive` : la tâche tourne seulement quand la session est ouverte. C'est voulu :
les clés sont protégées par DPAPI « utilisateur courant » et git utilise les identifiants de la
session. Le volume envoyé est de quelques kilo-octets (compatible avec le partage de connexion).

Contrôle : `Get-Content C:\PGN\atelier\fraicheur\fraicheur.log -Tail 20` et
`Get-ScheduledTaskInfo -TaskPath '\PGN\' -TaskName 'Fraicheur mises a jour'` (LastTaskResult 0).
Arrêt : `Disable-ScheduledTask -TaskPath '\PGN\' -TaskName 'Fraicheur mises a jour'`.

## Tests

`tests/test_update_freshness.py` (clés jetables, client python-tuf de référence, dépôt git local) :
publication v88 → 5 rafraîchissements → publication v89, acceptés à chaque étape par un client
qui suit tout et par un client resté à v88 ; un ancien timestamp rejoué est rejeté ; l'ancienne
règle (tout = séquence) est rejetée après des rafraîchissements ; snapshot re-signé seulement
sous 10 jours ; refus sous 7 jours de `targets.json` ; réservation et verrou de publication
intacts ; le lanceur ne commite que `timestamp.json` et respecte pause et délai.
