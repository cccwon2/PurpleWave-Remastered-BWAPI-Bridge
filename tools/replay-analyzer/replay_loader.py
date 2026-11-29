#!/usr/bin/env python3
"""Load Remaster .rep / screp JSON into a normalized command list.

Preferred path: screp CLI JSON (or a saved .json dump).
Fallback: stdlib zlib/struct modern Remaster header + basic command stream.
Legacy (pre-1.18 PKWARE) is not supported by the fallback.
"""

from __future__ import annotations

import json
import os
import shutil
import struct
import subprocess
import zlib
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

FPS = 24

# Command type IDs (legacy + Remaster 1.21+) — aligned with screp / bridge packet_hex.
OPCODE_NAMES: Dict[int, str] = {
    0x09: "Select",
    0x0A: "SelectAdd",
    0x0B: "SelectRemove",
    0x0C: "Build",
    0x13: "Hotkey",
    0x14: "RightClick",
    0x15: "TargetedOrder",
    0x1F: "Train",
    0x20: "CancelTrain",
    0x23: "UnitMorph",
    0x27: "TrainFighter",
    0x30: "Research",
    0x32: "Upgrade",
    0x35: "BuildingMorph",
    0x57: "LeaveGame",
    0x5C: "Chat",
    0x60: "RightClick121",
    0x61: "TargetedOrder121",
    0x62: "Unload121",
    0x63: "Select121",
    0x64: "SelectAdd121",
    0x65: "SelectRemove121",
}

PRODUCTION_OPCODES = frozenset({0x0C, 0x1F, 0x27, 0x30, 0x32})

# Fixed payload sizes (bytes after player+type). Unknown → skip rest of block.
_CMD_PAYLOAD: Dict[int, int] = {
    0x05: 0,
    0x08: 0,
    0x09: -1,  # select: 1 + count*2
    0x0A: -1,
    0x0B: -1,
    0x0C: 7,  # order + x + y + unit
    0x0D: 2,
    0x0E: 4,
    0x0F: 1,
    0x10: 0,
    0x11: 0,
    0x12: 4,
    0x13: 2,
    0x14: 9,
    0x15: 10,
    0x18: 0,
    0x19: 0,
    0x1A: 1,
    0x1B: 0,
    0x1C: 0,
    0x1D: 0,
    0x1E: 1,
    0x1F: 2,
    0x20: 2,
    0x21: 1,
    0x22: 1,
    0x23: 2,
    0x25: 1,
    0x26: 1,
    0x27: 0,
    0x28: 1,
    0x29: 2,
    0x2A: 0,
    0x2B: 1,
    0x2C: 1,
    0x2D: 1,
    0x2E: 0,
    0x2F: 4,
    0x30: 1,
    0x31: 0,
    0x32: 1,
    0x33: 0,
    0x34: 0,
    0x35: 2,
    0x36: 0,
    0x37: 6,
    0x38: 0,
    0x39: 0,
    0x3A: 1,
    0x3B: 1,
    0x3C: 0,
    0x3D: 1,
    0x3E: 5,
    0x3F: 7,
    0x40: 17,
    0x41: 2,
    0x42: 1,
    0x43: 1,
    0x44: 2,
    0x45: 2,
    0x48: 12,
    0x54: 0,
    0x55: 1,
    0x56: 9,
    0x57: 1,
    0x58: 4,
    0x5A: 0,
    0x5B: 0,
    0x5C: 81,
    0x5D: 4,
    0x60: 11,
    0x61: 12,
    0x62: 4,
    0x63: -2,  # select121: 1 + count*4
    0x64: -2,
    0x65: -2,
}


def opcode_name(opcode: int) -> str:
    return OPCODE_NAMES.get(opcode, f"0x{opcode:02x}")


def format_opcode(opcode: int) -> str:
    return f"0x{opcode:02x}"


def _c_string(data: bytes) -> str:
    nul = data.find(b"\x00")
    raw = data if nul < 0 else data[:nul]
    return raw.decode("utf-8", errors="replace").strip("\x00").strip()


def _find_screp(explicit: Optional[str] = None) -> Optional[str]:
    if explicit:
        p = Path(explicit).expanduser()
        if p.is_file():
            return str(p.resolve())
    env = os.environ.get("SCREP")
    if env:
        p = Path(env).expanduser()
        if p.is_file():
            return str(p.resolve())
    which = shutil.which("screp")
    return which


