#!/usr/bin/env python3
# essai_fourche.py : essai reel de la regle NC "le portefeuille l'emporte" sur un noeud de banc isole (WSL).
# Usage : python3 essai_fourche.py <riecoind AVANT la regle> <riecoind APRES la regle> <riecoin-cli>
# Un seul noeud, 127.0.0.1, aucun pair, donnees en memoire (/dev/shm/nc-fourche), genese du banc du plan 81.
# Les preuves sont de vraies signatures du portefeuille du noeud (signmessage), comme celles d'Horizon.
import base64, hashlib, json, os, secrets, shutil, subprocess, sys, time, urllib.error, urllib.request

AVANT, APRES, CLI = sys.argv[1:4]
D, PORT, RPC = '/dev/shm/nc-fourche', 29261, 29361
WALLET = 'nc'
PREFIX = 'PGN/SOCIAL/IDENTITY-LINK'
PROFILE = 'credit_verified_activity_to_profile'
ZERO = '0' * 64
checks = 0


def rpc(method, params=None, wallet=False, timeout=60):
    url = 'http://127.0.0.1:%d/' % RPC + ('wallet/' + WALLET if wallet else '')
    body = json.dumps({'jsonrpc': '1.0', 'id': 1, 'method': method, 'params': params or []}).encode()
    request = urllib.request.Request(url, data=body, headers={
        'Authorization': 'Basic ' + base64.b64encode(b'banc:banc').decode(), 'Content-Type': 'application/json'})
    try:
        answer = json.load(urllib.request.urlopen(request, timeout=timeout))
    except urllib.error.HTTPError as error:
        answer = json.load(error)
    if answer.get('error'):
        raise RuntimeError('%s : %s' % (method, answer['error']))
    return answer['result']


def start(binary):
    subprocess.check_call([binary, '-testnet', '-daemon', '-datadir=' + D, '-port=%d' % PORT, '-rpcport=%d' % RPC,
                           '-rpcbind=127.0.0.1', '-rpcallowip=127.0.0.1', '-rpcuser=banc',
                           '-rpcpassword=banc', '-listen=0', '-dnsseed=0', '-fixedseeds=0', '-discover=0',
                           '-listenonion=0', '-natpmp=0', '-connect=0', '-fallbackfee=0.0001'],
                          stdout=subprocess.DEVNULL)
    for _ in range(90):
        try:
            rpc('getblockcount', timeout=5)
            return
        except Exception:
            time.sleep(1)
    raise SystemExit('le noeud ne repond pas')


def stop():
    try:
        rpc('stop')
    except Exception:
        pass
    for _ in range(90):
        alive = subprocess.run(['pgrep', '-f', 'datadir=' + D], capture_output=True).returncode == 0
        if not alive:
            return
        time.sleep(1)
    raise SystemExit("le noeud ne s'arrete pas")


def submit(raw):
    # L'admission est asynchrone : le Core repond "queued", puis rend l'etat final a la meme demande.
    result = {}
    for _ in range(400):
        result = rpc('submitsocialdisplaylink', [raw])
        if result.get('state') != 'queued':
            break
        time.sleep(0.05)
    return result


def require(okay, what):
    global checks
    checks += 1
    if not okay:
        raise SystemExit('ECHEC %d : %s' % (checks, what))
    print('  ok  ' + what)


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'))


def sha(text):
    return hashlib.sha256(text.encode()).hexdigest()


class Key:
    def __init__(self):
        self.address = rpc('getnewaddress', ['', 'bech32'], True)
        self.script = rpc('getaddressinfo', [self.address], True)['scriptPubKey']
        assert self.script.startswith('0014') and len(self.script) == 44

    def sign(self, message):
        return rpc('signmessage', [self.address, message], True)


