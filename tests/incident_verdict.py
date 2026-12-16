"""Merge per-method evidence. No method is inferred from a filename alone."""
from collections import Counter
import csv
from datetime import datetime
import hashlib
import json
from pathlib import Path
import sys


# A method result is evidence at its own boundary only. Retire each limit
# with the associated end-to-end witness, never on a successful mock alone.
LIMITS={
    'ARB': 'Démarrage et refus Work reproduits avant attribution. La réponse historique manque.',
    'APS': 'Contrôle du chargement et des deux écarts témoins. Exécution du complément sur le paquet à établir.',
    'AD0': 'Erreur 503, calcul puis attente reproduits. Origine de la pause GPU1 inconnue.',
    'C09': 'Arrêt et reprise provoqués. Le créneau historique ne contient pas la trace des commandes.',
    'AGC': 'Admission 8.9 testée sur hôte. Calcul sur la carte et image du paquet à établir.',
    'F08': 'Sélection et refus vérifiés sur hôte. Images livrées et matériel à vérifier.',
    'C18': 'Reprise du ZIP et préparation vérifiées sur catalogue synthétique. Le paquet historique, le clic et la relance Ubuntu restent à reproduire.',
    'D40': 'Comparaison de partitions. La réception du résultat CPU complet reste à établir.',
}


