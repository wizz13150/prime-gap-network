# Qualification du marqueur compact

Utiliser une copie de qualification hors de l’installation Horizon, avec les exécutables dans `bin` et le moteur de preuve publié dans `lib/proof/<plateforme>`. Chaque commande `capture` travaille sur un seul UUID CUDA et refuse une carte déjà occupée. L’essai des bitmaps et la commande `compare` tournent sans GPU.

## Construire et vérifier les images

Depuis la racine du dépôt, `PROOF_RUNTIME` désigne le répertoire du moteur publié qui contient `manifest.json`. Construire les deux exécutables dans des répertoires distincts. Le constructeur prépare les mêmes sources du marqueur compact dans les deux cas, puis cible la capacité demandée.

```text
python -B qualification/turing/test_bitmap_layout.py -v
python -B tools/build_native_cuda.py --architectures 75 --proof-runtime PROOF_RUNTIME --output TURING/bin
python -B tools/build_native_cuda.py --turing-test-sm86 --proof-runtime PROOF_RUNTIME --output ESSAI_3090/bin
cuobjdump --list-elf TURING/bin/prime-gap-worker-sm75-k64.exe
cuobjdump --list-elf ESSAI_3090/bin/prime-gap-worker-sm86-turing-test-k64.exe
cuobjdump --dump-resource-usage TURING/bin/prime-gap-worker-sm75-k64.exe
cuobjdump --dump-resource-usage ESSAI_3090/bin/prime-gap-worker-sm86-turing-test-k64.exe
```

Conserver le JSON de chaque construction, la liste des cubins et les ressources de `pgn_graph_mark`. Les cubins attendus sont `sm_75` et `sm_86`. L’empreinte `source_manifest_sha256` doit coïncider entre les deux constructions. À l’exécution, relever dans les journaux `static_shared`, `dynamic_shared=32768` et `tiles_per_cohort=64`. Le total réel de mémoire partagée du marqueur doit être inférieur ou égal à 65 536 octets.

## Comparaison sur RTX 3090

Sur la RTX 3090 de qualification, capturer d’abord la référence publiée `prime-gap-worker-sm86-k64`, puis le worker `prime-gap-worker-sm86-turing-test-k64`. Le script vérifie le SHA-256 publié de la référence, contrôle la capacité physique 8.6 et désactive la compilation PTX à la volée. L’essai compare tous les écarts des deux builds sur la carte 8.6. Une exécution sur une vraie carte 7.5 reste nécessaire pour qualifier son cubin, ses ressources et ses temps de ticket et d’audit.

```text
python -B qualification/turing/verifier_justesse.py capture reference --worker BASE/bin/prime-gap-worker-sm86-k64.exe --gpu GPU-… --output reference
python -B qualification/turing/verifier_justesse.py capture test-sm86 --worker ESSAI_3090/bin/prime-gap-worker-sm86-turing-test-k64.exe --gpu GPU-… --output essai-3090
python -B qualification/turing/verifier_justesse.py compare reference/resultat.json essai-3090/resultat.json --candidate-role test-sm86
```

## Qualification sur une carte 7.5

1. Dans la copie de qualification, donner une copie identique du binaire sm75 au nom qui porte le profil testé, par exemple `prime-gap-worker-sm75-k16.exe`.
2. Capturer le candidat pour ce profil. Le script vérifie le GPU et le profil déclaré et fait un autotest. Il calcule ensuite les 29 plages de l’essai RTX 40, la plage de 64 billions et le ticket de 250 billions. Le journal de chaque plage doit confirmer son parcours intégral et tous les écarts doivent être vérifiés.
3. Comparer `resultat.json` avec le reçu de référence. Les triplets entiers `(borne basse, borne haute, écart)` sont triés et comparés exactement. Conserver les journaux, les reçus, les identités des cartes et la liste des cubins. Refaire l’essai avec chaque profil destiné à être disponible sur les capacités VRAM correspondantes. Le code `0` de `capture` confirme la capture complète. Pour `compare`, `0` confirme l’égalité de toutes les plages. Le code `1` signale un échec, un écart ou une preuve incomplète.

```text
python -B qualification/turing/verifier_justesse.py capture candidate --worker TURING/bin/prime-gap-worker-sm75-k16.exe --gpu GPU-… --output turing-k16
python -B qualification/turing/verifier_justesse.py compare reference/resultat.json turing-k16/resultat.json
```

Sous Linux, retirer `.exe` des noms de fichiers et utiliser `python3`.