def _normalize_cmd(
    frame: int,
    player_id: int,
    opcode: int,
    *,
    name: Optional[str] = None,
    unit_id: Optional[int] = None,
    tech_id: Optional[int] = None,
    upgrade_id: Optional[int] = None,
    x: Optional[int] = None,
    y: Optional[int] = None,
    target_tag: Optional[int] = None,
) -> Dict[str, Any]:
    return {
        "frame": int(frame),
        "player_id": int(player_id),
        "opcode": int(opcode) & 0xFF,
        "opcode_hex": format_opcode(int(opcode) & 0xFF),
        "name": name or opcode_name(int(opcode) & 0xFF),
        "unit_id": unit_id,
        "tech_id": tech_id,
        "upgrade_id": upgrade_id,
        "x": int(x) if x is not None else None,
        "y": int(y) if y is not None else None,
        "target_tag": int(target_tag) if target_tag is not None else None,
    }


def _extract_pos(raw: Dict[str, Any]) -> Tuple[Optional[int], Optional[int]]:
    """Best-effort X/Y from screp JSON (Pos / PosX/PosY / X/Y)."""
    pos = raw.get("Pos") or raw.get("pos")
    if isinstance(pos, dict):
        px = pos.get("X", pos.get("x"))
        py = pos.get("Y", pos.get("y"))
        if px is not None and py is not None:
            return int(px), int(py)
    px = raw.get("PosX", raw.get("X", raw.get("x")))
    py = raw.get("PosY", raw.get("Y", raw.get("y")))
    if px is not None and py is not None:
        return int(px), int(py)
    return None, None


def _extract_target_tag(raw: Dict[str, Any]) -> Optional[int]:
    for key in ("UnitTag", "unitTag", "Target", "target", "Tag", "tag"):
        if key not in raw:
            continue
        val = raw[key]
        if isinstance(val, dict):
            tid = _enum_id(val)
            if tid is not None:
                return tid
            continue
        if isinstance(val, (int, float)):
            return int(val)
    return None


def _enum_id(obj: Any) -> Optional[int]:
    if obj is None:
        return None
    if isinstance(obj, dict):
        if "ID" in obj:
            return int(obj["ID"])
        if "Id" in obj:
            return int(obj["Id"])
        if "id" in obj:
            return int(obj["id"])
    if isinstance(obj, (int, float)):
        return int(obj)
    return None


def _enum_name(obj: Any) -> Optional[str]:
    if isinstance(obj, dict):
        for key in ("Name", "name"):
            if key in obj and obj[key]:
                return str(obj[key])
    return None


def parse_screp_json(data: Dict[str, Any]) -> Dict[str, Any]:
    """Normalize a screp JSON document into header + commands + player APM."""
    header = data.get("Header") or {}
    frames = int(header.get("Frames") or 0)
    map_name = str(header.get("Map") or header.get("Title") or "")
    players_out: List[Dict[str, Any]] = []
    for slot in header.get("Slots") or header.get("Players") or []:
        if not isinstance(slot, dict):
            continue
        pid = slot.get("ID", slot.get("Id", slot.get("SlotID")))
        if pid is None:
            continue
        players_out.append(
            {
                "player_id": int(pid),
                "name": str(slot.get("Name") or ""),
                "race": _enum_name(slot.get("Race")) or str(slot.get("Race") or ""),
                "type": _enum_name(slot.get("Type")) or str(slot.get("Type") or ""),
                "team": int(slot.get("Team") or 0),
            }
        )

    cmds_out: List[Dict[str, Any]] = []
    commands = (data.get("Commands") or {}).get("Cmds") or data.get("Cmds") or []
    for raw in commands:
        if not isinstance(raw, dict):
            continue
        base = raw.get("Base") if isinstance(raw.get("Base"), dict) else raw
        # screp embeds Base fields via embedding; JSON usually flattens Frame/PlayerID/Type
        frame = raw.get("Frame", base.get("Frame") if isinstance(base, dict) else None)
        player_id = raw.get("PlayerID", base.get("PlayerID") if isinstance(base, dict) else None)
        typ = raw.get("Type") or (base.get("Type") if isinstance(base, dict) else None)
        opcode = _enum_id(typ)
        if frame is None or player_id is None or opcode is None:
            continue
        unit_id = _enum_id(raw.get("Unit"))
        tech_id = _enum_id(raw.get("Tech"))
        upgrade_id = _enum_id(raw.get("Upgrade"))
        x, y = _extract_pos(raw)
        target_tag = _extract_target_tag(raw)
        cmds_out.append(
            _normalize_cmd(
                int(frame),
                int(player_id),
                int(opcode),
                name=_enum_name(typ),
                unit_id=unit_id,
                tech_id=tech_id,
                upgrade_id=upgrade_id,
                x=x,
                y=y,
                target_tag=target_tag,
            )
        )

    player_apm: Dict[int, Dict[str, Any]] = {}
    computed = data.get("Computed") or {}
    for desc in computed.get("PlayerDescs") or []:
        if not isinstance(desc, dict):
            continue
        pid = int(desc.get("PlayerID", desc.get("PlayerId", -1)))
        if pid < 0:
            continue
        player_apm[pid] = {
            "player_id": pid,
            "apm": int(desc.get("APM") or 0),
            "eapm": int(desc.get("EAPM") or 0),
            "cmd_count": int(desc.get("CmdCount") or 0),
            "effective_cmd_count": int(desc.get("EffectiveCmdCount") or 0),
        }

    return {
        "loader": "screp_json",
        "frames": frames,
        "map": map_name,
        "title": str(header.get("Title") or ""),
        "players": players_out,
        "commands": cmds_out,
        "player_apm": player_apm,
        "raw_header": {
            "frames": frames,
            "map": map_name,
            "engine": _enum_name(header.get("Engine")),
            "version": str(header.get("Version") or ""),
        },
    }


