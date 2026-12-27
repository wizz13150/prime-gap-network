# Qualification de l’image sm75

Utiliser une copie de qualification hors de l’installation Horizon, avec les exécutables dans `bin` et le moteur de preuve publié dans `lib/proof/<plateforme>`. Arrêter le minage manuellement avant les mesures. Chaque commande `capture` travaille sur un seul UUID CUDA et refuse une carte déjà occupée. La commande `compare` tourne sans GPU.

1. Sur une carte 8.6, capturer la référence publiée `prime-gap-worker-sm86-k64`. Le script vérifie son SHA-256 selon l’OS.
2. Examiner l’image candidate avec `cuobjdump --list-elf`. Les cubins du worker doivent cibler `sm_75`. Dans la copie de qualification seulement, donner une copie identique du binaire sm75 au nom qui porte le profil testé, par exemple `prime-gap-worker-sm75-k16.exe`.
3. Sur une vraie carte 7.5, capturer le candidat pour le profil testé. Le script désactive la compilation PTX à la volée, vérifie le GPU et le profil déclaré et fait un autotest. Il calcule ensuite les 29 plages de l’essai RTX 40, la plage de 64 billions et le ticket de 250 billions. Le journal de chaque plage doit confirmer son parcours intégral et tous les écarts doivent être vérifiés.
4. Comparer les deux fichiers `resultat.json`. Les triplets entiers `(borne basse, borne haute, écart)` sont triés et comparés exactement. Conserver les journaux, les deux reçus, les identités des cartes et la liste des cubins. Refaire l’essai avec chaque profil destiné à être disponible et tester les profils sur les capacités VRAM correspondantes. Le code `0` de `capture` confirme la capture complète. Pour `compare`, `0` confirme l’égalité de toutes les plages. Le code `1` signale un échec, un écart ou une preuve incomplète.

```text
python -B qualification/turing/verifier_justesse.py capture reference --worker BASE/bin/prime-gap-worker-sm86-k64.exe --gpu GPU-… --output reference
python -B qualification/turing/verifier_justesse.py capture candidate --worker TURING/bin/prime-gap-worker-sm75-k16.exe --gpu GPU-… --output turing-k16
python -B qualification/turing/verifier_justesse.py compare reference/resultat.json turing-k16/resultat.json
```

Sous Linux, retirer `.exe` des noms de fichiers et utiliser `python3`.

## Essai PTX distinct sur RTX 3090

Préparer un exécutable de laboratoire à partir des mêmes sources préparées pour Turing. Garder `PGN_RELEASE_BUILD_ARCH=75` et tous les réglages de géométrie Turing. Dans cette copie d’essai, remplacer uniquement le test hôte de la capacité physique 7.5 par un test 8.6. Utiliser les indicateurs du constructeur sm75 en remplaçant `-gencode=arch=compute_75,code=sm_75` par `-gencode=arch=compute_75,code=compute_75`. Le pilote peut recompiler et lier le PTX relogeable. La liaison implicite des objets LTO ne lui est pas accessible.

Vérifier la présence de PTX `compute_75` avec `cuobjdump --dump-ptx` (la directive PTX est `.target sm_75`). Exécuter uniquement cet artefact de laboratoire sur la 3090 dédiée avec `CUDA_FORCE_PTX_JIT=1`, `CUDA_DISABLE_PTX_JIT=0` et `CUDA_CACHE_DISABLE=1`. Remettre ensuite ces variables à leur état initial. Reprendre les mêmes plages et comparer les mêmes triplets avec la référence. Cet essai vérifie les résultats des sources Turing compilées à la volée pour 8.6. La qualification ci-dessus couvre le cubin final et les ressources matérielles de 7.5.

[Compatibilité Ampere et JIT PTX](https://docs.nvidia.com/cuda/ampere-compatibility-guide/index.html#application-compatibility-on-ampere) · [Liaison JIT avec nvcc 12.8](https://docs.nvidia.com/cuda/archive/12.8.0/cuda-compiler-driver-nvcc/index.html#jit-linking-support) · [Variables CUDA 12.8](https://docs.nvidia.com/cuda/archive/12.8.0/cuda-c-programming-guide/index.html#env-vars)
