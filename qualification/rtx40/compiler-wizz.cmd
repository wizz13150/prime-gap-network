@echo off
rem R40 : compile l'image RTX 40 sur WIZZ. N'utilise pas la carte graphique. Priorite basse, un seul coeur, 13 minutes environ.
rem A lancer depuis le dossier neuf de l'essai (dossier_wizz.py), jamais dans l'installation d'Horizon.
setlocal
cd /d "%~dp0..\.."
set "PYTHON=%LOCALAPPDATA%\Programs\Python\Python310\python.exe"
set "NVCC=C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8\bin\nvcc.exe"
set "MSVC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.36.32532\bin\Hostx64\x64"
if exist "EngineRuntime\bin\prime-gap-worker-sm89-k64.exe" echo L'image existe deja, rien n'est refait.& exit /b 1
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" 10.0.26100.0 -vcvars_ver=14.36 > compilation.log 2>&1
if errorlevel 1 echo Compilateur Visual Studio introuvable, voir compilation.log& exit /b 1
echo Debut %TIME%
start "" /low /b /wait "%PYTHON%" -X utf8 -B tools\build_native_cuda.py --architectures 89 --output EngineRuntime\bin --proof-runtime EngineRuntime\lib\proof\windows --nvcc "%NVCC%" --host-compiler "%MSVC%" >> compilation.log 2>&1
if errorlevel 1 echo ECHEC de la compilation, voir compilation.log& exit /b 1
echo Fin %TIME%
certutil -hashfile EngineRuntime\bin\prime-gap-worker-sm89-k64.exe SHA256