class Bench:
    reversed_id = False

    def operator_id(self, key):
        digest = hashlib.sha256(bytes.fromhex(key.script)).digest()
        return (digest[::-1] if self.reversed_id else digest).hex()

    def certificate(self, action, social, operator, previous, authorizer=None):
        statement = dict(v=2, genesis=self.genesis, origin='pgn-social://' + self.genesis, scope=PROFILE, action=action,
                         social_script=social.script, operator_script=operator.script,
                         operator_id=self.operator_id(operator), anchor_hash=self.anchor, anchor_height=self.height,
                         previous_link=previous, nonce=secrets.token_hex(32))
        event = sha(PREFIX + '-ID/2\n' + canonical(statement))
        payload = canonical(dict(event_id=event, statement=statement))
        cert = dict(statement=statement, social_proof='', operator_proof='', authorizer_script='', authorization_proof='')
        if action == 'bind':
            cert['social_proof'] = social.sign(PREFIX + '/SOCIAL-CONSENT/2\n' + payload)
            cert['operator_proof'] = operator.sign(PREFIX + '/OPERATOR-CONSENT/2\n' + payload)
        else:
            cert['authorizer_script'] = authorizer.script
            cert['authorization_proof'] = authorizer.sign(PREFIX + '/STATE-TRANSITION/2\n' + payload)
        return canonical(cert), event

    def admit(self, raw, what):
        result = submit(raw)
        if result.get('state') not in ('accepted_local', 'pending_context'):
            raise SystemExit('ECHEC : %s refuse : %s' % (what, json.dumps(result)))
        return result

    def head(self, operator):
        return rpc('getpgnprofilebinding', [self.operator_id(operator)])


def scenario_thief_last(b, operator, old, new):
    b1, id1 = b.certificate('bind', old, operator, ZERO)
    renew, idr = b.certificate('bind', new, operator, id1)
    thief, idt = b.certificate('withdraw', old, operator, id1, authorizer=old)
    for raw, what in ((b1, 'premier lien'), (renew, 'nouveau code'), (thief, "retrait signe par l'ancien code")):
        b.admit(raw, what)
    return idr, thief


