#!/usr/bin/env python3
"""Read-only Atari/Midway fsys reader for a raw Gauntlet Dark Legacy disk.

The binary layout is independently implemented from observed image metadata and
the public format descriptions in MosesofEgypt/gdl_tools, commit
47799f19ec85fa49af87eec4c64a27ee1fc87d7c, gdl/compilation/arcade_hdd/hdd_def.py.
No game assets, original game source, or third-party parser code is included.

Sector numbers in this fsys volume are absolute disk LBAs. Each inode has three
header locations; each header carries 20 extents for each of the three copies.
The fields at header +0x10 and +0x14 are creation and modification timestamps,
confirmed against original author Dave Shepperd's afsys/fsys.h (MIT), commit
837616f242a95451a82b05d8156c2ea1ea098dae. They are not CRC/Adler checksums.
Content verification uses SHA-256.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import BinaryIO, Iterator

SECTOR_SIZE = 512
VOLUME_MAGIC = 0xFEEDF00D
VOLUME_MARKER = 0xFE1DFAED
TABLE_MAGIC = 0xF00DFACE
FILE_MAGIC = 0xC0EDBABE
ROOT_INODE = 2
DIRECTORY = 2
REGULAR = 4


class FsysError(ValueError):
    """The image is not a supported, structurally valid fsys volume."""


@dataclass(frozen=True)
class Extent:
    sector: int
    count: int


@dataclass(frozen=True)
class Header:
    inode: int
    sector: int
    signature: int
    size: int
    allocated_sectors: int
    generation: int
    kind: int
    creation_time: int
    modification_time: int
    copies: tuple[tuple[Extent, ...], ...]


    @property
    def metadata_words(self) -> tuple[int, int]:
        """Compatibility alias for the two fields now identified as timestamps."""
        return self.creation_time, self.modification_time


@dataclass(frozen=True)
class Entry:
    path: str
    inode: int
    size: int
    is_directory: bool
    generation: int


def normalize_path(path: str) -> str:
    """Resolve a volume-relative path; /d0 is the guest mount alias."""
    if "\0" in path:
        raise ValueError("NUL in path")
    path = path.replace("\\", "/")
    parts = path.split("/")
    parts = [p for p in parts if p]
    if parts and parts[0] == "d0":
        parts.pop(0)
    result: list[str] = []
    for part in parts:
        if part == ".":
            continue
        if part == "..":
            if not result:
                raise ValueError("path traverses above volume root")
            result.pop()
        else:
            result.append(part)
    return "/" + "/".join(result)


class FsysDisk:
    """A read-only mounted disk copy, with bounded random and streaming reads.

    Copy selects the metadata replica and, when allocated, the data replica.
    Most assets have only one data extent chain; a missing optional chain uses
    the first allocated chain. Corrupt allocated chains are never ignored.
    """

    def __init__(self, image: str | Path, copy: int = 0):
        if copy not in (0, 1, 2):
            raise ValueError("copy must be 0, 1, or 2")
        self.image = Path(image)
        self.copy = copy
        self._file: BinaryIO = self.image.open("rb")
        self.image_size = self.image.stat().st_size
        self._headers: dict[int, Header] = {}
        try:
            if self.image_size % SECTOR_SIZE:
                raise FsysError("raw disk size is not a multiple of 512 bytes")
            if self._read_at(0, 4) != b"TRAP":
                raise FsysError("missing TRAP partition signature (raw .img required)")
            mbr = self._read_at(SECTOR_SIZE, SECTOR_SIZE)
            if struct.unpack_from("<I", mbr, 0)[0] != VOLUME_MAGIC:
                raise FsysError("missing fsys volume signature")
            if struct.unpack_from("<I", mbr, 56)[0] != VOLUME_MARKER:
                raise FsysError("unsupported fsys volume marker")
            self.table_header_sectors = struct.unpack_from("<III", mbr, 68)
            self.executable_header_sectors = struct.unpack_from("<III", mbr, 80)
            table_header = self._parse_header(self.table_header_sectors[copy], 0)
            if table_header.signature != TABLE_MAGIC:
                raise FsysError("invalid file table signature")
            if table_header.size % 12 or not 36 <= table_header.size <= 12 * 65536:
                raise FsysError("invalid file table length")
            raw_table = self._read_header_range(table_header, 0, table_header.size)
            self.records = tuple(struct.iter_unpack("<III", raw_table))
            if self.records[0] != self.table_header_sectors:
                raise FsysError("file table self-reference does not match volume")
            self._headers[0] = table_header
            self._entries: dict[str, Entry] = {}
            self._index_tree(ROOT_INODE, "/", set())
        except BaseException:
            self._file.close()
            raise

    def close(self) -> None:
        self._file.close()

    def __enter__(self) -> FsysDisk:
        return self

    def __exit__(self, *_exc: object) -> None:
        self.close()

    def _read_at(self, offset: int, length: int) -> bytes:
        if offset < 0 or length < 0 or offset + length > self.image_size:
            raise FsysError(f"disk range outside image: {offset}+{length}")
        self._file.seek(offset)
        data = self._file.read(length)
        if len(data) != length:
            raise FsysError(f"short disk read at byte {offset}")
        return data

    def _parse_header(self, sector: int, inode: int) -> Header:
        if not sector:
            raise FsysError(f"missing header for inode {inode}, copy {self.copy}")
        raw = self._read_at(sector * SECTOR_SIZE, SECTOR_SIZE)
        magic, size, allocated = struct.unpack_from("<III", raw)
        if magic != (TABLE_MAGIC if inode == 0 else FILE_MAGIC):
            raise FsysError(f"invalid header signature at sector {sector}")
        if raw[13] not in (DIRECTORY, REGULAR):
            raise FsysError(f"unsupported file type at sector {sector}")
        copies = []
        for c in range(3):
            extents = []
            ended = False
            for j in range(20):
                start, count = struct.unpack_from("<II", raw, 24 + c * 160 + j * 8)
                if start == count == 0:
                    ended = True
                    continue
                if ended or not start or not count:
                    raise FsysError(f"malformed extent list at sector {sector}")
                # Validate every copy's referenced storage without reading it.
                if (start + count) * SECTOR_SIZE > self.image_size:
                    raise FsysError(f"extent outside image at sector {sector}")
                extents.append(Extent(start, count))
            copies.append(tuple(extents))
        if (size and not any(copies)) or allocated * SECTOR_SIZE < size:
            raise FsysError(f"insufficient allocated storage for inode {inode}")
        for extents in copies:
            if extents and sum(x.count for x in extents) * SECTOR_SIZE < size:
                raise FsysError(f"incomplete allocated data replica for inode {inode}")
        return Header(inode, sector, magic, size, allocated, raw[12], raw[13],
                      *struct.unpack_from("<II", raw, 16), tuple(copies))

    def header(self, inode: int) -> Header:
        if not 0 <= inode < len(self.records):
            raise FsysError(f"inode {inode} outside file table")
        if inode not in self._headers:
            self._headers[inode] = self._parse_header(self.records[inode][self.copy], inode)
        return self._headers[inode]

    def _read_header_range(self, h: Header, offset: int, size: int) -> bytes:
        if offset < 0 or size < 0:
            raise ValueError("negative file offset or size")
        remaining = min(size, max(0, h.size - offset))
        if not remaining:
            return b""
        chunks = []
        for extent in h.copies[self.data_copy(h)]:
            capacity = extent.count * SECTOR_SIZE
            if offset >= capacity:
                offset -= capacity
                continue
            take = min(remaining, capacity - offset)
            chunks.append(self._read_at(extent.sector * SECTOR_SIZE + offset, take))
            remaining -= take
            offset = 0
            if not remaining:
                return b"".join(chunks)
        raise FsysError(f"short extent chain for inode {h.inode}")

    def data_copy(self, header: Header) -> int:
        if header.copies[self.copy]:
            return self.copy
        return next((i for i, extents in enumerate(header.copies) if extents), 0)

    def _index_tree(self, inode: int, path: str, ancestors: set[int]) -> None:
        h = self.header(inode)
        if path in self._entries:
            raise FsysError(f"duplicate path {path}")
        self._entries[path] = Entry(path, inode, h.size, h.kind == DIRECTORY, h.generation)
        if h.kind != DIRECTORY:
            return
        if inode in ancestors or len(ancestors) > 64:
            raise FsysError(f"cyclic or excessively deep directory at {path}")
        if h.size > 16 * 1024 * 1024:
            raise FsysError(f"unreasonably large directory at {path}")
        data = self._read_header_range(h, 0, h.size)
        offset = 0
        child_ancestors = ancestors | {inode}
        while offset < len(data):
            if len(data) - offset < 4:
                raise FsysError(f"truncated directory entry in {path}")
            fid = struct.unpack_from("<I", data, offset)[0]
            if fid == 0:
                if any(data[offset:]):
                    raise FsysError(f"nonzero data after directory terminator in {path}")
                return
            if len(data) - offset < 5:
                raise FsysError(f"truncated directory entry in {path}")
            length = data[offset + 4]
            offset += 5
            if not length or offset + length > len(data):
                raise FsysError(f"invalid directory name length in {path}")
            name_bytes = data[offset:offset + length]
            offset += length
            if name_bytes[-1] != 0 or b"\0" in name_bytes[:-1]:
                raise FsysError(f"invalid name terminator in {path}")
            name = name_bytes[:-1].decode("latin1")
            if not name or "/" in name or "\\" in name:
                raise FsysError(f"invalid path component in {path}")
            child = fid & 0xFFFFFF
            child_header = self.header(child)
            if fid >> 24 != child_header.generation:
                raise FsysError(f"stale file generation for {path}/{name}")
            if name in (".", ".."):
                continue
            self._index_tree(child, path.rstrip("/") + "/" + name, child_ancestors)

    def entries(self) -> tuple[Entry, ...]:
        return tuple(self._entries[p] for p in sorted(self._entries))

    def find(self, path: str) -> Entry:
        path = normalize_path(path)
        try:
            return self._entries[path]
        except KeyError:
            raise FileNotFoundError(path) from None

    def pread(self, path: str, offset: int, size: int) -> bytes:
        entry = self.find(path)
        if entry.is_directory:
            raise IsADirectoryError(entry.path)
        return self._read_header_range(self.header(entry.inode), offset, size)

    def read_file(self, path: str, max_size: int = 256 * 1024 * 1024) -> bytes:
        entry = self.find(path)
        if entry.size > max_size:
            raise ValueError("file exceeds read limit; use iter_file or pread")
        return self.pread(path, 0, entry.size)

    def iter_file(self, path: str, chunk_size: int = 1024 * 1024) -> Iterator[bytes]:
        if chunk_size <= 0:
            raise ValueError("chunk size must be positive")
        entry = self.find(path)
        if entry.is_directory:
            raise IsADirectoryError(entry.path)
        for offset in range(0, entry.size, chunk_size):
            yield self.pread(path, offset, min(chunk_size, entry.size - offset))

    def sha256(self, path: str) -> str:
        digest = hashlib.sha256()
        for chunk in self.iter_file(path):
            digest.update(chunk)
        return digest.hexdigest()

    def info(self) -> dict:
        entries = self.entries()
        return dict(image=str(self.image), image_bytes=self.image_size, copy=self.copy,
                    file_table_records=len(self.records),
                    files=sum(not e.is_directory for e in entries),
                    directories=sum(e.is_directory for e in entries),
                    file_bytes=sum(e.size for e in entries if not e.is_directory),
                    single_data_copy_files=sum(sum(bool(c) for c in self.header(e.inode).copies) == 1
                                               for e in entries if not e.is_directory),
                    multiple_data_copy_files=sum(sum(bool(c) for c in self.header(e.inode).copies) > 1
                                                 for e in entries if not e.is_directory),
                    table_header_sectors=self.table_header_sectors,
                    executable_header_sectors=self.executable_header_sectors)


def verify(image: str | Path, copies: tuple[int, ...]) -> dict:
    reports = []
    reference = None
    for copy in copies:
        with FsysDisk(image, copy) as disk:
            files = {e.path: dict(inode=e.inode, size=e.size,
                                 allocated_data_copies=[i for i, chain in enumerate(disk.header(e.inode).copies) if chain],
                                 sha256=disk.sha256(e.path))
                     for e in disk.entries() if not e.is_directory}
            # Also validate the two reserved file-table entries.
            for inode in range(len(disk.records)):
                disk.header(inode)
            if reference is not None and files != reference:
                changed = sorted(p for p in set(files) | set(reference)
                                 if files.get(p) != reference.get(p))
                raise FsysError(f"copy {copy} differs in {len(changed)} paths: {changed[:8]}")
            reference = files
            reports.append(disk.info())
    return dict(status="pass", metadata_copies_verified=list(copies), mounted_views_identical=len(copies) > 1,
                volume_reports=reports, files=reference,
                integrity_method="SHA-256 of all named files through each metadata replica and allocated data replica; singly stored files use their sole declared chain",
                on_disk_checksum_status="header +0x10/+0x14 are creation/modification timestamps, not content checksums; no per-file CRC/Adler field is present in this layout")


def validate_output_path(image: Path, output: Path) -> None:
    """Keep extraction/report output away from the original image and ROMs."""
    source = image.resolve(strict=True)
    target = output.resolve(strict=False)
    if target == source or (output.exists() and output.samefile(source)):
        raise FsysError("output would overwrite the original disk image")
    for parent in (source.parent, *source.parents):
        if parent.name.casefold() == "roms" and target.is_relative_to(parent):
            raise FsysError("output cannot be stored in the source ROM directory")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path, help="raw disk image, not CHD")
    parser.add_argument("--copy", type=int, choices=(0, 1, 2), default=0)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("info")
    listing = sub.add_parser("list")
    listing.add_argument("--json", action="store_true")
    extract = sub.add_parser("extract")
    extract.add_argument("path")
    extract.add_argument("output", type=Path)
    extract.add_argument("--overwrite", action="store_true")
    check = sub.add_parser("verify")
    check.add_argument("--all-copies", action="store_true")
    check.add_argument("--report", type=Path)
    args = parser.parse_args()
    try:
        output = args.output if args.command == "extract" else args.report if args.command == "verify" else None
        if output is not None:
            validate_output_path(args.image, output)
        if args.command == "verify":
            report = verify(args.image, (0, 1, 2) if args.all_copies else (args.copy,))
            if args.report:
                args.report.parent.mkdir(parents=True, exist_ok=True)
                args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
            print(json.dumps({k: v for k, v in report.items() if k != "files"}, indent=2))
            return
        with FsysDisk(args.image, args.copy) as disk:
            if args.command == "info":
                print(json.dumps(disk.info(), indent=2))
            elif args.command == "list":
                if args.json:
                    print(json.dumps([asdict(e) for e in disk.entries()], indent=2))
                else:
                    for e in disk.entries():
                        print(f"{'d' if e.is_directory else 'f'} {e.inode:5d} {e.size:10d} {e.path}")
            elif args.command == "extract":
                disk.find(args.path)
                args.output.parent.mkdir(parents=True, exist_ok=True)
                with args.output.open("wb" if args.overwrite else "xb") as out:
                    for chunk in disk.iter_file(args.path):
                        out.write(chunk)
                print(json.dumps(dict(path=str(args.output), bytes=args.output.stat().st_size,
                                      sha256=disk.sha256(args.path))))
    except (OSError, ValueError) as exc:
        parser.exit(1, f"fsys: {exc}\n")


if __name__ == "__main__":
    main()