def load_screp_json_file(path: Path) -> Dict[str, Any]:
    text = path.read_text(encoding="utf-8")
    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError(f"screp JSON root must be object: {path}")
    out = parse_screp_json(data)
    out["loader"] = "screp_json"
    out["source_path"] = str(path.resolve())
    return out


def run_screp(rep_path: Path, screp_bin: str) -> Dict[str, Any]:
    """Invoke screp CLI and parse JSON (Header + Commands + Computed)."""
    cmd = [screp_bin, "-cmds", "-indent=false", str(rep_path)]
    proc = subprocess.run(
        cmd,
        check=False,
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"screp failed ({proc.returncode}): {proc.stderr.strip() or proc.stdout[:200]}"
        )
    data = json.loads(proc.stdout)
    out = parse_screp_json(data)
    out["loader"] = "screp"
    out["source_path"] = str(rep_path.resolve())
    return out


# ----- modern Remaster fallback (zlib sections) ---------------------------------


def _read_i32(buf: bytes, off: int) -> Tuple[int, int]:
    if off + 4 > len(buf):
        raise ValueError("truncated int32")
    return struct.unpack_from("<i", buf, off)[0], off + 4


def _decompress_section_payload(buf: bytes, off: int, expected_size: int) -> Tuple[bytes, int]:
    """Read checksum + chunk count + zlib/raw chunks → expected_size bytes."""
    _checksum, off = _read_i32(buf, off)
    count, off = _read_i32(buf, off)
    if count < 0 or count > 10_000:
        raise ValueError(f"unreasonable section chunk count: {count}")
    out = bytearray()
    for _ in range(count):
        length, off = _read_i32(buf, off)
        if length < 0 or off + length > len(buf):
            raise ValueError("truncated compressed chunk")
        chunk = buf[off : off + length]
        off += length
        if (
            length > 4
            and chunk[0] == 0x78
            and ((chunk[0] << 8) | chunk[1]) % 31 == 0
        ):
            out.extend(zlib.decompress(chunk))
        else:
            out.extend(chunk)
    if expected_size > 0 and len(out) < expected_size:
        # Allow slight shortfall but keep what we have; pad for header parse.
        out.extend(b"\x00" * (expected_size - len(out)))
    elif expected_size > 0:
        out = out[:expected_size]
    return bytes(out), off


def _parse_header_section(data: bytes) -> Dict[str, Any]:
    if len(data) < 0xA1 + 36:
        raise ValueError("header section too short")
    frames = struct.unpack_from("<I", data, 0x01)[0]
    title = _c_string(data[0x18 : 0x18 + 28])
    map_name = _c_string(data[0x61 : 0x61 + 26])
    players: List[Dict[str, Any]] = []
    for i in range(12):
        base = 0xA1 + i * 36
        slot = data[base : base + 36]
        if len(slot) < 36:
            break
        player_id = slot[4]
        ptype = slot[8]
        race = slot[9]
        team = slot[10]
        name = _c_string(slot[11:36])
        # type 0 = inactive / empty in many dumps; keep named slots
        if not name and ptype == 0:
            continue
        players.append(
            {
                "player_id": int(player_id),
                "name": name,
                "race": str(race),
                "type": str(ptype),
                "team": int(team),
                "slot": i,
            }
        )
    return {
        "frames": int(frames),
        "title": title,
        "map": map_name or title,
        "players": players,
    }


