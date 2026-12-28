@echo off
rem Compile sur WIZZ une image du marqueur compact (RTX 20, GTX 16). N'utilise pas la carte graphique. Priorite basse, un seul coeur.
rem   compiler-wizz.cmd 75      l'image livree, TURING\bin
rem   compiler-wizz.cmd essai   la meme pour une RTX 3090, ESSAI_3090\bin (protocole.md)
rem Les deux peuvent tourner ensemble. A lancer depuis un dossier neuf, jamais dans l'installation d'Horizon.
setlocal
cd /d "%~dp0..\.."
if "%1"=="75" (set "CIBLE=--architectures 75" & set "SORTIE=TURING\bin" & set "IMAGE=prime-gap-worker-sm75-k64.exe") else if "%1"=="essai" (set "CIBLE=--turing-test-sm86" & set "SORTIE=ESSAI_3090\bin" & set "IMAGE=prime-gap-worker-sm86-turing-test-k64.exe") else (echo compiler-wizz.cmd 75 ou essai& exit /b 1)
set "PYTHON=%LOCALAPPDATA%\Programs\Python\Python310\python.exe"
set "NVCC=C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8\bin\nvcc.exe"
set "MSVC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.36.32532\bin\Hostx64\x64"
if exist "%SORTIE%\%IMAGE%" echo L'image existe deja, rien n'est refait.& exit /b 1
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" 10.0.26100.0 -vcvars_ver=14.36 > compilation-%1.log 2>&1
if errorlevel 1 echo Compilateur Visual Studio introuvable, voir compilation-%1.log& exit /b 1
echo Debut %TIME%
start "" /low /b /wait "%PYTHON%" -X utf8 -B tools\build_native_cuda.py %CIBLE% --output %SORTIE% --proof-runtime EngineRuntime\lib\proof\windows --nvcc "%NVCC%" --host-compiler "%MSVC%" > construction-%1.log 2>&1
if errorlevel 1 echo ECHEC de la compilation, voir construction-%1.log& exit /b 1
echo Fin %TIME%
certutil -hashfile %SORTIE%\%IMAGE% SHA256
