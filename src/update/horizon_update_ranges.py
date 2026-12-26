"""Verify selected Windows update members against an authenticated catalogue.

The ZIP index is read from the data source and is never a source of trusted
names, sizes or hashes. Callers must provide an authenticated, validated full
catalogue and a verified inventory of reusable files for the chosen base.
"""
from contextlib import ExitStack, contextmanager
from hashlib import sha256
from http.client import HTTPException
import os
from time import sleep
import zlib
from urllib.error import HTTPError
from urllib.parse import urlsplit
from urllib.request import Request
import zipfile

from horizon_update_transport import open_range_request as urlopen
from stage_component_bundle import (
    MAX_MANIFEST, StageError, _json, _manifest, _plain_chain, _zip_index, _zip_preflight,
    require,
)


@contextmanager
def changed_windows_members(source, authenticated_manifest, context, selected, verified_base):
    """Yield (archive, changed) with a bounded ZIP and exact expected entries.

    verified_base maps payload names to (size, SHA-256) from the code inventory
    checked under the installation writer lock. The final installer can use
    those immutable base files once again, while staging each changed item.
    """
    require(context["platform"]=="windows-x86_64", "Selected-member download requires Windows")
    directory_offset,directory,trailer=_zip_preflight(source)
    remember_directory=getattr(source,"remember_directory",None)
    if remember_directory is not None:
        remember_directory(directory_offset,directory,trailer)
    del directory,trailer
    with zipfile.ZipFile(source) as archive:
        index=_zip_index(archive)
        require(index["component-bundle.json"].file_size<=MAX_MANIFEST, "Catalogue exceeds its bound")
        raw=archive.read("component-bundle.json")
        require(_json(raw)==authenticated_manifest, "ZIP does not match the signed update catalogue")
        _,components,files,closure=_manifest(raw,context,selected)
        require(set(index)==set(files)|{"component-bundle.json"}, "Public ZIP file set differs from the catalogue")
        for path,spec in files.items():
            require(index[path].file_size==spec["bytes"], "Public ZIP file length differs from the catalogue")
        selected_paths={item["path"] for identity in closure for item in components[identity]["files"]}
        changed={path:files[path] for path in sorted(selected_paths)
                 if verified_base.get(path)!=(files[path]["bytes"],files[path]["sha256"])}
        plan=getattr(source,"plan_members",None)
        if plan is not None:
            # Each changed entry ends where the next entry of the ZIP begins.
            offsets=sorted({info.header_offset for info in index.values()}|{archive.start_dir})
            stops=dict(zip(offsets,offsets[1:]))
            plan([(index[path].header_offset,stops[index[path].header_offset]) for path in changed])
        yield archive,changed


class RangeUnavailable(Exception):
    """An optional GitHub range download was not safe or available."""


class RangeInterrupted(Exception):
    """Ranges worked here, then the connection failed beyond the retries.

    The full package would meet the same network, so this is reported to the
    user instead. Selected files already verified stay for the next attempt.
    """


