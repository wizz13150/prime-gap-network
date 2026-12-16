"""Renew the signed update channel's freshness without publishing a release.

    refresh_update_freshness.py --metadata <live metadata dir> --keys <publisher key dir> [--dry-run]

Writes a new timestamp.json (live version + 1, expires now + 14 days, same
snapshot meta). When snapshot.json expires within 10 days it is re-signed too
(live version + 1, same targets meta, now + 30 days, written as snapshot.json
and <v>.snapshot.json) and the new timestamp points at it.

Never touches targets or root. Never reads or writes the publisher's release
reservation (publication-state.json, PGN_PUBLISHER_SEQUENCE_V1) and never takes
the release lock: a refresh is not a release and reserves no sequence. Refuses
when targets.json (or root.json) expires within 7 days: a real release is then
required. The result is replayed through python-tuf's own client rules against
root.json before anything is written; on any failure nothing is written.

Exit codes: 0 renewed (or dry run), 2 refused by policy, 1 any other error.
"""
from copy import deepcopy
from datetime import datetime,timedelta,timezone
from pathlib import Path
import argparse
import json
import os
import sys
import uuid

sys.path.insert(0,str(Path(__file__).resolve().parent))
import publish_update_metadata as publisher  # noqa: E402  (same DPAPI signer loading)
import stage_component_bundle as stage  # noqa: E402
from tuf.api.exceptions import ExpiredMetadataError  # noqa: E402
from tuf.api.metadata import Metadata,MetaFile,Root,Snapshot,Targets,Timestamp  # noqa: E402
from tuf.api.serialization.json import JSONSerializer  # noqa: E402
from tuf.ngclient._internal.trusted_metadata_set import TrustedMetadataSet  # noqa: E402
from tuf.ngclient.config import EnvelopeType  # noqa: E402

SCHEMA='PGN_FRESHNESS_REFRESH_RECEIPT_V1'
TIMESTAMP_LIFETIME=timedelta(days=14)
SNAPSHOT_LIFETIME=timedelta(days=30)
SNAPSHOT_RENEW_WITHIN=timedelta(days=10)
TARGETS_MINIMUM=timedelta(days=7)
ROOT_MINIMUM=timedelta(days=7)
MAX_METADATA=1048576  # the Horizon client's own targets_max_length


class RefreshRefused(stage.StageError):
    """Policy refusal: the channel needs a release (or a new root). Nothing was written."""


def _utc(value):
    return f'{value:%Y-%m-%d %H:%M} UTC'


def _read(metadata,name):
    return stage._read_plain(metadata/name,MAX_METADATA)


def load_live(metadata):
    """Read and authenticate the live channel exactly as published."""
    metadata=stage._plain_chain(metadata)
    raw={name:_read(metadata,name) for name in ('root.json','timestamp.json','snapshot.json','targets.json')}
    root=Metadata.from_bytes(raw['root.json'])
    stage.require(isinstance(root.signed,Root),'Live root.json is not root metadata')
    root.signed.verify_delegate('root',root.signed_bytes,root.signatures)
    docs={'root':root}
    for role,kind in (('timestamp',Timestamp),('snapshot',Snapshot),('targets',Targets)):
        document=Metadata.from_bytes(raw[role+'.json'])
        stage.require(isinstance(document.signed,kind),'Live '+role+'.json has the wrong type')
        root.signed.verify_delegate(role,document.signed_bytes,document.signatures)
        docs[role]=document
    timestamp,snapshot,targets=(docs[role].signed for role in ('timestamp','snapshot','targets'))
    stage.require(timestamp.snapshot_meta.version==snapshot.version,'Live timestamp does not describe the live snapshot')
    timestamp.snapshot_meta.verify_length_and_hashes(raw['snapshot.json'])
    described=snapshot.meta.get('targets.json')
    stage.require(described is not None and described.version==targets.version,'Live snapshot does not describe the live targets')
    described.verify_length_and_hashes(raw['targets.json'])
    if root.signed.consistent_snapshot:
        # Clients fetch <v>.snapshot.json and <v>.targets.json, not the plain names.
        stage.require(_read(metadata,f'{snapshot.version}.snapshot.json')==raw['snapshot.json'],'Versioned snapshot differs from snapshot.json')
        stage.require(_read(metadata,f'{targets.version}.targets.json')==raw['targets.json'],'Versioned targets differ from targets.json')
    return docs,raw


