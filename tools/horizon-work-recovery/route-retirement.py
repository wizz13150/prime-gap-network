"""Prepare recoverable Work routing against the archived worker methods."""

import ast
import difflib
import dis
import json
import marshal
from pathlib import Path
import runpy
import sys
import textwrap
from types import CodeType
import zlib

from PyInstaller.archive.readers import CArchiveReader


HERE = Path(__file__).resolve().parent
WORK = HERE / 'provenance' if (HERE / 'provenance').is_dir() else HERE.parent
REFERENCE = WORK / 'p16-small-divisor-209/signed-core105-rebase/stale-work-round-310/windows'
TRANSPORT = WORK / 'p73/native-work-qualification/worker-213-handoff/light_work_client.py'
REPACK = WORK / 'p71/paired-reply-retention/windows-graft-v3/repack.py'
TABLE = 'work_retired_client_rounds'
RETIRED = 'work_route_retired'


def child(parent, name):
    return next(value for value in parent.co_consts if isinstance(value, CodeType) and value.co_name == name)


def replace_child(parent, old, new):
    return parent.replace(co_consts=tuple(new if value is old else value for value in parent.co_consts))


def extract(path, owner, name):
    source = path.read_text(encoding='utf-8')
    parsed = ast.parse(source)
    scope = next(item for item in parsed.body if isinstance(item, ast.ClassDef) and item.name == owner) if owner else parsed
    method = next(item for item in scope.body if isinstance(item, ast.FunctionDef) and item.name == name)
    return textwrap.dedent('\n'.join(source.splitlines()[method.lineno - 1:method.end_lineno]) + '\n')


def change(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f'Unexpected archived method: {old[:80]}')
    return source.replace(old, new)


def compile_method(source, original, owner):
    if owner:
        source = f'class {owner}:\n' + textwrap.indent(source, '    ')
    compiled = compile(source, original.co_filename, 'exec', dont_inherit=True)
    return child(child(compiled, owner) if owner else compiled, original.co_name)


def instruction_shape(code):
    skip = {'EXTENDED_ARG', 'PUSH_NULL'}
    jumps = getattr(dis, 'hasjump', (*dis.hasjrel, *dis.hasjabs))
    instructions = [instruction for instruction in dis.get_instructions(code) if instruction.opname not in skip]
    index = {item.offset: position for position, item in enumerate(instructions)}
    return tuple((item.opname, index.get(item.argval, -1) if item.opcode in jumps else
                  instruction_shape(item.argval) if isinstance(item.argval, CodeType) else item.argval)
                 for item in instructions)


def reserve_source(source):
    source = change(source, ', active=None,\n             check_displaced=None):', ', active=None):')
    source = change(source, 'encoded, old_request, old_proof, _, expires = expired', 'encoded, _, old_proof, _, expires = expired')
    source = change(source, '                    if active.deadline(old_proof) <= reuse_at and check_displaced is not None:\n'
                            '                        check_displaced(db, ordinal, old_request, old_proof)\n', '')
    source = change(source, '(epoch,owner,client_round,ordinal,proof)\n                      VALUES (?, ?, ?, ?, ?)',
                            '(epoch,owner,client_round,ordinal,proof,issued_time)\n                      VALUES (?, ?, ?, ?, ?, ?)')
    return change(source, '(*key, pack("<Q", ordinal), proof))', '(*key, pack("<Q", ordinal), proof, int(time())))')


def retire_unissued_round(source):
    source = change(source, '        previous = db.execute(', f'''        db.execute("""CREATE TABLE IF NOT EXISTS {TABLE} (
            epoch TEXT NOT NULL, owner TEXT NOT NULL, client_round INTEGER NOT NULL,
            PRIMARY KEY (epoch, owner, client_round))""")
        if db.execute("SELECT 1 FROM {TABLE} WHERE (epoch,owner,client_round)=(?,?,?)", key).fetchone():
            raise _NoEpochRanges("{RETIRED}")
        previous = db.execute(''')
    return change(source, '                            raise _NoEpochRanges("No issuer-owned range is available in the active Work window")',
                  f'''                            from os import environ
                            if (previous is None and owner != self.issuer
                                    and self.issuer == environ.get("PGN_WORK_DRAINED_ISSUER")
                                    and active.scope.head == environ.get("PGN_WORK_DRAINED_HEAD")):
                                db.execute("INSERT INTO {TABLE} VALUES (?,?,?)", key)
                                raise _NoEpochRanges("{RETIRED}")
                            raise _NoEpochRanges("No issuer-owned range is available in the active Work window")''')