def _skip_select_payload(data: bytes, pos: int, end: int, tag_stride: int) -> int:
    if pos >= end:
        return end
    count = data[pos]
    pos += 1
    need = count * tag_stride
    if pos + need > end:
        return end
    return pos + need


def _parse_commands_section(data: bytes) -> List[Dict[str, Any]]:
    cmds: List[Dict[str, Any]] = []
    pos = 0
    n = len(data)
    while pos + 5 <= n:
        frame = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        block_size = data[pos]
        pos += 1
        block_end = pos + block_size
        if block_end > n:
            break
        while pos + 2 <= block_end:
            player_id = data[pos]
            opcode = data[pos + 1]
            pos += 2
            unit_id = tech_id = upgrade_id = None
            x = y = target_tag = None
            payload_size = _CMD_PAYLOAD.get(opcode)

            if opcode in (0x09, 0x0A, 0x0B):
                pos = _skip_select_payload(data, pos, block_end, 2)
            elif opcode in (0x63, 0x64, 0x65):
                pos = _skip_select_payload(data, pos, block_end, 4)
            elif payload_size is None:
                # Unknown — abandon rest of this block.
                pos = block_end
                break
            elif payload_size == 0:
                pass
            else:
                if pos + payload_size > block_end:
                    pos = block_end
                    break
                payload = data[pos : pos + payload_size]
                pos += payload_size
                if opcode in (0x1F, 0x23, 0x35) and len(payload) >= 2:
                    unit_id = struct.unpack_from("<H", payload, 0)[0]
                elif opcode == 0x0C and len(payload) >= 7:
                    # order + x + y + unit_type
                    x = struct.unpack_from("<H", payload, 1)[0]
                    y = struct.unpack_from("<H", payload, 3)[0]
                    unit_id = struct.unpack_from("<H", payload, 5)[0]
                elif opcode == 0x14 and len(payload) >= 9:
                    x, y = struct.unpack_from("<HH", payload, 0)
                    target_tag = struct.unpack_from("<H", payload, 4)[0]
                    unit_id = struct.unpack_from("<H", payload, 6)[0]
                elif opcode == 0x15 and len(payload) >= 10:
                    x, y = struct.unpack_from("<HH", payload, 0)
                    target_tag = struct.unpack_from("<H", payload, 4)[0]
                    unit_id = struct.unpack_from("<H", payload, 6)[0]
                elif opcode == 0x60 and len(payload) >= 11:
                    x, y = struct.unpack_from("<HH", payload, 0)
                    target_tag = struct.unpack_from("<I", payload, 4)[0]
                    unit_id = struct.unpack_from("<H", payload, 8)[0]
                elif opcode == 0x61 and len(payload) >= 12:
                    x, y = struct.unpack_from("<HH", payload, 0)
                    target_tag = struct.unpack_from("<I", payload, 4)[0]
                    unit_id = struct.unpack_from("<H", payload, 8)[0]
                elif opcode == 0x30 and len(payload) >= 1:
                    tech_id = payload[0]
                elif opcode == 0x32 and len(payload) >= 1:
                    upgrade_id = payload[0]

            cmds.append(
                _normalize_cmd(
                    frame,
                    player_id,
                    opcode,
                    unit_id=unit_id,
                    tech_id=tech_id,
                    upgrade_id=upgrade_id,
                    x=x,
                    y=y,
                    target_tag=target_tag,
                )
            )
        pos = block_end
    return cmds


def _estimate_player_apm(
    commands: Sequence[Dict[str, Any]], frames: int
) -> Dict[int, Dict[str, Any]]:
    counts: Dict[int, int] = {}
    for c in commands:
        pid = int(c["player_id"])
        counts[pid] = counts.get(pid, 0) + 1
    minutes = max(frames, 1) / float(FPS * 60)
    out: Dict[int, Dict[str, Any]] = {}
    for pid, count in counts.items():
        apm = int(round(count / minutes)) if minutes > 0 else 0
        out[pid] = {
            "player_id": pid,
            "apm": apm,
            "eapm": 0,  # fallback cannot compute EAPM
            "cmd_count": count,
            "effective_cmd_count": 0,
        }
    return out


