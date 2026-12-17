"""17 Dec 2026 (Robert, Beta 130). After a chain change the computer holds no miner key yet.

Without an issuer the miner creates this key itself when it starts (desktop_light_worker.work_identity), so
Horizon must let it start. Asking for a key first waited forever. The two real conditions of main.cpp run here.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

import incident_native as native

CPP = """
#include <QFileInfo>
#include <QString>
#include <QFile>
#include <functional>
#include <iostream>
#include <optional>
struct Device {QString deviceId;};
int main(int count,char** values){
 if(count!=2)return 2;
 const QString folder=QString::fromLocal8Bit(values[1]);
 const auto run=[&](const char* name,bool issuerFreeChain,bool paired,bool key){
  const std::optional<int> pairedWallet=paired?std::optional<int>(1):std::nullopt;
  const QString localWorkKey=folder+(key?"/held":"/missing");
  if(key){QFile file(localWorkKey);if(!file.open(QIODevice::WriteOnly))return;}
  /* AUTOMATIC */
  const Device value{"GPU"};const Device* device=&value;
  const auto button=[localWorkKey,/* CAPTURE */,device](const QString& deviceId,bool on){
   if(/* REFUSED */)return false;
   return true;
  };
  std::cout<<name<<' '<<firstRunWallet()<<' '<<button("GPU",true)<<'\\n';
  Q_UNUSED(issuerFreeChain);
 };
 run("new_chain",true,false,false);
 run("same_chain",true,false,true);
 run("issued_chain",false,false,false);
 run("paired",false,true,false);
}
"""


def starts():
    main = (native.ROOT / 'src/app/main.cpp').read_text(encoding='utf-8')
    automatic = re.search(r'const std::function<bool\(\)> firstRunWallet=.*?isFile\(\);\};', main, re.S)[0]
    capture = re.search(r'localWorkKey,(needsLocalWallet=[^,\]]+),major,', main)[1]
    refused = re.search(r'if\((on&&deviceId==device->deviceId&&needsLocalWallet.*?isFile\(\))\)\{', main)[1]
    source = (CPP.replace('/* AUTOMATIC */', automatic).replace('/* CAPTURE */', capture)
              .replace('/* REFUSED */', refused))
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp).resolve()
        path = folder / 'miner-key.cpp'
        path.write_text(source, encoding='utf-8')
        exe, env = native.build(path, folder)
        out = subprocess.check_output([exe, str(folder)], cwd=folder, env=env, timeout=30, text=True)
    return {name: (automatic == '1', button == '1')
            for name, automatic, button in (line.split() for line in out.splitlines())}


class MinerKeyOnANewChain(unittest.TestCase):
    def test_the_miner_starts_and_creates_its_key(self):
        got = starts()
        self.assertEqual(got['new_chain'], (True, True), "no automatic start, or the GPU button is refused")
        self.assertEqual(got['same_chain'], (True, True))
        self.assertEqual(got['paired'], (True, True))
        # With an issuer the worker cannot create the key: the address is still asked for first.
        self.assertEqual(got['issued_chain'], (False, False))


if __name__ == '__main__':
    unittest.main()