class GitHubRangeSource:
    MAX_RANGE=8*1024*1024
    # Bounds the work, not the time: a slow connection may take as long as it
    # needs while bytes keep arriving. MEMBER_BUDGET bounds the bytes.
    MAX_REQUESTS=512
    # A request that delivers nothing for this long is retried.
    STALL_SECONDS=30
    RETRY_DELAYS=(0.5,2,8)
    MEMBER_BUDGET=128*1024*1024

    def __init__(self,url,length):
        self.url=url
        self.length=length
        self.position=0
        self.requests=0
        self.answered=0
        self.downloaded=0
        self.window_start=0
        self.window=b""
        self.members=()
        self.partial_path=None

    def remember_directory(self,offset,directory,trailer):
        # ZipFile revisits the directory already read by the bounded preflight.
        self.window_start=offset
        self.window=directory+trailer

    def plan_members(self,spans):
        """Byte spans [start,end) of the entries to be read.

        A read inside one asks for the rest of that entry at once (at most
        MAX_RANGE), never for bytes of the next one. Metadata reads ask for
        their exact size.
        """
        self.members=tuple(sorted(spans))

    def discard_member_prefix(self,offset):
        span=next(((begin,stop) for begin,stop in self.members if begin==offset),None)
        if self.partial_path is not None and span is not None:
            path=_plain_chain(self.partial_path(*span))
            try:path.unlink(missing_ok=True)
            except OSError:pass # An interrupted cleanup can be retried under the cache lock.

    def tell(self):
        return self.position

    def seekable(self):
        return True

    def seek(self,offset,whence=0):
        start={0:0,1:self.position,2:self.length}[whence]
        self.position=start+offset
        if self.position<0:
            raise RangeUnavailable("Negative ZIP member offset")
        return self.position

    def read(self,size=-1):
        start=self.position
        end=self.length if size==-1 else min(self.length,start+size)
        if start>=end:
            return b""
        if self.window_start<=start and end<=self.window_start+len(self.window):
            self.position=end
            return self.window[start-self.window_start:end-self.window_start]
        span=next(((begin,stop) for begin,stop in self.members if begin<=start<stop),None)
        last=min(span[1],start+self.MAX_RANGE) if span else end
        last=max(end,last)
        if last-start>self.MAX_RANGE:
            raise RangeUnavailable("Selected download exceeds its bounded request budget")
        # Bytes of the current window from start on are kept: ask only for the rest.
        data=bytearray(self.window[start-self.window_start:]
                       if self.window_start<=start<self.window_start+len(self.window) else b"")
        if span is not None and last<=span[1] and self.partial_path is not None:
            path=_plain_chain(self.partial_path(*span))
            with path.open('a+b',buffering=0) as prefix:
                self._read_member_prefix(prefix,span,start,last,data)
        else:
            self._receive_with_retry(start,last,data)
        self.window_start=start
        self.window=bytes(data)
        self.position=end
        return self.window[:end-start]

    def _read_member_prefix(self,prefix,span,start,last,data):
        begin,stop=span
        size=prefix.seek(0,os.SEEK_END)
        if size>stop-begin:
            prefix.truncate(0);size=0
        if size<start-begin:
            # A seek over an unread ZIP field cannot create a hole in the prefix.
            self._receive_with_retry(start,last,data)
            return
        prefix.seek(start-begin)
        data[:]=prefix.read(last-start)
        if len(data)<last-start:
            self._receive_with_retry(start,last,data,prefix)
            os.fsync(prefix.fileno())

    def _receive_with_retry(self,start,last,data,prefix=None):
        if self.downloaded+last-start-len(data)>=self.length:
            raise RangeUnavailable("Selected download exceeds its bounded request budget")
        if len(data)==last-start:return
        failure=None
        for delay in (*self.RETRY_DELAYS,None):
            try:
                self._receive(start,last,data,prefix)
                break
            except (OSError,ValueError,HTTPException) as error:
                failure=error
            if delay is None:
                if self.answered:
                    raise RangeInterrupted(f"The connection to {urlsplit(self.url).hostname} was interrupted "
                        "while downloading the update. Try downloading again; files already received are kept.") from failure
                raise RangeUnavailable("The optional GitHub range request failed") from failure
            sleep(delay)

    def _receive(self,start,last,data,prefix):
        """One request for the bytes still missing in [start,last)."""
        if self.requests>=self.MAX_REQUESTS:
            raise RangeUnavailable("Selected download exceeds its bounded request budget")
        self.requests+=1
        begin=start+len(data)
        headers={"User-Agent":"PGN-Horizon-Updater",
                 "Accept-Encoding":"identity","Range":f"bytes={begin}-{last-1}"}
        try:
            reply_context=urlopen(Request(self.url,headers=headers),timeout=self.STALL_SECONDS)
        except HTTPError as error:
            # A server answer, not a network failure: only overload is retried.
            if error.code in (408,429) or error.code>=500:raise
            raise RangeUnavailable("GitHub refused the range request") from error
        with reply_context as reply:
            final=urlsplit(reply.geturl())
            if final.scheme!="https" or final.hostname not in ("github.com","release-assets.githubusercontent.com","objects.githubusercontent.com"):
                raise RangeUnavailable("Unexpected GitHub artifact host")
            expected=f"bytes {begin}-{last-1}/{self.length}"
            if reply.status!=206 or reply.headers.get("Content-Range")!=expected:
                raise RangeUnavailable("GitHub did not return the requested range")
            if reply.headers.get("Content-Encoding") not in (None,"identity"):
                raise RangeUnavailable("GitHub returned a differently encoded range")
            length=reply.headers.get("Content-Length")
            if length is not None and length!=str(last-begin):
                raise RangeUnavailable("GitHub returned a different range length")
            self.answered+=1
            while len(data)<last-start:
                # Each read waits at most STALL_SECONDS (socket timeout).
                chunk=reply.read1(min(128*1024,last-start-len(data)))
                if not chunk:
                    raise ConnectionError("GitHub closed the connection before the whole range arrived")
                self.downloaded+=len(chunk)
                if prefix is not None:
                    # Append only bytes received. Keep a prefix across helper exits.
                    try:written=prefix.write(chunk)
                    except OSError as error:
                        raise RangeInterrupted("Could not save the selected-member prefix; check free space") from error
                    if written!=len(chunk):
                        raise RangeInterrupted("Could not save the selected-member prefix; check free space")
                data.extend(chunk)


@contextmanager
def authenticated_component_changes(source,manifest,context,selected,verified_base):
    with ExitStack() as stack:
        try:
            opened=stack.enter_context(changed_windows_members(source,manifest,context,selected,verified_base))
        except (StageError,zipfile.BadZipFile,EOFError,zlib.error,UnicodeDecodeError) as error:
            raise RangeUnavailable("The range ZIP did not match the verified catalogue") from error
        yield opened


def copy_changed_member(archive,name,spec,output,received=None):
    digest=sha256()
    count=0
    try:
        with archive.open(name) as source:
            while chunk:=source.read(512*1024):
                count+=len(chunk)
                if count>spec["bytes"]:
                    raise RangeUnavailable("Member bytes exceed the signed catalogue")
                digest.update(chunk)
                output.write(chunk)
                if received:received(len(chunk))
    except (zipfile.BadZipFile,EOFError,zlib.error,UnicodeDecodeError) as error:
        raise RangeUnavailable("A selected ZIP member could not be read") from error
    if count!=spec["bytes"] or digest.hexdigest()!=spec["sha256"]:
        raise RangeUnavailable("Changed member did not match its signed length and hash")
    output.seek(0)
