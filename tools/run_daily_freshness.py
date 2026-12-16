"""Daily runner: fetch main, renew update freshness, commit only metadata, push.

    run_daily_freshness.py --repo <git checkout> --keys <publisher key dir> --log <file>
                           [--deps <python-tuf deps dir>] [--channel <path in repo>]
                           [--min-hours 20] [--pause-file <file>] [--no-push] [--dry-run]

The checkout's working tree, index and branches are never touched: the channel
metadata is read from the freshly fetched <remote>/main, refreshed in a private
temporary directory (tools/refresh_update_freshness.py), committed with a
temporary index (git commit-tree) on top of that fetched commit, and pushed to
main with --force-with-lease=refs/heads/main:<fetched commit>. A release or
another push in between makes the push fail instead of overwriting anything.

Exit codes: 0 renewed / skipped, 2 refused (a release is needed), 1 error.
"""
from datetime import datetime,timedelta,timezone
from pathlib import Path
import argparse
import os
import subprocess
import sys
import tempfile

CHANNEL='updates/gold-testnet-1b003fb550073a25/metadata'
GIT_ENV=dict(GIT_TERMINAL_PROMPT='0',GCM_INTERACTIVE='never')


class RunnerError(RuntimeError):
    pass


class Log:
    def __init__(self,path):self.path=Path(path)if path else None
    def __call__(self,message):
        line=f'{datetime.now(timezone.utc):%Y-%m-%dT%H:%M:%SZ} {message}'
        print(line,flush=True)
        if self.path:
            self.path.parent.mkdir(parents=True,exist_ok=True)
            with self.path.open('a',encoding='utf-8')as stream:stream.write(line+'\n')


def git(repo,*args,data=None,env=None):
    result=subprocess.run(['git','-C',str(repo),*args],input=data,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                          env=dict(os.environ,**GIT_ENV,**(env or {})))
    if result.returncode:
        raise RunnerError(f'git {args[0]} failed ({result.returncode}): {result.stderr.decode(errors="replace").strip()}')
    return result.stdout


def text(repo,*args,**kwargs):
    return git(repo,*args,**kwargs).decode().strip()


def extract(repo,commit,channel,target):
    """Copy the channel's metadata files of <commit> into <target>."""
    names=[name for name in git(repo,'ls-tree','-z','--name-only',commit,channel+'/').decode().split('\0')if name]
    if not names:raise RunnerError(f'{channel} is empty in {commit}')
    for path in names:
        name=path.rsplit('/',1)[-1]
        if not name.endswith('.json')or len(names)>4096:raise RunnerError('Unexpected channel entry '+path)
        (target/name).write_bytes(git(repo,'cat-file','blob',f'{commit}:{path}'))


def commit_metadata(repo,parent,channel,metadata,names,message,identity):
    with tempfile.TemporaryDirectory(prefix='pgn-freshness-index-')as folder:
        env=dict(GIT_INDEX_FILE=str(Path(folder)/'index'))
        git(repo,'read-tree',parent,env=env)
        for name in names:
            blob=text(repo,'hash-object','-w','--stdin',data=(metadata/name).read_bytes(),env=env)
            git(repo,'update-index','--add','--cacheinfo',f'100644,{blob},{channel}/{name}',env=env)
        tree=text(repo,'write-tree',env=env)
    commit=text(repo,'-c','user.name='+identity[0],'-c','user.email='+identity[1],'commit-tree',tree,'-p',parent,'-m',message)
    changed=set(text(repo,'diff-tree','-r','--name-only','--no-commit-id',parent,commit).splitlines())
    if changed!={f'{channel}/{name}' for name in names}:
        raise RunnerError('Refresh commit would change other files: '+', '.join(sorted(changed)))
    return commit


