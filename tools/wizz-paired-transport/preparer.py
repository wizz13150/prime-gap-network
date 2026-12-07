"""Fabrique pgn-paired-transport.py a partir de la version livree."""
from pathlib import Path

ici = Path(__file__).resolve().parent
s = (ici / "livre.py").read_text(encoding="utf-8")


def sub(a, b):
    global s
    assert s.count(a) == 1, (s.count(a), a)
    s = s.replace(a, b)


sub('    recovery = peer + "/work-h40-miner-recovery"\n', '    recovery = peer + "/mineur"\n')
sub('    executable = peer + "/beta56-signed-worker/pgn-light-worker.exe"\n', '    executable = recovery + "/pgn-light-worker.exe"\n')
sub('    launcher = recovery + "/run-beta56-signed-alex-primary.py"\n', '    launcher = recovery + "/lanceur.py"\n')
# Aucun verrou de version : le mineur present dans ce dossier est le bon, on le met a jour en le remplacant.
for verrou in ("launcher_sha", "worker_sha"):
    debut = s.index(f"    {verrou} = "); s = s[:debut] + s[s.index(chr(10), debut) + 1:]
for depart in ("if((Get-FileHash -LiteralPath $worker)", "$expectedLauncherHash=", "if((Get-FileHash -LiteralPath $launcher)"):
    debut = s.index(depart); s = s[:debut] + s[s.index(chr(10), debut) + 1:]
# Un PID repris par un autre programme (apres un redemarrage de WIZZ) veut dire que le mineur ne tourne plus.
sub("if($miner -and $miner.ExecutablePath -ne $worker){{throw 'A different process holds the recorded PID'}}\n",
    "if($miner -and $miner.ExecutablePath -ne $worker){{$miner=$null}}\n")
# Le lanceur remet le journal a zero quand il devient trop gros : reprendre alors au debut.
sub('                complete = (buffer + data).split(b"\\n")\n',
    '                if not data and files.stat(log).st_size < stream.tell():\n'
    '                    stream.seek(0)\n'
    '                    buffer, size = b"", 0\n'
    '                    continue\n'
    '                complete = (buffer + data).split(b"\\n")\n')
(ici / "pgn-paired-transport.py").write_text(s, encoding="utf-8", newline="\n")
