"""Build a bounded update payload from the exact public component inventory.

Local publisher preparation only: no signing, upload, execution or installation.
Uses the same path/context/dependency validator as the receiving client.
Any bundle carrying Horizon needs independent Windows and Ubuntu build records.
The publisher must still recheck the exact archive before signing.
"""
from pathlib import Path
import argparse
import hashlib
import io
import json
import os
import shutil
import tempfile
import zipfile
import stage_component_bundle as stage
from check_public_release import inspect_stream

PRIMARY = {'ui': 'PGN-Horizon.exe', 'core': 'Core/pgn-core.exe',
           'gpu': 'EngineRuntime/network/horizon-engine-host.exe',
           'cpu': 'EngineRuntime/cpu/horizon-cpu-controller.exe'}
LINUX_PRIMARY = {key: value.removesuffix('.exe') for key,value in PRIMARY.items()}


def primary_programs(platform):
    stage.require(platform in ('windows-x86_64','linux-x86_64'),'Unsupported component platform')
    return PRIMARY if platform=='windows-x86_64' else LINUX_PRIMARY
COMPONENT_PREFIX = {'ui': '', 'core': 'Core/', 'gpu': 'EngineRuntime/',
                    'cpu': 'EngineRuntime/cpu/'}


def validate_update_deployment(root, declared_paths, context, abi):
    """The delivered UI must be able to invoke its own authenticated updater."""
    helper = stage.updater_helper(context['platform'])
    descriptor = stage.DEPLOYMENT_DESCRIPTOR
    edition = stage.edition_of(context)
    if descriptor not in declared_paths:
        stage.require(helper not in declared_paths,
                      'Update helper is declared without its deployment.json')
        stage.require(edition is None or primary_programs(context['platform'])['ui'] not in declared_paths,
                      'UI update requires its deployment.json')
        return
    stage.require(helper in declared_paths, 'Update deployment is declared without its helper')
    value = stage._json(stage._read_plain(root / descriptor, stage.MAX_DEPLOYMENT_DESCRIPTOR))
    stage.require_edition(value, context)
    stage.require(value.get('schema') == 'PGN_UPDATE_DEPLOYMENT_V1'
                  and value.get('network') == context['network']
                  and value.get('genesis_hash') == context['genesis_hash']
                  and value.get('compatibility_set') == context['compatibility_set']
                  and value.get('abi') == abi and value.get('helper') == helper
                  and value.get('owned_update_protocol') == 1,
                  'Update deployment does not match the delivered cohort')
    with (root / helper).open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    stage.require(value.get('sha256') == digest,
                  'Update deployment helper fingerprint differs')


def validate_network_bootstrap(root, declared_paths, context):
    """A managed testnet host without its connection descriptor is incomplete."""
    if context['network'] != 'testnet' or primary_programs(context['platform'])['gpu'] not in declared_paths:
        return
    name='EngineRuntime/network/bootstrap.json'
    stage.require(name in declared_paths,'Testnet network host is missing bootstrap.json')
    value=stage._json(stage._read_plain(root/name,8192))
    stage.require(value.get('schema')=='PGN_TESTNET_BOOTSTRAP_V1'
                  and value.get('genesis')==context['genesis_hash'],
                  'Network bootstrap belongs to a different network')
    # Horizon talks to its own node. Compiled Core seeds handle discovery.
    # An old TLS/gateway descriptor can have an entirely valid genesis.
    allowed={'schema','genesis','checkpoint'}
    stage.require(set(value)<=allowed, 'Network bootstrap must not add a first contact')
    # Match the local runtime, including its CPU-only preparation path.
    anchor=value.get('checkpoint')
    stage.require(type(anchor) is dict and set(anchor)=={'height','hash'} and
                  type(anchor['height']) is int and anchor['height']>=1 and
                  type(anchor['hash']) is str and stage.DIGEST.fullmatch(anchor['hash']),
                  'Expected a chain checkpoint without a first contact')