def accept_source(source):
    return change(source, 'signer = self.epoch_issuer', 'signer = self.epoch_signer(epoch)')


def accept_retirement(source):
    return change(source, '''    except ValueError as error:
        raise InvalidScope("The ticket does not belong to this issuer or Work epoch") from error''', f'''    except ValueError as error:
        from epoch_issuance import _NoEpochRanges
        if isinstance(error, _NoEpochRanges):
            if error.args == ("{RETIRED}",):
                outcome = CoreObservationError("{RETIRED}")
                outcome.retired_work_route = dict(head_hash=head["head_hash"], work_epoch=epoch.identity,
                                                  actor_script=owner, round=client_round, issuer=signer.script)
                raise outcome from error
            raise CoreObservationError("issuer_work_window_unavailable") from error
        raise InvalidScope("The ticket does not belong to this issuer or Work epoch") from error''')


def response_source(source):
    return change(source, '''    except RoundLeaseExpired as expired:
        return HTTPStatus.CONFLICT, {"schema": "PGN_LIGHT_ERROR_V1", "error": "round_lease_expired", **expired.scope}
''', '')


def expose_retirement(source):
    return change(source, '''    except CoreObservationError:
        status, error = HTTPStatus.SERVICE_UNAVAILABLE, "core_observation_unavailable"''', f'''    except CoreObservationError as rejected:
        if rejected.args == ("{RETIRED}",):
            return HTTPStatus.GONE, {{"schema": "PGN_LIGHT_ERROR_V1", "error": "{RETIRED}", **rejected.retired_work_route}}
        else:
            status, error = HTTPStatus.SERVICE_UNAVAILABLE, "core_observation_unavailable"''')


def route_around_retirement(source):
    return change(source, '''        reachable = {}
        preferred = designated(first)
        for issuer, endpoint in self._work_issuers_at(head_hash, epoch_id, observed):
            reachable.setdefault(issuer, endpoint)
            if issuer == preferred:
                break
        if reachable:
            for number in range(first, end):
                issuer = designated(number)
                if issuer in reachable:''', '''        retired = {}
        for archive in route.parent.glob(f"{logical_round}.*.*.retired"):
            parts = archive.name.split(".")
            if len(parts) != 4 or not parts[1].isascii() or not parts[1].isdigit():
                continue
            number = int(parts[1])
            if first <= number < end:
                retired[number] = parts[2]
        excluded = {designated(number) for number, tip in retired.items() if tip == head_hash}
        reachable = {}
        for issuer, endpoint in self._work_issuers_at(head_hash, epoch_id, observed):
            if issuer not in excluded:
                reachable.setdefault(issuer, endpoint)
        if reachable:
            for number in range(first, end):
                issuer = designated(number)
                if issuer in reachable and number not in retired:''')


def authenticate_retirement(source):
    return change(source, '            if reply.status in (429, 502, 503, 504):', f'''            if reply.status == 410 and route == "/v1/planned-work" and payload and "ticket_authorization" in payload:
                fields = _planned_work_error_fields(reply) or {{}}
                scope = {{field: payload.get(field) for field in ("head_hash", "work_epoch", "actor_script", "round")}}
                issuer = fields.get("issuer")
                if isinstance(issuer, str) and fields == {{"schema": "PGN_LIGHT_ERROR_V1", "error": "{RETIRED}",
                                                          "issuer": issuer, **scope}}:
                    result = WorkServiceUnavailable("The issuer retired an unissued Work route")
                    result.retired_work_route = dict(scope, issuer=issuer)
                    raise result
                raise WorkServiceUnavailable("The Work service returned an unverified retirement response")
            if reply.status in (429, 502, 503, 504):''')