def check_release_deadlines(docs,now):
    root,targets=docs['root'].signed,docs['targets'].signed
    if root.expires-now<ROOT_MINIMUM:
        raise RefreshRefused(f'root.json expires {_utc(root.expires)} (less than 7 days): a new root must be signed; a freshness refresh cannot help')
    if targets.expires-now<TARGETS_MINIMUM:
        raise RefreshRefused(f'targets.json v{targets.version} expires {_utc(targets.expires)} (less than 7 days): publish a real release; a freshness refresh never re-signs targets')


def check_policy(docs,now):
    check_release_deadlines(docs,now)
    if now+TIMESTAMP_LIFETIME<=docs['timestamp'].signed.expires:
        raise RefreshRefused(f'The live timestamp already expires {_utc(docs["timestamp"].signed.expires)}, later than now + 14 days: check the system clock')


def _serialize(document):
    return document.to_bytes(JSONSerializer(compact=True))


def sign_refresh(docs,raw,now,signer,metadata):
    """Return {file name: bytes} to write; timestamp.json always last."""
    live_timestamp,live_snapshot=docs['timestamp'].signed,docs['snapshot'].signed
    files={}
    snapshot_meta=deepcopy(live_timestamp.snapshot_meta)
    if live_snapshot.expires-now<SNAPSHOT_RENEW_WITHIN:
        version=live_snapshot.version+1
        name=f'{version}.snapshot.json'
        stage.require(not (metadata/name).exists(),name+' already exists: published metadata is immutable')
        snapshot=Metadata(Snapshot(version=version,spec_version=live_snapshot.spec_version,
                                   expires=now+SNAPSHOT_LIFETIME,meta=deepcopy(live_snapshot.meta)))
        snapshot.sign(signer('snapshot'));sraw=_serialize(snapshot)
        files[name]=sraw;files['snapshot.json']=sraw
        snapshot_meta=MetaFile.from_data(version,sraw,['sha256'])
    timestamp=Metadata(Timestamp(version=live_timestamp.version+1,spec_version=live_timestamp.spec_version,
                                 expires=now+TIMESTAMP_LIFETIME,snapshot_meta=snapshot_meta))
    timestamp.sign(signer('timestamp'))
    files['timestamp.json']=_serialize(timestamp)
    return files


def verify_refresh(docs,raw,files,now):
    """Replay live -> new through python-tuf's client rules, then restate them."""
    trusted=TrustedMetadataSet(raw['root.json'],EnvelopeType.METADATA)
    trusted.reference_time=now
    try:
        trusted.update_timestamp(raw['timestamp.json'])
    except ExpiredMetadataError:
        pass  # an expired live timestamp still serves as rollback reference
    trusted.update_timestamp(files['timestamp.json'])
    snapshot_raw=files.get('snapshot.json',raw['snapshot.json'])
    trusted.update_snapshot(snapshot_raw)
    trusted.update_targets(raw['targets.json'])
    root=docs['root'].signed
    new_timestamp=Metadata.from_bytes(files['timestamp.json'])
    new_snapshot=Metadata.from_bytes(snapshot_raw)
    for role,document in (('timestamp',new_timestamp),('snapshot',new_snapshot)):
        root.verify_delegate(role,document.signed_bytes,document.signatures)
    stage.require(new_timestamp.signed.version>docs['timestamp'].signed.version,'Timestamp version must increase')
    stage.require(new_timestamp.signed.snapshot_meta.version==new_snapshot.signed.version>=docs['snapshot'].signed.version,'Snapshot version must not go back')
    if 'snapshot.json' in files:
        stage.require(new_snapshot.signed.version>docs['snapshot'].signed.version,'Re-signed snapshot version must increase')
        stage.require(new_snapshot.signed.meta==docs['snapshot'].signed.meta,'Re-signed snapshot must keep the same targets meta')
    else:
        stage.require(new_timestamp.signed.snapshot_meta==docs['timestamp'].signed.snapshot_meta,'Timestamp must keep the same snapshot meta')
    for document in (docs['root'],new_timestamp,new_snapshot,docs['targets']):
        stage.require(not document.signed.is_expired(now),document.signed.type+' would be expired')
    stage.require(set(files)<={'timestamp.json','snapshot.json',f'{new_snapshot.signed.version}.snapshot.json'},'Refresh may only write timestamp and snapshot')


