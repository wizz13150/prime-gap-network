# Audit CUDA du worker Turing

Le point d’entrée est `search_worker.cu`, compilé avec deux lanes, le présieve d’origine et la vérification des écarts. La fermeture des inclusions locales couvre 36 sources CUDA, branches conditionnelles comprises. Les autres exécutables CUDA du dépôt ont leurs propres contrats.

```text
R64lazy32.cuh R64lazy32_prp68.cuh barrett70-exact.cuh candidate_walk.cuh
euler96.cuh extended_columns.cuh montgomery_columns.cuh optimized_euler69.cuh
optimized_euler72.cuh optimized_euler75.cuh optimized_float80.cuh optimized_narrow_euler.cuh
optimized_pairs76_77.cuh optimized_pairs78_79.cuh optimized_pairs81_87.cuh optimized_pairs88_94.cuh
optimized_radix3.cuh optimized_radix3_upper.cuh optimized_retained95.cuh optimized_retained95_low.cuh
paired_montgomery.cuh paired_montgomery_stream.cuh perig.cuh pgn_event210.cuh
pgn_mr96.cuh pgn_periodic_presieve.cuh pgn_smallword.cuh pgn_tinywheel.cuh
radix16_euler68.cuh retained_columns.cuh search_pipeline.cuh search_worker.cu
segmented_sieve.cuh stateful-u160-live.cuh wide_math.cuh worker_diagnostics.cuh
```

| Opération ou ressource | Disponibilité sur 7.5 |
| --- | --- |
| PTX `add/addc/sub/subc/mad/madc`, retenue `.cc`, `mul` bas/haut/large, `mov`, `cvt`, `setp`, décalages et logique | Oui. Les chaînes de retenue entières et la conversion et multiplication FP32 à arrondi dirigé existent sur Turing. |
| PTX `shf.{l,r}.wrap.b32` | Oui, à partir de sm32. |
| `__ldg`, `__shfl_sync`, `__ballot_sync`, `__syncwarp`, `__syncthreads`, `__threadfence_system` | Oui. Les barrières CTA ordonnent aussi les accès à la mémoire globale. |
| `atomicAdd`, `atomicOr` sur entiers 32/64 bits en mémoire globale ou partagée | Oui. Les OR du marqueur compact s’exécutent dans la tuile partagée du CTA. |
| `cudaHostAllocMapped`, `cudaHostGetDevicePointer`, `cudaDeviceMapHost` | Oui sur un périphérique qui expose `canMapHostMemory`. Le worker vérifie ce drapeau. |
| Nœud conditionnel de graphe, `cudaGraphConditionalHandleCreate`, `cudaGraphSetConditional` | Oui. L’exemple NVIDIA CUDA Samples 12.8 inclut explicitement SM 7.5. |
| Mémoire partagée statique et dynamique | 48 Kio en statique et 64 Kio par bloc avec opt-in. Le marqueur compact demande 32 768 octets dynamiques. Le worker lit `cudaFuncGetAttributes` et vérifie que le total tient dans 65 536 octets et dans la limite de la carte avant de demander l’opt-in. |
| Registres et occupation | 65 536 registres 32 bits par SM et 32 warps résidents au plus. À 512 threads, les plafonds de 48 et 56 registres par thread représentent 24 576 et 28 672 registres avant les règles d’allocation. L’occupation et les débordements exigent la compilation et un essai matériel. |
| Instructions spécifiques à Ampere et ultérieures | Aucun usage requis de `cp.async`, BF16 ou des réductions warp introduites en 8.x dans le worker. |