def preserve_issued_route(source):
    source = change(source, '    def read(head=None):', '    def read(head=None, retired_issuer=None):')
    source = change(source, '        authorization = {}', '        journal = None\n        issuer = None\n        authorization = {}')
    return change(source, '''        quote = self.planned_work(anchor, actor_script, wire_round, head["head_hash"],
                                  gateway=gateway, **authorization, **options)''', '''        try:
            quote = self.planned_work(anchor, actor_script, wire_round, head["head_hash"],
                                      gateway=gateway, **authorization, **options)
        except WorkConnectionError as rejection:
            scope = getattr(rejection, "retired_work_route", None)
            if (journal is None or issuer is None or "previous_audit_lease" in options
                    or scope != dict(head_hash=head["head_hash"], work_epoch=identity,
                                     actor_script=actor_script, round=wire_round, issuer=issuer)
                    or authorization.get("owned_reservation") or "assigned_ticket" in options):
                raise
            with self._work_route_lock:
                with journal.open("rb") as source:
                    saved = json.loads(source.read(4097))
                if saved != dict(genesis=self.genesis, epoch=identity, owner=actor_script,
                                 logical_round=round_index, wire_round=wire_round, issuer=issuer):
                    raise ValueError("The Work route changed during issuer recovery") from rejection
                journal.replace(journal.with_name(f"{round_index}.{wire_round}.{head['head_hash']}.retired"))
            if retired_issuer is not None:
                raise
            return read(head, retired_issuer=issuer)''')


def prepare(executable):
    methods = (
        ('epoch_issuance', 'EpochIssuance', '_reserve', REFERENCE / 'epoch_issuance.py', reserve_source, retire_unissued_round),
        ('loopback_http', None, 'work_operation_result', REFERENCE / 'loopback_http.py', response_source, expose_retirement),
        ('open_ticket_assignments', 'OpenTicketAssignments', 'accept_epoch',
         WORK / 'p73/pool100-202/signed-active-frontier-private/open_ticket_assignments.py', accept_source, accept_retirement),
        ('light_work_client', 'LightWorkClient', '_route_work_request', REFERENCE / 'light_work_client.py', None, route_around_retirement),
        ('light_work_client', 'LightWorkClient', '_exchange_at', TRANSPORT, None, authenticate_retirement),
        ('light_work_client', 'LightWorkClient', 'observe_planned_work', REFERENCE / 'light_work_client.py', None, preserve_issued_route),
    )
    archive = CArchiveReader(str(executable))
    pyz = archive.open_embedded_archive(next(name for name in archive.toc if name.lower().endswith('.pyz')))
    modules = {}
    for module, owner, name, reference, normalize, transform in methods:
        original_module = modules.get(module) or pyz.extract(module)
        original_owner = child(original_module, owner) if owner else original_module
        original = child(original_owner, name)
        source = extract(reference, owner, name)
        if normalize:
            source = normalize(source)
        baseline = compile_method(source, original, owner)
        if instruction_shape(original) != instruction_shape(baseline):
            diff = difflib.unified_diff([repr(row) for row in instruction_shape(original)],
                                        [repr(row) for row in instruction_shape(baseline)], n=1)
            raise ValueError(f'{module}.{name}: archived baseline differs: ' + '\n'.join(list(diff)[:24]))
        modified_source = transform(source)
        modified = compile_method(modified_source, original, owner)
        revised = replace_child(original_owner, original, modified)
        modules[module] = replace_child(original_module, original_owner, revised) if owner else revised
        patch = difflib.unified_diff(source.splitlines(keepends=True), modified_source.splitlines(keepends=True),
                                     fromfile=f'accepted/{module}.{name}', tofile=f'candidate/{module}.{name}')
        (HERE / f'{module}.{name}.patch').write_text(''.join(patch), encoding='utf-8')
    return modules


if __name__ == '__main__':
    target = Path(sys.argv[1])
    modules = prepare(target)
    print(json.dumps(sorted(modules)))
    if len(sys.argv) > 2:
        originals = target.read_bytes()
        replacements = lambda *_: ({name: zlib.compress(marshal.dumps(code), 6) for name, code in modules.items()}, {})
        if originals.startswith(b'\x7fELF'):
            elf = runpy.run_path(str(REPACK.parents[1] / 'ubuntu-graft-repack.py'))
            helper = elf['archive_helpers']()
            helper['rebuild'].__globals__['replacements'] = replacements
            candidate = elf['repackage'](originals, helper)[0]
        else:
            helper = runpy.run_path(str(REPACK))
            method = helper['rebuild']
            method.__globals__['replacements'] = replacements
            candidate = method(originals)[0]
        with Path(sys.argv[2]).open('xb') as stream:
            stream.write(candidate)