def report(out, records, rows, refs, by_id, targets, aliases, rev, base, native, here, tests):
    def methods(file):
        return records.get(file,{}).get("events",{})

    def format_new(file):
        return [k.removeprefix(Path(file).stem+".") for k in methods(file)]

    def match(file,key):
        key=aliases.get(key,key)
        if file.endswith('.cpp'):
            # These programs invoke their cases in main. Only accept exit zero.
            verdict=records.get(file,{}).get('verdict','ABSENT')
            if file=='network_work_expired_lease_test.cpp' and verdict=='ERREUR':
                log=out/'network_work_expired_lease_test.log'
                if log.exists() and records.get(by_id.get('A55'),{}).get('verdict')=='OK':
                    with log.open('rb') as raw:
                        raw.seek(max(0,log.stat().st_size-2048))
                        if b'returned non-zero exit status 2.' in raw.read():
                            return 'ÉCHEC'
            return verdict
        case=Path(file).stem+'.'+key
        return methods(file).get(case,('ABSENT',))[0]

    def aggregate(states):
        order=('ABSENT','ERREUR','XPASS','ÉCHEC','SAUT','XFAIL','OK')
        return next((k for k in order if k in states),'NON COUVERT')

    results=[]
    for code, row in rows.items():
        new=by_id.get(code)
        cases=[]
        state=[]
        if code in targets or new:
            if not new or new not in records:
                state.append('ABSENT')
            else:
                cases.append(new+'::'+' / '.join(format_new(new)))
                state.append(records[new]['verdict'])
        current=aggregate(state)
        old=[]
        for file,key in refs[code]:
            status=match(file,key)
            origin=records.get(file,{}).get('origin','')
            evidence=file+'::'+key
            if key in aliases:
                evidence+=' → '+aliases[key]
            if origin not in ('courant',''):
                evidence+=' ['+Path(origin).name+']'
            old.append(evidence+' ('+status+')')
            state.append(status)
        total=aggregate(state)
        if total=='OK' and code in LIMITS:
            total='PARTIEL'
            old.append(LIMITS[code])
        results.append((code, row.split('|')[2].strip(), current, ', '.join(cases),total,', '.join(old)))
    def table(name,head,lines):
        target=out/name
        part=target.with_suffix('.tmp')
        with part.open('w',encoding='utf-8-sig',newline='') as stream:
            writer=csv.writer(stream,delimiter='\t',lineterminator='\n')
            writer.writerow(head)
            writer.writerows(lines)
        part.replace(target)
    table('incidents.tsv',['id','incident','test M15','méthodes M15','ensemble','références'],results)
    table('fichiers.tsv',['fichier','origine','verdict','méthodes','secondes','sortie','journal'],
          ((f,r['origin'],r['verdict'],len(r['events']),r['seconds'],r.get('exit',''),Path(f).stem+'.log')
           for f,r in sorted(records.items())))
    table('methodes.tsv',['fichier','méthode','verdict','motif ou dernière ligne','journal'],
        ((f,k,v[0],v[1].strip().splitlines()[-1] if v[1].strip() else '',Path(f).stem+'.log')
         for f,r in sorted(records.items()) for k,v in r['events'].items()))
    baseline=[]
    for i,raw in enumerate(base.splitlines(),1):
        if not raw.strip(): continue
        mod=raw.split()[0]
        record=records.get(mod+'.py')
        status=record['verdict'] if record else ('AUXILIAIRE CTEST NON LANCÉ' if mod in native else 'HORS SÉLECTION')
        baseline.append((i,mod,raw[len(mod):].strip(),status,
            sum(1 for v in methods(mod+'.py').values() if v[0]=='OK'),
            sum(1 for v in methods(mod+'.py').values() if v[0]=='SAUT')))
    table('historique.tsv',['ligne','module','62031cb brut','banc','réussis','sautés'],baseline)
    focus=[r for r in results if r[0] in targets]
    current=Counter(r[2] for r in focus)
    coverage=Counter(r[4] for r in results)
    count=Counter(x[0] for r in records.values() for x in r['events'].values())
    inc=Counter(x[0] for f,r in records.items() if f in by_id.values() for x in r['events'].values())
    now=datetime.now().astimezone().isoformat()
    def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
    sources={p.name:sha(p) for p in sorted(tests.iterdir())
             if p.is_file() and p.name.startswith(('incident_','test_incident_'))}
    meta={'date':now,'head':rev,'sources':sources,'registre':sha(here/'INCIDENTS.md'),
          'base':sha(here/'base-62031cb.txt'),'commande':sys.argv,'python':sys.version,'platform':sys.platform,
          'lanceur':sha(here/'lancer.sh'),'incidents':current,'cas':inc,'total':count,'registre_entier':coverage}
    (out/'execution.json').write_text(json.dumps(meta,indent=2,ensure_ascii=False),encoding='utf8')
    md=['# PGN Horizon · verdict par incident','',f'Base {rev} · {now}', '',
        f'{len(focus)} incidents prioritaires · {dict(current)}',f'Méthodes M15 · {dict(inc)}',
        f'Tous fichiers · {len(records)} · {dict(count)}',
        f'Registre entier · {len(results)} · {dict(coverage)}','',
        'OK indique que les assertions ont réussi sur les données du banc. XFAIL signale un défaut reproduit. '
        'XPASS exige une relecture du témoin devenu vert. SAUT, ABSENT et ERREUR ne valident rien.',
        'A55 compare aussi la racine sans les séparateurs visuels U+200B. Le test Qt historique garde '
        'sa comparaison stricte. Les tests 06, 06b et 06c sont appliqués au code courant sans appliquer les correctifs. '
        'Les témoins M8, M9 et M4 tournent avec les sources des commits indiqués.','',
        'Les 29 paires F20/F22 comprennent les numéros documentés 9, 50, 868, 964, 1002 et 1087 '
        'et 23 numéros reconstitués. Les rapports et blocs simulés ne prouvent aucun versement réel. '
        'Pour le ticket 290, les hauteurs et les montants proviennent du registre, les trois écarts sont simulés.',
        'Un incident sans scénario ni méthode référencée est marqué NON COUVERT. '
        'PARTIEL signifie que le test local laisse une partie du scénario à vérifier. '
        'Un OK sur une reproduction locale ne clôt pas un incident en exploitation.','',
        'Les références conservent le verdict réel des branches et des tests historiques. Un échec ancien '
        'reste visible même si le scénario M15 correspondant réussit. Les numéros de cas sans sources complètes '
        'sont rejoués avec des données reconstruites. Aucun nœud réel ni publication.',
        'Les détails et les paramètres sont dans les fichiers JSON et les journaux de chaque module. '
        'Les références C++ sont des tests intégrés à main. Le relevé brut et son rapprochement sont dans historique.tsv.',
        '', '## Cas prioritaires', '','| Incident | Fichier et méthode | M15 | Références |',
        '|---|---|---|---|']
    for code,description,status,method,_,old in focus:
        md.append('| '+description+' | '+method.replace('|','\\|')+' | '+status+' | '+(old or '—')+' |')
    md.extend(['','## Autres cas du registre','','| Incident | Scénarios, références et limites | Verdict |','|---|---|---|'])
    for code,description,_,method,total,old in results:
        if code not in targets:
            evidence=' · '.join(x for x in (method,old) if x).replace('|','\\|')
            md.append('| '+description+' | '+(evidence or 'Aucun test cité')+' | '+total+' |')
    output=out/'VERDICTS.md'
    temp=output.with_suffix('.tmp')
    temp.write_text('\n'.join(md)+'\n',encoding='utf8')
    temp.replace(output)
    print('M15',current,inc,'Tous tests',count,output,flush=True)
    incomplete={'ABSENT','ERREUR','XPASS','ÉCHEC'}
    if any(r[4] in incomplete for r in results) or any(r['verdict'] in incomplete for r in records.values()):
        return 1
    if current['XFAIL'] or count['XFAIL'] or coverage['XFAIL']:return 2
    if coverage['NON COUVERT'] or coverage['PARTIEL']:return 1
    if count['SAUT'] or current['SAUT']:return 1
    return 0