def parse_modern_rep_bytes(buf: bytes) -> Dict[str, Any]:
    """Best-effort modern (1.18+) Remaster replay parse (header + commands)."""
    if len(buf) < 30:
        raise ValueError("file too small to be a Remaster replay")

    rid = buf[12:16]
    if rid not in (b"seRS", b"reRS"):
        # Might still be modern if zlib at 28; require ID for safety.
        raise ValueError("not a modern Remaster replay (missing seRS/reRS id)")

    modern121 = rid == b"seRS"
    off = 0

    # Section 0: replay ID (fixed size 4)
    _id_data, off = _decompress_section_payload(buf, off, 4)
    if modern121:
        # 4-byte encoded length between section 0 and 1
        if off + 4 > len(buf):
            raise ValueError("truncated modern121 inter-section length")
        off += 4

    # Section 1: header 0x279
    header_data, off = _decompress_section_payload(buf, off, 0x279)
    header = _parse_header_section(header_data)

    # Section 2: commands — size prefix section (4 bytes) then payload
    size_bytes, off = _decompress_section_payload(buf, off, 4)
    cmd_size = struct.unpack_from("<I", size_bytes, 0)[0]
    if cmd_size > 50_000_000:
        raise ValueError(f"unreasonable commands size: {cmd_size}")
    cmd_data, off = _decompress_section_payload(buf, off, cmd_size)
    # If zlib produced more/less, prefer actual decompressed length
    commands = _parse_commands_section(cmd_data[:cmd_size] if cmd_size else cmd_data)

    player_apm = _estimate_player_apm(commands, header["frames"])
    return {
        "loader": "fallback",
        "frames": header["frames"],
        "map": header["map"],
        "title": header["title"],
        "players": header["players"],
        "commands": commands,
        "player_apm": player_apm,
        "raw_header": {
            "frames": header["frames"],
            "map": header["map"],
            "modern121": modern121,
        },
    }


def load_modern_rep_file(path: Path) -> Dict[str, Any]:
    out = parse_modern_rep_bytes(path.read_bytes())
    out["source_path"] = str(path.resolve())
    return out