def _write(metadata,name,data):
    temporary=metadata/('.refresh-'+uuid.uuid4().hex+'.pending')
    try:
        with temporary.open('xb')as stream:
            stream.write(data);stream.flush();os.fsync(stream.fileno())
        os.replace(temporary,metadata/name)
    finally:
        temporary.unlink(missing_ok=True)


def publisher_signer(keys,root_raw):
    """Role signer from the publisher key store (DPAPI, current Windows user).

    Uses publish_update_metadata._signer only: no owned_lock, no
    publication-state.json. Keys are decrypted only after policy checks pass.
    """
    keys=stage._plain_chain(keys)
    def signer(role):
        value,store=publisher._signer(keys,role)
        stage.require(store['root_sha256']==stage.sha(root_raw),'Publisher key store belongs to another root')
        return value
    return keys,signer


def refresh(metadata,keys,now=None,*,dry_run=False):
    now=(now or datetime.now(timezone.utc)).astimezone(timezone.utc).replace(microsecond=0)
    metadata=stage._plain_chain(metadata)
    docs,raw=load_live(metadata)
    check_policy(docs,now)
    keys,signer=publisher_signer(keys,raw['root.json'])
    stage.require(not metadata.is_relative_to(keys)and not keys.is_relative_to(metadata),'Public metadata overlaps private key store')
    files=sign_refresh(docs,raw,now,signer,metadata)
    verify_refresh(docs,raw,files,now)
    if not dry_run:
        for name,data in files.items():  # versioned snapshot, snapshot.json, then timestamp.json
            _write(metadata,name,data)
    timestamp=Metadata.from_bytes(files['timestamp.json']).signed
    snapshot=Metadata.from_bytes(files.get('snapshot.json',raw['snapshot.json'])).signed
    targets=docs['targets'].signed
    return dict(schema=SCHEMA,dry_run=dry_run,written=[] if dry_run else list(files),
                timestamp=dict(version=timestamp.version,expires=_utc(timestamp.expires)),
                snapshot=dict(version=snapshot.version,expires=_utc(snapshot.expires),resigned='snapshot.json' in files),
                targets=dict(version=targets.version,expires=_utc(targets.expires)),
                root_sha256=stage.sha(raw['root.json']),release_reservation_touched=False)


def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--metadata',required=True,help='live channel metadata directory (written in place)')
    parser.add_argument('--keys',required=True,help='publisher key directory (key-store.json + <role>.dpapi)')
    parser.add_argument('--dry-run',action='store_true',help='sign and verify, write nothing')
    args=parser.parse_args(argv)
    try:
        receipt=refresh(args.metadata,args.keys,dry_run=args.dry_run)
    except RefreshRefused as error:
        print('REFUSED: '+str(error),file=sys.stderr)
        return 2
    print(json.dumps(receipt,indent=1))
    return 0


if __name__=='__main__':
    sys.exit(main())