def validate_core_deployment(root, declared_paths, context):
    """Bind the startup Core descriptor to the very bytes being published."""
    primary = primary_programs(context['platform'])['core']
    descriptor = 'Core/core-template.json'
    if primary not in declared_paths and descriptor not in declared_paths:
        return
    stage.require(descriptor in declared_paths, 'Core requires its core-template.json')
    bundle = stage._json(stage._read_plain(root/descriptor, 32768))
    deployment = bundle.get('deployment', {})
    stage.require(bundle.get('schema') == 'PGN_CORE_BUNDLE_V1'
                  and deployment.get('product') == 'PGN Core'
                  and deployment.get('genesis_hash') == context['genesis_hash']
                  and deployment.get('executable') == Path(primary).name,
                  'Core template executable or network differs from the cohort')
    stage.require(not any(k in deployment for k in (
        'wallet','data_directory','approved_data_directory','create_wallet','rpc_user','rpc_password')),
        'Core portable descriptor contains user settings')
    if context.get('network') != 'main':
        # Legacy descriptors can repeat the sole compiled seed. Validate
        # against Core's source rather than keeping a second address here.
        allowed={'chain','executable','executable_sha256','frontend','genesis_hash',
                 'peer_port','peers','product','rpc_port','pgn_work_transport'}
        error='Core deployment must not add a first contact'
        peers=deployment.get('peers',[])
        stage.require(set(deployment)<=allowed and type(peers) is list, error)
        if peers:
            from check_first_contacts import core_seeds
            header=Path(__file__).resolve().parents[1]/'wallet/riecoin-core-upstream-v2606/src/pgn/first_contact_seeds.h'
            seeds=core_seeds(header.read_text(encoding='utf-8'))
            stage.require(len(seeds)==1 and peers==[f'{seeds[0][0]}:{seeds[0][1]}'],error)
    records = bundle.get('files')
    stage.require(type(records) is list and 1 <= len(records) <= 64, 'Core bounded file manifest required')
    seen = set()
    for entry in records:
        name = entry.get('path', '')
        stage.require(type(name) is str and name not in ('', '.', '..', 'core-template.json')
                      and Path(name).name == name and '/' not in name and chr(92) not in name
                      and ':' not in name and name.casefold() not in seen,
                      'Core descriptor file name is invalid or repeated')
        seen.add(name.casefold())
        path = stage._plain_chain(root/'Core'/name)
        size = entry.get('bytes')
        stage.require('Core/'+name in declared_paths and type(size) is int
                      and 0 < size <= 134217728 and path.stat().st_size == size,
                      'Core descriptor file size differs')
        with path.open('rb') as stream:
            actual = hashlib.file_digest(stream, 'sha256').hexdigest()
        stage.require(actual == entry.get('sha256'), 'Core descriptor fingerprint differs')
        if name == deployment['executable']:
            stage.require(actual == deployment.get('executable_sha256'),
                          'Core startup fingerprint differs from its executable')
    expected = {p[5:].casefold() for p in declared_paths if p.startswith('Core/') and p != descriptor}
    stage.require(seen == expected, 'Core descriptor does not cover the complete Core component')