def build_modern_rep_bytes(
    *,
    frames: int,
    map_name: str,
    title: str,
    players: Sequence[Dict[str, Any]],
    commands: Sequence[Dict[str, Any]],
    modern121: bool = True,
) -> bytes:
    """Build a minimal modern zlib Remaster .rep for fixtures/tests."""

    def zlib_chunk(payload: bytes) -> bytes:
        compressed = zlib.compress(payload, level=6)
        return struct.pack("<i", len(compressed)) + compressed

    def raw_chunk(payload: bytes) -> bytes:
        return struct.pack("<i", len(payload)) + payload

    def section(payload: bytes, *, compress: bool = True) -> bytes:
        # checksum (ignored) + chunk count 1 + one chunk
        chunk = zlib_chunk(payload) if compress else raw_chunk(payload)
        return struct.pack("<ii", 0, 1) + chunk

    # Header 0x279
    hdr = bytearray(0x279)
    hdr[0] = 0  # engine
    struct.pack_into("<I", hdr, 0x01, int(frames))
    t = title.encode("utf-8")[:27]
    hdr[0x18 : 0x18 + len(t)] = t
    m = map_name.encode("utf-8")[:25]
    hdr[0x61 : 0x61 + len(m)] = m
    for i, p in enumerate(list(players)[:12]):
        base = 0xA1 + i * 36
        struct.pack_into("<H", hdr, base, i)  # slot id
        hdr[base + 4] = int(p.get("player_id", i)) & 0xFF
        hdr[base + 8] = int(p.get("type", 2)) & 0xFF  # human-ish
        hdr[base + 9] = int(p.get("race", 1)) & 0xFF
        hdr[base + 10] = int(p.get("team", 1)) & 0xFF
        name = str(p.get("name", f"P{i}")).encode("utf-8")[:24]
        hdr[base + 11 : base + 11 + len(name)] = name

    # Commands stream
    # Group by frame for block encoding.
    by_frame: Dict[int, List[Dict[str, Any]]] = {}
    for c in commands:
        by_frame.setdefault(int(c["frame"]), []).append(c)

    cmd_buf = bytearray()
    for frame in sorted(by_frame):
        block = bytearray()
        for c in by_frame[frame]:
            opcode = int(c["opcode"]) & 0xFF
            block.append(int(c["player_id"]) & 0xFF)
            block.append(opcode)
            if opcode == 0x1F:
                block += struct.pack("<H", int(c.get("unit_id") or 0))
            elif opcode == 0x0C:
                block.append(0x1F)  # PlaceProtossBuilding-ish
                bx = int(c["x"]) if c.get("x") is not None else 10
                by = int(c["y"]) if c.get("y") is not None else 20
                block += struct.pack("<HH", bx, by)
                block += struct.pack("<H", int(c.get("unit_id") or 0))
            elif opcode == 0x14:
                rx = int(c["x"]) if c.get("x") is not None else 0
                ry = int(c["y"]) if c.get("y") is not None else 0
                tag = int(c.get("target_tag") or 0)
                ut = int(c.get("unit_id") or 0)
                block += struct.pack("<HHHHB", rx, ry, tag, ut, 0)
            elif opcode == 0x60:
                rx = int(c["x"]) if c.get("x") is not None else 0
                ry = int(c["y"]) if c.get("y") is not None else 0
                tag = int(c.get("target_tag") or 0)
                ut = int(c.get("unit_id") or 0)
                block += struct.pack("<HHIHB", rx, ry, tag, ut, 0)
            elif opcode == 0x30:
                block.append(int(c.get("tech_id") or 0) & 0xFF)
            elif opcode == 0x32:
                block.append(int(c.get("upgrade_id") or 0) & 0xFF)
            elif opcode == 0x27:
                pass
            elif opcode in (0x63, 0x64, 0x65):
                block.append(1)
                block += struct.pack("<HH", 1, 0)
            else:
                # zero-payload known cmds only in fixtures
                pass
        if len(block) > 255:
            raise ValueError("fixture command block too large")
        cmd_buf += struct.pack("<I", frame)
        cmd_buf.append(len(block))
        cmd_buf += block

    out = bytearray()
    rid = b"seRS" if modern121 else b"reRS"
    # Replay ID must be raw so bytes[12:16] == seRS/reRS (screp detectRepFormat).
    out += section(rid, compress=False)
    if modern121:
        out += struct.pack("<i", 0)  # inter-section length placeholder
    out += section(bytes(hdr), compress=True)
    # Commands: size prefix section then data section
    out += section(struct.pack("<I", len(cmd_buf)), compress=True)
    out += section(bytes(cmd_buf), compress=True)
    return bytes(out)


def load_replay(
    path: str | Path,
    *,
    screp: Optional[str] = None,
    prefer_json: bool = True,
    allow_fallback: bool = True,
) -> Dict[str, Any]:
    """Load a replay from .rep / .json using screp when available.

    Order: explicit JSON → sidecar JSON → screp CLI → modern fallback.
    """
    p = Path(path).expanduser().resolve()
    if not p.exists():
        raise FileNotFoundError(p)

    if p.suffix.lower() == ".json":
        return load_screp_json_file(p)

    if prefer_json:
        for side in (p.with_suffix(".json"), Path(str(p) + ".json")):
            if side.is_file():
                out = load_screp_json_file(side)
                out["rep_path"] = str(p)
                return out

    screp_bin = _find_screp(screp)
    if screp_bin:
        try:
            out = run_screp(p, screp_bin)
            out["rep_path"] = str(p)
            return out
        except (RuntimeError, json.JSONDecodeError, OSError):
            if not allow_fallback:
                raise

    if not allow_fallback:
        raise RuntimeError("screp unavailable and fallback disabled")

    out = load_modern_rep_file(p)
    out["rep_path"] = str(p)
    return out


def default_player_id(replay: Dict[str, Any]) -> int:
    """Pick the first human-ish player with commands, else lowest player_id."""
    apm = replay.get("player_apm") or {}
    if apm:
        # Prefer highest cmd_count
        best = max(apm.values(), key=lambda d: int(d.get("cmd_count") or 0))
        if int(best.get("cmd_count") or 0) > 0:
            return int(best["player_id"])
    cmds = replay.get("commands") or []
    if cmds:
        return int(cmds[0]["player_id"])
    players = replay.get("players") or []
    if players:
        return int(players[0]["player_id"])
    return 0
