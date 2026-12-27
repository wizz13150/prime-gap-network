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
| `atomicAdd`, `atomicOr` sur entiers 32/64 bits en mémoire globale ou partagée | Oui. L’OR du marqueur emploie la mémoire globale en sm75. |
| `cudaHostAllocMapped`, `cudaHostGetDevicePointer`, `cudaDeviceMapHost` | Oui sur un périphérique qui expose `canMapHostMemory`. Le worker vérifie ce drapeau. |
| Nœud conditionnel de graphe, `cudaGraphConditionalHandleCreate`, `cudaGraphSetConditional` | Oui. L’exemple NVIDIA CUDA Samples 12.8 inclut explicitement SM 7.5. |
| Mémoire partagée statique et dynamique | 48 Kio en statique et 64 Kio par bloc avec opt-in. Les 65 536 octets dynamiques s’ajoutaient à environ 33 Kio statiques. En 7.5, chaque CTA marque sa tuile de sortie en place, avec 0 octet dynamique. Le worker contrôle la taille statique produite par le compilateur. |
| Registres et occupation | 65 536 registres 32 bits par SM et 32 warps résidents au plus. À 512 threads, les plafonds de 48 et 56 registres par thread représentent 24 576 et 28 672 registres avant les règles d’allocation. L’occupation et les débordements exigent la compilation et un essai matériel. |
| Instructions spécifiques à Ampere et ultérieures | Aucun usage requis de `cp.async`, BF16 ou des réductions warp introduites en 8.x dans le worker. |

[ISA PTX 12.8](https://docs.nvidia.com/cuda/archive/12.8.0/parallel-thread-execution/index.html) · [Guide CUDA 12.8](https://docs.nvidia.com/cuda/archive/12.8.0/cuda-c-programming-guide/index.html#synchronization-functions) · [Guide Turing](https://docs.nvidia.com/cuda/archive/12.8.0/turing-tuning-guide/index.html) · [Graphe conditionnel NVIDIA](https://github.com/NVIDIA/cuda-samples/blob/v12.8/Samples/3_CUDA_Features/graphConditionalNodes/README.md#supported-sm-architectures)

Le CTA propriétaire écrit dans les 8 192 mots de sa tuile. Les barrières séparent le zéro initial, les OR atomiques et la passe finale. Le graphe conserve la dépendance qui précède la lecture des résultats. L’égalité d’adressage et la couverture ont été contrôlées sur CPU pour 52 configurations. La vitesse et l’égalité des écarts restent à mesurer sur GPU.

## Budget VRAM

Le plan réserve `(K+1) × 128 Mio` de bitmaps, 1 914 316 octets de tables fixes, 81 980 octets de sorties et de suivi par descripteur, et 128 Mio de marge CUDA. La préparation du profil soustrait aussi 512 Mio pour l’écran et les autres usages au budget libre observé.

| Profil | Octets requis pour un descripteur | Gio, hors réserve d’écran |
| --- | ---: | ---: |
| K8 | 1 344 173 576 | 1,252 |
| K16 | 2 417 915 400 | 2,252 |
| K32 | 4 565 399 048 | 4,252 |
| K64 | 8 860 366 344 | 8,252 |

Le calcul du profil constitue un plafond de préparation. Le plan CUDA doit encore valider la longueur du ticket et la mémoire libre au moment du lancement.