[ISA PTX 12.8](https://docs.nvidia.com/cuda/archive/12.8.0/parallel-thread-execution/index.html) · [Guide CUDA 12.8](https://docs.nvidia.com/cuda/archive/12.8.0/cuda-c-programming-guide/index.html#synchronization-functions) · [Guide Turing](https://docs.nvidia.com/cuda/archive/12.8.0/turing-tuning-guide/index.html) · [Graphe conditionnel NVIDIA](https://github.com/NVIDIA/cuda-samples/blob/v12.8/Samples/3_CUDA_Features/graphConditionalNodes/README.md#supported-sm-architectures)

## Dispositions étudiées

Les estimations partent des 99 024 octets du seuil publié, dont 65 536 pour la tuile. Les accès comptés sont ceux du code, avant l’effet des caches et de la compilation. Chaque comparaison couvre le même intervalle de `2^19` cases.

| Disposition | Partagé estimé | Accès globaux aux résidus |
| --- | ---: | --- |
| `2^18`, moitié des résidus en partagé | 50 588 octets | Deux lectures de 64 bits, `invp` et `r64`, pour chacun des 3 917 premiers recalculés à chaque demi-tuile après la première de sa cohorte. Soit 15 668 lectures par intervalle courant de `2^19`. |
| `2^18`, résidus courts sur 16 bits | 65 868 octets | Aucun accès supplémentaire si tous les états tiennent en partagé. Le décalage et la phase doivent tenir ensemble dans le mot. Même en comptant les 13 états de présieve, seuls 194 mots peuvent être réduits, soit 388 octets sur les 720 requis. |
| `2^17`, tous les résidus en global | 18 536 octets | Pour quatre quarts de tuile, une lecture et une écriture de 32 bits pour chacun des 7 821 états actifs, soit 250 272 octets hors initialisation. |
| `2^18`, 7 322 états partagés, 512 premiers recalculés | 64 208 octets | 1 024 lectures de 64 bits par demi-tuile après la première de sa cohorte, soit 2 048 par intervalle courant de `2^19`. |

Le choix garde un état local pour les premiers dont les coups sont les plus denses. Pour chacun des 512 derniers, le marqueur reconstruit le premier coup depuis le reste exact de `origine + 1` modulo le premier. `t_fastmod64` réduit les deux mots de l’origine et combine leurs restes avec `2^64 mod p`. Les 16 cohortes conservent chacune `2^24` cases contiguës, avec 64 tuiles de 4 096 mots. Les incréments des phases des masques suivent les nouvelles tailles. Les barrières du bloc synchronisent le zéro, les OR et la copie finale.

Le premier candidat marquait directement en global. Il écrivait les 8 192 mots pour les mettre à zéro, puis relisait et réécrivait les 8 192 mots lors de la passe finale. Cela faisait 196 608 octets par `2^19` cases, auxquels s’ajoutaient les OR atomiques globaux. Le candidat compact ne fait qu’écrire les 8 192 mots finaux en global, soit 65 536 octets. Les OR restent en partagé. Les tables d’événements et de tâches sont parcourues deux fois sur la même plage et les 512 premiers recalculés ajoutent le coût indiqué ci-dessus. L’ampleur de ces échanges avec la VRAM dépendra des caches.

`test_bitmap_layout.py` compare sur CPU chaque mot de deux fenêtres comportant au total 2 097 152 cases. Le modèle des deux dispositions lit les masques de la source CUDA. Un oracle indépendant énumère les multiples puis les projette dans la roue de 30. L’essai couvre un coup à la dernière case d’une tuile, une retenue entre mots de l’origine, et vérifie les destinations des 1 024 tuiles d’un bitmap entier. Il vérifie également les constantes et les appels de phases dans les sources préparées. Les attributs du noyau compilé et la comparaison sur GPU font l’objet du protocole de qualification.

## Budget VRAM

Le plan réserve `(K+1) × 128 Mio` de bitmaps, 1 914 316 octets de tables fixes, 81 980 octets de sorties et de suivi par descripteur, et 128 Mio de marge CUDA. La préparation du profil soustrait aussi 512 Mio pour l’écran et les autres usages au budget libre observé.

| Profil | Octets requis pour un descripteur | Gio, hors réserve d’écran |
| --- | ---: | ---: |
| K8 | 1 344 173 576 | 1,252 |
| K16 | 2 417 915 400 | 2,252 |
| K32 | 4 565 399 048 | 4,252 |
| K64 | 8 860 366 344 | 8,252 |

Le calcul du profil constitue un plafond de préparation. Le plan CUDA doit encore valider la longueur du ticket et la mémoire libre au moment du lancement.