def run(args,log,now=None):
    if args.deps:sys.path.insert(0,args.deps)
    sys.path.insert(0,str(Path(__file__).resolve().parent))
    import refresh_update_freshness as refresh
    now=now or datetime.now(timezone.utc)
    if args.pause_file and Path(args.pause_file).exists():
        log(f'PAUSE: {args.pause_file} exists (release in progress?); nothing done')
        return 0
    repo=Path(args.repo)
    git(repo,'fetch','--quiet','--no-tags',args.remote,f'+refs/heads/{args.branch}:refs/remotes/{args.remote}/{args.branch}')
    old=text(repo,'rev-parse','--verify',f'refs/remotes/{args.remote}/{args.branch}^{{commit}}')
    with tempfile.TemporaryDirectory(prefix='pgn-freshness-')as folder:
        metadata=Path(folder)/'metadata';metadata.mkdir()
        extract(repo,old,args.channel,metadata)
        docs,_=refresh.load_live(metadata)
        timestamp,snapshot,targets=(docs[role].signed for role in('timestamp','snapshot','targets'))
        left=timestamp.expires-now
        log(f'live {args.branch} {old[:12]}: timestamp v{timestamp.version} expires {timestamp.expires:%Y-%m-%d %H:%M}Z, '
            f'snapshot v{snapshot.version} {snapshot.expires:%Y-%m-%d}, targets v{targets.version} {targets.expires:%Y-%m-%d}')
        if left<timedelta(days=3):log('ALERTE: the live timestamp expires in less than 3 days')
        if targets.expires-now<timedelta(days=14):
            log(f'ALERTE: targets.json expires {targets.expires:%Y-%m-%d %H:%M}Z: a real release is needed before then')
        try:
            if left>refresh.TIMESTAMP_LIFETIME-timedelta(hours=args.min_hours):
                # A daily check can cross a release deadline even with a fresh timestamp.
                refresh.check_release_deadlines(docs,now.replace(microsecond=0))
                log(f'skip: timestamp renewed less than {args.min_hours} h ago')
                return 0
            receipt=refresh.refresh(metadata,args.keys,now,dry_run=args.dry_run)
        except refresh.RefreshRefused as error:
            log('REFUSED: '+str(error))
            return 2
        summary=(f"timestamp v{receipt['timestamp']['version']} until {receipt['timestamp']['expires']}, "
                 f"snapshot v{receipt['snapshot']['version']}{' re-signed' if receipt['snapshot']['resigned'] else ''}")
        if args.dry_run:
            log('dry run, nothing written or committed: '+summary)
            return 0
        message=(f"Renew update freshness: timestamp v{receipt['timestamp']['version']}"
                 +(f", snapshot v{receipt['snapshot']['version']}" if receipt['snapshot']['resigned'] else '')
                 +f"\n\nNo release: targets v{receipt['targets']['version']} and root unchanged.")
        commit=commit_metadata(repo,old,args.channel,metadata,receipt['written'],message,(args.name,args.email))
        log(f'commit {commit[:12]} on {old[:12]}: {summary}; files {", ".join(receipt["written"])}')
        if args.no_push:
            log('no push requested; commit kept only as a local object')
            return 0
        git(repo,'push','--porcelain',f'--force-with-lease=refs/heads/{args.branch}:{old}',args.remote,f'{commit}:refs/heads/{args.branch}')
        log(f'pushed {commit[:12]} to {args.remote}/{args.branch}')
        return 0


def parser():
    value=argparse.ArgumentParser(description=__doc__.splitlines()[0])
    value.add_argument('--repo',required=True,help='git checkout whose remote serves the channel (never modified)')
    value.add_argument('--keys',required=True,help='publisher key directory (DPAPI, current Windows user)')
    value.add_argument('--log',help='append-only log file')
    value.add_argument('--deps',help='directory with tuf/securesystemslib/cryptography to put on sys.path')
    value.add_argument('--channel',default=CHANNEL)
    value.add_argument('--remote',default='origin')
    value.add_argument('--branch',default='main')
    value.add_argument('--min-hours',type=float,default=20,help='skip when the timestamp was renewed more recently')
    value.add_argument('--pause-file',help='do nothing while this file exists (for example during a release)')
    value.add_argument('--name',default='PGN Claude')
    value.add_argument('--email',default='claude@pgn.invalid')
    value.add_argument('--no-push',action='store_true')
    value.add_argument('--dry-run',action='store_true')
    return value


def main(argv=None):
    args=parser().parse_args(argv)
    log=Log(args.log)
    try:
        return run(args,log)
    except Exception as error:  # logged for the scheduled task, then a failing exit code
        log(f'ERROR: {type(error).__name__}: {error}')
        return 1


if __name__=='__main__':
    sys.exit(main())