def _prepare(cohort, context_path, sequence, release_version, abi):
    root = stage._plain_chain(cohort)
    context, context_hash = stage.read_context(context_path)
    stage._version(release_version)
    primary = primary_programs(context['platform'])
    inventory = stage._json(stage._read_plain(root/'components.json', stage.MAX_MANIFEST))
    stage.require(inventory.get('schema') == 'PGN_COMPONENT_MANIFEST_V1'
                  and inventory.get('network') == context['network']
                  and inventory.get('platform','windows-x86_64') == context['platform'], 'Explicit matching component inventory required')
    components, sources, final_paths, omitted = [], {}, set(), []
    declared = inventory.get('components', [])
    stage.require(type(declared) is list and 1 <= len(declared) <= 4, 'Bounded component inventory required')
    for row in declared:
        stage._version(row['version'])
    versions = {row['id']: row['version'] for row in declared}
    for row in declared:
        component = row['id']
        stage.require(component in PRIMARY, 'Unknown component')
        files = []
        for item in row['files']:
            relative = COMPONENT_PREFIX[component]+item['path']
            name = 'payload/'+component+'/'+relative
            stage._code_path(name, component)
            stage.require(relative.casefold() not in final_paths, 'Components overlap an installation path')
            final_paths.add(relative.casefold())
            path = stage._plain_chain(root/relative)
            stage.require(path.is_relative_to(root) and path.is_file(), 'Source is outside cohort')
            stage.require(path.stat().st_size == item['bytes'] <= stage.MAX_FILE, 'Source size differs')
            with path.open('rb') as stream:
                actual = hashlib.file_digest(stream, 'sha256').hexdigest()
            stage.require(actual == item['sha256'], 'Source fingerprint differs')
            # pip's empty REQUESTED flags describe how build dependencies were
            # installed. They are not runtime metadata. Do not weaken the
            # client's nonempty-artifact contract to ship these markers.
            markers=('cryptography-50.0.2','securesystemslib-1.6.0','tuf-7.0.1')
            if component=='ui' and item['bytes']==0 and item['path'] in {
                    'UpdateRuntime/_internal/'+name+'.dist-info/REQUESTED'for name in markers}:
                omitted.append(relative)
                continue
            sources[name] = path
            files.append(dict(path=name, bytes=item['bytes'], sha256=actual))
        dependencies = ([dict(id='core',version=versions['core'],abi=abi)]
                        if component in ('gpu','cpu') and 'core' in versions else [])
        # The new Core may emit nonuniform Atlas cells. Its matching UI reads
        # both old linear and new per-bit cells; old UIs reject the new shape.
        # Point the compatibility edge toward the consumer, without a cycle.
        if component=='core' and 'ui' in versions:
            dependencies.append(dict(id='ui',version=versions['ui'],abi=abi))
        proof_helper='pgn-native-gap-evidence'+('.exe' if context['platform']=='windows-x86_64' else '')
        if component=='gpu' and (root/proof_helper).is_file():
            stage.require('ui'in versions,'The shared proof helper requires its UI component')
            dependencies.append(dict(id='ui',version=versions['ui'],abi=abi))
        components.append(dict(id=component,version=row['version'],abi=abi,
            primary='payload/'+component+'/'+primary[component],dependencies=dependencies,files=files))
    actual_files = {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}
    stage.require(actual_files == {str(p.relative_to(root)).replace('\\','/') for p in sources.values()} | set(omitted) | {'components.json'},
                  'Cohort contains undeclared files')
    validate_core_deployment(root, actual_files, context)
    validate_update_deployment(root, actual_files, context, abi)
    validate_network_bootstrap(root, actual_files, context)
    manifest = dict(schema='PGN_COMPONENT_STAGE_BUNDLE_V1',bundle_id='pgn.'+str(sequence),
        sequence=sequence,release_version=release_version,network=context['network'],
        genesis_hash=context['genesis_hash'],platform=context['platform'],
        compatibility_set=context['compatibility_set'],components=components)
    encoded = json.dumps(manifest,separators=(',',':')).encode()
    stage._manifest(encoded,context,list(versions))
    return manifest, encoded, sources, context_hash, omitted