def main():
    shutil.rmtree(D, ignore_errors=True)
    os.makedirs(D)
    b = Bench()
    try:
        # ---- Avant la regle : le voleur gele le profil.
        print('== Core AVANT la regle')
        start(AVANT)
        rpc('createwallet', {'wallet_name': WALLET, 'load_on_startup': True})
        b.genesis = rpc('getblockhash', [0])
        # Sur le banc, les blocs de demarrage ne sont pas des blocs Gold : le classement du Core ne se construit
        # pas avec eux ("Accepted Gold block is missing its winning gap"). L'essai reste donc a la genese du banc.
        b.height = 0
        b.anchor = rpc('getblockhash', [b.height])
        print('  genese du banc %s, ancre hauteur %d' % (b.genesis[:16], b.height))
        require(not rpc('getpeerinfo'), 'aucun pair : noeud isole')
        old_code, new_code = Key(), Key()
        miner_m = Key()
        # Trouver comment le Core ecrit l'identifiant du mineur (empreinte du script, a l'endroit ou a l'envers).
        probe, _ = b.certificate('bind', old_code, Key(), ZERO)
        first = submit(probe)
        if first.get('state') == 'rejected':
            b.reversed_id = True
            probe, _ = b.certificate('bind', old_code, Key(), ZERO)
            first = submit(probe)
        require(first.get('state') in ('accepted_local', 'pending_context'), 'un premier lien signe est admis (%s %s)' % (first.get('state'), first.get('reason', '')))
        idr_m, thief_m = scenario_thief_last(b, miner_m, old_code, new_code)
        state = b.head(miner_m)
        require(state['state'] == 'conflict', "ancien Core : le retrait de l'ancien code gele le profil (conflict)")
        stop()

        # ---- Apres la regle, sur les memes donnees : les marques sont recalculees a l'ouverture.
        print('== Core APRES la regle, memes donnees')
        start(APRES)
        state = b.head(miner_m)
        require(state['state'] == 'linked' and state.get('certificate_id') == idr_m and state.get('profile_script') == new_code.script,
                'donnees existantes : le profil suit le nouveau code, sans rien refaire')
        require(b.admit(thief_m, 'retrait rejoue')['state'] in ('accepted_local', 'pending_context') and b.head(miner_m).get('certificate_id') == idr_m,
                'rejouer le retrait du voleur ne change rien')

        print('== Le voleur passe en premier')
        k = Key()
        b1, id1 = b.certificate('bind', old_code, k, ZERO)
        thief, idt = b.certificate('withdraw', old_code, k, id1, authorizer=old_code)
        renew, idr = b.certificate('bind', new_code, k, id1)
        b.admit(b1, 'lien'); b.admit(thief, 'retrait du voleur')
        require(b.head(k)['state'] == 'withdrawn', 'sans fourche, un retrait en tete reste un retrait')
        b.admit(renew, 'nouveau code')
        state = b.head(k)
        require(state['state'] == 'linked' and state.get('certificate_id') == idr, "le nouveau code l'emporte meme arrive apres le voleur")
        miner_first = (k, idr)

        print('== Plusieurs branches du voleur')
        k = Key()
        b1, id1 = b.certificate('bind', old_code, k, ZERO)
        b.admit(b1, 'lien')
        for n in range(3):
            raw, _ = b.certificate('withdraw', old_code, k, id1, authorizer=old_code)
            b.admit(raw, 'retrait du voleur %d' % (n + 1))
        require(b.head(k)['state'] == 'conflict', 'sans preuve du portefeuille, la fourche reste un conflit')
        renew, idr = b.certificate('bind', new_code, k, id1)
        b.admit(renew, 'nouveau code')
        state = b.head(k)
        require(state['state'] == 'linked' and state.get('certificate_id') == idr, 'le nouveau code, 4e branche, sort le profil du conflit')
        miner_many = (k, idr)

        print('== Deux branches signees par le portefeuille')
        k = Key()
        b1, id1 = b.certificate('bind', old_code, k, ZERO)
        b.admit(b1, 'lien')
        for other in (new_code, Key()):
            raw, _ = b.certificate('bind', other, k, id1)
            b.admit(raw, 'nouveau code concurrent')
        require(b.head(k)['state'] == 'conflict', 'deux nouveaux codes signes par le portefeuille : conflit, personne ne choisit a sa place')
        miner_two = k

        print('== Retrait du mineur contre retrait du profil')
        k = Key()
        b1, id1 = b.certificate('bind', old_code, k, ZERO)
        b.admit(b1, 'lien')
        by_profile, _ = b.certificate('withdraw', old_code, k, id1, authorizer=old_code)
        by_miner, idw = b.certificate('withdraw', old_code, k, id1, authorizer=k)
        b.admit(by_profile, 'retrait du profil'); b.admit(by_miner, 'retrait du mineur')
        state = b.head(k)
        require(state['state'] == 'withdrawn' and state.get('certificate_id') == idw, 'le retrait signe par le mineur fait foi')
        miner_withdraw = (k, idw)

        print('== Deux retraits du profil, puis le portefeuille tranche')
        k = Key()
        b1, id1 = b.certificate('bind', old_code, k, ZERO)
        b.admit(b1, 'lien')
        wa, ida = b.certificate('withdraw', old_code, k, id1, authorizer=old_code)
        wb, _ = b.certificate('withdraw', old_code, k, id1, authorizer=old_code)
        b.admit(wa, 'retrait a'); b.admit(wb, 'retrait b')
        require(b.head(k)['state'] == 'conflict', 'deux retraits du profil : conflit')
        again, idg = b.certificate('bind', new_code, k, ida)
        b.admit(again, 'nouveau lien sous le retrait a')
        state = b.head(k)
        require(state['state'] == 'linked' and state.get('certificate_id') == idg, 'un lien du portefeuille sous une branche la fait gagner')
        miner_later = (k, idg)

        print('== Apres un redemarrage')
        stop()
        start(APRES)
        require(b.head(miner_m).get('certificate_id') == idr_m, 'donnees migrees : meme tete')
        require(b.head(miner_first[0]).get('certificate_id') == miner_first[1], 'voleur en premier : meme tete')
        require(b.head(miner_many[0]).get('certificate_id') == miner_many[1], 'plusieurs branches : meme tete')
        require(b.head(miner_two)['state'] == 'conflict', 'deux branches du portefeuille : toujours conflit')
        require(b.head(miner_withdraw[0]).get('certificate_id') == miner_withdraw[1], 'retrait du mineur : meme tete')
        require(b.head(miner_later[0]).get('certificate_id') == miner_later[1], 'lien tardif : meme tete')

        print("== Retour d'un ancien Core, puis du nouveau")
        stop()
        start(AVANT)
        k = Key()
        idr_back, _ = scenario_thief_last(b, k, old_code, new_code)
        require(b.head(k)['state'] == 'conflict', 'ancien Core : rouvre la base et gele encore (pas de marque)')
        stop()
        start(APRES)
        state = b.head(k)
        require(state['state'] == 'linked' and state.get('certificate_id') == idr_back, "nouveau Core : rattrape les preuves admises par l'ancien")
        require(b.head(miner_m).get('certificate_id') == idr_m, 'et garde les autres profils')
        require(not rpc('getpeerinfo'), 'toujours aucun pair')
        print('REUSSI : %d verifications' % checks)
    finally:
        stop()
        shutil.rmtree(D, ignore_errors=True)


main()