def _build_archive(stream, inputs, *, ui_release=None):
    manifest, encoded, sources, context_hash, omitted = inputs
    expected = {item['path']: item for part in manifest['components'] for item in part['files']}
    stage.require(expected.keys() == sources.keys(), 'Component inventory differs')
    with zipfile.ZipFile(stream,'w',compression=zipfile.ZIP_DEFLATED,compresslevel=6) as archive:
        archive.writestr('component-bundle.json',encoded)
        for name,path in sorted(sources.items()):
            # A build may replace files after inventory. Hash the exact bytes
            # sent to the compressor, including when replacement preserves size.
            item = expected[name]
            info = zipfile.ZipInfo.from_file(path, name)
            info.compress_type = archive.compression
            digest = hashlib.sha256()
            size = 0
            with path.open('rb') as source, archive.open(info,'w') as destination:
                while chunk := source.read(shutil.COPY_BUFSIZE):
                    size += len(chunk)
                    stage.require(size <= item['bytes'], 'Source fingerprint differs during packaging')
                    digest.update(chunk)
                    destination.write(chunk)
            stage.require(size == item['bytes'] and digest.hexdigest() == item['sha256'],
                          'Source fingerprint differs during packaging')
            stage.require(stream.tell() <= stage.MAX_ARCHIVE,'Compressed update archive exceeds bound')
    size = stream.seek(0, os.SEEK_END)
    stage.require(size <= stage.MAX_ARCHIVE,'Compressed update archive exceeds bound')
    privacy = inspect_stream(stream)
    stage.require(privacy['PASS'],'Public configuration check failed: '+str(privacy['rejected']))
    # Use the same ZIP preflight as the authenticated client.
    stream.seek(0)
    stage._zip_preflight(stream)
    if ui_release is not None or any(part['id'] == 'ui' for part in manifest['components']):
        from check_ui_provenance import UiRelease, check_ui
        stage.require(type(ui_release) is UiRelease, "UI provenance: missing release inputs")
        name = "payload/ui/" + primary_programs(manifest["platform"])["ui"]
        stage.require(name in sources, "UI provenance: expected a UI component")
        cohort = sources[name].parent
        for record in (ui_release.windows_log, ui_release.linux_receipt):
            stage.require(isinstance(record, Path) and not stage._plain_chain(record).is_relative_to(cohort),
                          "UI provenance: build records must be outside the cohort")
        stage._primary_format(sources[name], manifest["platform"])
        # Check the completed ZIP, before exposing bytes or linking the output.
        with zipfile.ZipFile(stream) as archive:
            index = stage._zip_index(archive)
            embedded = stage._json(archive.read(index["component-bundle.json"]))
            stage.require(embedded == manifest, "UI provenance: archive manifest changed")
            check_ui(archive, embedded, ui_release)
    return dict(schema='PGN_COMPONENT_BUILD_RECEIPT_V1',archive_sha256=privacy['archive_sha256'],
        bytes=size,expanded_bytes=privacy['expanded_bytes'],files=len(sources),
        manifest=manifest,context_sha256=context_hash,privacy=privacy,
        omitted_optional_installer_metadata=omitted,installation_performed=False)


def build_in_memory(cohort, context_path, sequence, release_version, abi, *, ui_release=None):
    """Return the exact authenticated-update payload without a local archive file."""
    inputs = _prepare(cohort, context_path, sequence, release_version, abi)
    with io.BytesIO() as stream:
        receipt = _build_archive(stream, inputs, ui_release=ui_release)
        return stream.getvalue(), receipt


def build(cohort, context_path, output, sequence, release_version, abi, *, ui_release=None):
    inputs = _prepare(cohort, context_path, sequence, release_version, abi)
    destination = stage._plain_chain(output)
    stage.require(not destination.exists() and destination.parent.is_dir(), 'New output in an existing folder required')
    handle, temporary = tempfile.mkstemp(prefix='.pgn-bundle-',suffix='.zip',dir=destination.parent)
    os.close(handle)
    try:
        with open(temporary,'w+b') as stream:
            receipt = _build_archive(stream, inputs, ui_release=ui_release)
        os.link(temporary,destination)
    finally:
        Path(temporary).unlink(missing_ok=True)
    return receipt


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cohort',type=Path,required=True);parser.add_argument('--context',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True);parser.add_argument('--sequence',type=int,required=True)
    parser.add_argument('--release-version',required=True);parser.add_argument('--abi',required=True)
    parser.add_argument('--ui-source-commit')
    parser.add_argument('--ui-version')
    parser.add_argument('--windows-log', type=Path)
    parser.add_argument('--linux-receipt', type=Path)
    args=parser.parse_args()
    evidence = (args.ui_source_commit, args.ui_version, args.windows_log, args.linux_receipt)
    ui_release = None
    if any(field is not None for field in evidence):
        if not all(evidence):
            parser.error('UI provenance requires --ui-source-commit, --ui-version, --windows-log and --linux-receipt')
        from check_ui_provenance import UiRelease
        ui_release = UiRelease(*evidence)
    result=build(args.cohort,args.context,args.output,args.sequence,args.release_version,args.abi,
                 ui_release=ui_release)
    print(json.dumps(result,separators=(',',':')))
if __name__=='__main__':main()
