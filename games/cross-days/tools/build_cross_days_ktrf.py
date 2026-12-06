#!/usr/bin/env python3
"""Deterministic KTRF v0.1 compiler for Cross Days (profile: overflow.cross-days).

Compiles a normalized metadata-only Cross Days route IR JSON (zero dialogue or
commercial text) into a canonical KTRF binary container conforming strictly to
Kotonoha's generic Ktrf.cpp / KtrfTyped.cpp / KtrfRuntime.cpp / KtrfRouter.cpp
/ KtrfAdapter.cpp specifications.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

KTRF_NULL_INDEX = 0xFFFFFFFF
KTRF_SECTION_REQUIRED = 1
KTRF_FEATURE_REQUIRED = 1
KTRF_RSRC_REQUIRED_FLAGS = 0x3  # REQUIRED (1) | HAS_REQUIRED (2)
KTRF_TRAN_TERMINAL = 1
KTRF_TRAN_HAS_TRIGGERS = 2

VAR_INT32 = 2
SCALAR_INT64 = 3
VAL_LITERAL = 1
VAL_VARIABLE = 2
VAL_EXPRESSION = 3

EFF_SET = 1
EFF_ADD = 2
EFF_REGISTER_ENDING = 4
EFF_CALL_HOOK = 5

PROFILE_ID = "overflow.cross-days"
PROFILE_VERSION = "1.0.0"
SCENE_SCHEME = "overflow.cross-days:scene-key"
SCENE_MEDIA_TYPE = "application/x-overflow-ors"
HOOK_CONTRACT = "overflow.cross-days.callback/1.0.0"
NEW_GAME_ENTRY_ID = "cd:entry:new-game"


def u32(v: int) -> bytes:
    return struct.pack("<I", v & 0xFFFFFFFF)


def i64_u64(v: int) -> int:
    return struct.unpack("<Q", struct.pack("<q", v))[0]


def pack_value_ref_literal_i64(val: int) -> bytes:
    return struct.pack("<BBBBIIQI", VAL_LITERAL, SCALAR_INT64, 0, 0, 0, 0, i64_u64(val), 0)


def pack_value_ref_var(var_idx: int) -> bytes:
    return struct.pack("<BBBBIIQI", VAL_VARIABLE, 0, 0, 0, var_idx, 0, 0, 0)


def pack_value_ref_expr(expr_idx: int) -> bytes:
    return struct.pack("<BBBBIIQI", VAL_EXPRESSION, 0, 0, 0, expr_idx, 0, 0, 0)


def build_ktrf_container(sections: list[tuple[str, int, int, bytes]]) -> bytes:
    """Build a canonical 96-byte-header KTRF v0.1 binary matching Kotonoha_KtrfBuild."""
    count = len(sections)
    header_size = 96
    entry_size = 48
    offset = header_size + count * entry_size
    offsets: list[int] = []
    for _tag, _flags, _items, payload in sections:
        offset = (offset + 7) & ~7
        offsets.append(offset)
        offset += len(payload)
    total_size = offset

    buf = bytearray(total_size)
    buf[0:4] = b"KTRF"
    struct.pack_into("<HHHH", buf, 4, 0, 1, header_size, entry_size)
    struct.pack_into("<I", buf, 16, count)
    struct.pack_into("<QQ", buf, 24, header_size, total_size)
    buf[40] = 1  # little-endian
    buf[41] = 1  # sha256

    for i, (tag, flags, item_count, payload) in enumerate(sections):
        sec_off = offsets[i]
        if payload:
            buf[sec_off : sec_off + len(payload)] = payload
        crc = zlib.crc32(payload) & 0xFFFFFFFF
        entry_off = header_size + i * entry_size
        buf[entry_off : entry_off + 4] = tag.encode("ascii")
        struct.pack_into(
            "<IQQQIII",
            buf,
            entry_off + 4,
            flags,
            sec_off,
            len(payload),
            len(payload),
            item_count,
            8,
            crc,
        )

    sha = hashlib.sha256(buf[header_size:]).digest()
    buf[48:80] = sha
    header_crc = zlib.crc32(buf[:header_size]) & 0xFFFFFFFF
    struct.pack_into("<I", buf, 44, header_crc)
    return bytes(buf)


def compile_ir_to_ktrf(ir: dict) -> tuple[bytes, dict]:
    # 1. Collect all scene nodes (1691 canonical + 3 retail script-variant nodes = 1694)
    coord_to_node_id: dict[tuple[int, int], str] = {}
    node_specs: dict[str, dict] = {}

    for n in ir["nodes"]:
        r, s, sk = int(n["route"]), int(n["scene"]), str(n["scene_key"])
        nid = f"cd:node:r{r:02d}:s{s:03d}"
        coord_to_node_id[(r, s)] = nid
        node_specs[nid] = {
            "id": nid,
            "kind": "ktrf:scene",
            "label": sk,
            "scene_key": sk,
            "route": r,
            "scene": s,
        }

    # Add the 3 machine-code-verified script-variant physical nodes (no invention):
    # - (29,129) -> 04/04-A0-H06A (SCENE=89, BS04A0H06=129)
    # - (29,130) -> 04/04-A0-H06B (SCENE=89, BS04A0H06=130)
    # - (18, 85, choice==0) -> 03/03-Y0-F08 while SCENE=87 (03/03-Y0-F07)
    variant_nodes = [
        ("cd:node:r18:s087:var_f08", "03/03-Y0-F08", 18, 87),
        ("cd:node:r29:s089:var_a", "04/04-A0-H06A", 29, 89),
        ("cd:node:r29:s089:var_b", "04/04-A0-H06B", 29, 89),
    ]
    variant_lookup: dict[tuple[int, int, str], str] = {}
    for vid, vsk, vr, vs in variant_nodes:
        node_specs[vid] = {
            "id": vid,
            "kind": "ktrf:scene",
            "label": vsk,
            "scene_key": vsk,
            "route": vr,
            "scene": vs,
        }
        variant_lookup[(vr, vs, vsk)] = vid

    # Canonical node ordering by UTF-8 id
    sorted_node_ids = sorted(node_specs.keys(), key=lambda x: x.encode("utf-8"))
    node_id_to_idx = {nid: i for i, nid in enumerate(sorted_node_ids)}

    # Canonical resources: one per unique resource id (1-to-1 with scene nodes)
    rsrc_specs = []
    node_to_rsrc_id = {}
    for nid in sorted_node_ids:
        rid = f"cd:rsrc:{nid[8:]}"
        node_to_rsrc_id[nid] = rid
        rsrc_specs.append((rid, node_specs[nid]["scene_key"]))
    rsrc_specs.sort(key=lambda item: item[0].encode("utf-8"))
    rsrc_id_to_idx = {rid: i for i, (rid, _sk) in enumerate(rsrc_specs)}

    # 2. Collect all variables referenced in IR
    var_defs: dict[str, tuple[str, int]] = {
        "cd:var:internal:choice_result": ("ktrf:internal", -2),
        "cd:var:session:ROOT": ("ktrf:session", 0),
        "cd:var:session:SCENE": ("ktrf:session", 0),
        "cd:var:global:AllClear": ("ktrf:global", 0),
        "cd:var:global:EndClear": ("ktrf:global", 0),
        "cd:var:global:EndNo": ("ktrf:global", 0),
        "cd:var:global:FLAG_LOGO": ("ktrf:global", 0),
    }
    for fflag in ir["feeling_flags"]:
        var_defs[f"cd:var:session:{fflag}"] = ("ktrf:session", 0)
    for sp_key in ir["sp_checkpoints"]:
        var_defs[f"cd:var:global:{sp_key}"] = ("ktrf:global", 0)
    for rep_key in ir["replay_keys"]:
        var_defs[f"cd:var:global:{rep_key}"] = ("ktrf:global", 0)

    def sym_to_var_id(sym: list) -> str:
        kind = sym[0]
        if kind == "choice":
            return "cd:var:internal:choice_result"
        if kind in ("session_int", "session_bool"):
            vid = f"cd:var:session:{sym[1]}"
            var_defs.setdefault(vid, ("ktrf:session", 0))
            return vid
        if kind == "global_bool":
            vid = f"cd:var:global:{sym[1]}"
            var_defs.setdefault(vid, ("ktrf:global", 0))
            return vid
        if kind == "standard_gt":
            vid = f"cd:var:session:{sym[1]}"
            var_defs.setdefault(vid, ("ktrf:session", 0))
            return vid
        raise ValueError(f"Unsupported sym: {sym}")

    # Expand all transitions (including duplicating base node transitions onto the 3 variant nodes)
    raw_transitions = list(ir["next_transitions"])
    for vid, _vsk, vr, vs in variant_nodes:
        for e in ir["next_transitions"]:
            if e["src_route"] == vr and e["src_scene"] == vs:
                clone_e = dict(e)
                clone_e["override_src_node_id"] = vid
                raw_transitions.append(clone_e)

    # First pass: register all variables used in conditions and effects
    choice_node_ids: set[str] = set()
    for e in raw_transitions:
        src_nid = e.get("override_src_node_id") or coord_to_node_id[(e["src_route"], e["src_scene"])]
        for c in e["conds"]:
            if c["kind"] == "cmp":
                sym_to_var_id(c["sym"])
                if c["sym"][0] == "choice":
                    choice_node_ids.add(src_nid)
            elif c["kind"] == "cmp_sym":
                sym_to_var_id(c["lhs"])
                sym_to_var_id(c["rhs"])
        for eff in e["effects"]:
            ek = eff[0]
            if ek in ("set_session_int", "set_session_bool"):
                var_defs.setdefault(f"cd:var:session:{eff[1]}", ("ktrf:session", 0))
            elif ek == "set_global_bool":
                var_defs.setdefault(f"cd:var:global:{eff[1]}", ("ktrf:global", 0))
            elif ek == "feeling":
                var_defs.setdefault(f"cd:var:session:{eff[1]}", ("ktrf:session", 0))
            elif ek == "checkpoint":
                var_defs.setdefault(f"cd:var:global:{eff[1]}", ("ktrf:global", 0))

    sorted_var_ids = sorted(var_defs.keys(), key=lambda x: x.encode("utf-8"))
    var_id_to_idx = {vid: i for i, vid in enumerate(sorted_var_ids)}

    # 3. Hooks & Endings
    hooks = [
        ("cd:hook:checkpoint", "overflow.cross-days:checkpoint", HOOK_CONTRACT),
        ("cd:hook:clear-session", "overflow.cross-days:clear-session", HOOK_CONTRACT),
    ]
    hooks.sort(key=lambda x: x[0].encode("utf-8"))
    hook_id_to_idx = {h[0]: i for i, h in enumerate(hooks)}

    endings = []
    for code in range(23):
        eid = f"cd:ending:{code:02d}"
        label = ir["endings_ini"][str(code)]
        endings.append((eid, label, code))
    endings.sort(key=lambda x: x[0].encode("utf-8"))
    ending_code_to_idx = {code: i for i, (_eid, _lbl, code) in enumerate(endings)}

    # 4. Build deduplicated EXPR and EFFT specs
    # Expression spec key -> (op, tuple of arg specs)
    # Arg spec: ("var", var_id) | ("i64", int) | ("expr", expr_key)
    expr_registry: dict[tuple, str] = {}
    expr_defs: dict[str, tuple[str, list[tuple]]] = {}

    def intern_expr(op: str, args: list[tuple]) -> str:
        key = (op, tuple(args))
        if key in expr_registry:
            return expr_registry[key]
        h = hashlib.sha256(json.dumps(key).encode("utf-8")).hexdigest()[:12]
        eid = f"cd:expr:{op.split(':')[1]}:{h}"
        assert eid not in expr_defs or expr_defs[eid] == (op, args)
        expr_registry[key] = eid
        expr_defs[eid] = (op, args)
        return eid

    def compile_atom_cond(c: dict) -> str:
        if c["kind"] == "cmp":
            sym = c["sym"]
            op = c["op"]
            rhs = int(c["rhs"])
            if sym[0] == "standard_gt":
                # FUN_10004930 returns 1 iff SessionInt(flag) > thresh
                vid = sym_to_var_id(sym)
                thresh = int(sym[2])
                if (op == "!=" and rhs == 0) or (op == "==" and rhs == 1):
                    return intern_expr("ktrf:gt", [("var", vid), ("i64", thresh)])
                if (op == "==" and rhs == 0) or (op == "!=" and rhs == 1):
                    return intern_expr("ktrf:le", [("var", vid), ("i64", thresh)])
                raise ValueError(f"Unexpected standard_gt cmp: {c}")
            vid = sym_to_var_id(sym)
            if op == "==":
                return intern_expr("ktrf:eq", [("var", vid), ("i64", rhs)])
            if op == "!=":
                return intern_expr("ktrf:ne", [("var", vid), ("i64", rhs)])
            if op == ">":
                return intern_expr("ktrf:gt", [("var", vid), ("i64", rhs)])
            if op == "<=":
                return intern_expr("ktrf:le", [("var", vid), ("i64", rhs)])
            if op == "<":
                return intern_expr("ktrf:gt", [("i64", rhs), ("var", vid)])
            if op == ">=":
                return intern_expr("ktrf:le", [("i64", rhs), ("var", vid)])
            raise ValueError(f"Unsupported op {op}")
        if c["kind"] == "cmp_sym":
            lvid = sym_to_var_id(c["lhs"])
            rvid = sym_to_var_id(c["rhs"])
            op = c["op"]
            if op == "==":
                return intern_expr("ktrf:eq", [("var", lvid), ("var", rvid)])
            if op == "!=":
                return intern_expr("ktrf:ne", [("var", lvid), ("var", rvid)])
            if op == ">":
                return intern_expr("ktrf:gt", [("var", lvid), ("var", rvid)])
            if op == "<=":
                return intern_expr("ktrf:le", [("var", lvid), ("var", rvid)])
            if op == "<":
                return intern_expr("ktrf:gt", [("var", rvid), ("var", lvid)])
            if op == ">=":
                return intern_expr("ktrf:le", [("var", rvid), ("var", lvid)])
            raise ValueError(f"Unsupported cmp_sym op {op}")
        raise ValueError(c)

    def compile_conds(conds: list[dict]) -> str | None:
        if not conds:
            return None
        atoms = [compile_atom_cond(c) for c in conds]
        if len(atoms) == 1:
            return atoms[0]
        return intern_expr("ktrf:and", [("expr", a) for a in atoms])

    # Effects deduplication
    eff_registry: dict[tuple, str] = {}
    eff_defs: dict[str, tuple] = {}

    def intern_effect(spec: tuple) -> str:
        if spec in eff_registry:
            return eff_registry[spec]
        h = hashlib.sha256(json.dumps(spec).encode("utf-8")).hexdigest()[:12]
        fid = f"cd:eff:{spec[0]}:{h}"
        assert fid not in eff_defs or eff_defs[fid] == spec
        eff_registry[spec] = fid
        eff_defs[fid] = spec
        return fid

    # Compile all transitions
    tran_specs = []
    for idx, e in enumerate(raw_transitions):
        src_nid = e.get("override_src_node_id") or coord_to_node_id[(e["src_route"], e["src_scene"])]
        pred_eid = compile_conds(e["conds"])
        eff_ids: list[str] = []
        for eff in e["effects"]:
            ek = eff[0]
            if ek in ("set_session_int", "set_session_bool"):
                eff_ids.append(intern_effect(("set", f"cd:var:session:{eff[1]}", int(eff[2]))))
            elif ek == "set_global_bool":
                eff_ids.append(intern_effect(("set", f"cd:var:global:{eff[1]}", int(eff[2]))))
            elif ek == "feeling":
                eff_ids.append(intern_effect(("add", f"cd:var:session:{eff[1]}", int(eff[2]))))
            elif ek == "checkpoint":
                eff_ids.append(intern_effect(("set", f"cd:var:global:{eff[1]}", 1)))
                eff_ids.append(intern_effect(("hook", "cd:hook:checkpoint")))
            elif ek == "clear_session":
                eff_ids.append(intern_effect(("hook", "cd:hook:clear-session")))
            elif ek == "register_ending":
                eff_ids.append(intern_effect(("ending", int(eff[1]))))
            else:
                raise ValueError(f"Unknown effect {eff}")

        # Reset internal choice_result when leaving a choice node
        if src_nid in choice_node_ids:
            eff_ids.append(intern_effect(("set", "cd:var:internal:choice_result", -2)))

        is_term = bool(e["terminal"])
        if is_term:
            dst_nid = None
        else:
            dr, ds, dsk = int(e["dst_route"]), int(e["dst_scene"]), str(e["dst_script"])
            if (dr, ds, dsk) in variant_lookup:
                dst_nid = variant_lookup[(dr, ds, dsk)]
            else:
                dst_nid = coord_to_node_id[(dr, ds)]
                assert node_specs[dst_nid]["scene_key"] == dsk, f"Mismatch {dst_nid}: {node_specs[dst_nid]['scene_key']} vs {dsk}"

        tid = f"cd:tran:{src_nid[8:]}:p{int(e['priority']):02d}"
        tran_specs.append({
            "id": tid,
            "src_nid": src_nid,
            "dst_nid": dst_nid,
            "priority": int(e["priority"]),
            "pred_eid": pred_eid,
            "eff_ids": eff_ids,
            "terminal": is_term,
        })

    # Canonical sorting of EXPR, EFFT, CHOI, TRAN
    sorted_expr_ids = sorted(expr_defs.keys(), key=lambda x: x.encode("utf-8"))
    expr_id_to_idx = {eid: i for i, eid in enumerate(sorted_expr_ids)}

    sorted_eff_ids = sorted(eff_defs.keys(), key=lambda x: x.encode("utf-8"))
    eff_id_to_idx = {fid: i for i, fid in enumerate(sorted_eff_ids)}

    sorted_choice_nids = sorted(choice_node_ids, key=lambda x: x.encode("utf-8"))
    choice_specs = []
    for nid in sorted_choice_nids:
        choice_specs.append({
            "id": f"cd:choice:{nid[8:]}",
            "nid": nid,
            "result_var_id": "cd:var:internal:choice_result",
            "policy": "ktrf:deferred",
            "options": [("opt:0", 0), ("opt:1", 1)],
            "timeout": -1,
        })
    choice_specs.sort(key=lambda x: x["id"].encode("utf-8"))

    tran_specs.sort(key=lambda x: x["id"].encode("utf-8"))

    # 5. Collect ALL strings into canonical sorted STRS table (index 0 = "")
    strings: set[str] = {
        "",
        "ktrf",
        "0.1.0",
        "overflow.cross-days:retail-jp-385k",
        PROFILE_ID,
        PROFILE_VERSION,
        "cd",
        "urn:kotonoha:profile:overflow.cross-days",
        "urn:kotonoha:ktrf:0.1",
        "ktrf:typed-core",
        "overflow.cross-days:route-proc",
        "1.0.0",
        NEW_GAME_ENTRY_ID,
        "ktrf:next",
        "ktrf:int32",
        "ktrf:internal",
        "ktrf:session",
        "ktrf:global",
        SCENE_SCHEME,
        SCENE_MEDIA_TYPE,
        HOOK_CONTRACT,
        "ktrf:scene",
        "ktrf:bool",
        "ktrf:set",
        "ktrf:add",
        "ktrf:register-ending",
        "ktrf:call-hook",
        "ktrf:deferred",
        "opt:0",
        "opt:1",
    }
    for vid in sorted_var_ids:
        strings.add(vid)
    for rid, sk in rsrc_specs:
        strings.add(rid)
        strings.add(sk)
    for hid, hsym, hcon in hooks:
        strings.add(hid); strings.add(hsym); strings.add(hcon)
    for eid, elbl, _code in endings:
        strings.add(eid); strings.add(elbl)
    for exid in sorted_expr_ids:
        strings.add(exid)
        strings.add(expr_defs[exid][0])
    for fid in sorted_eff_ids:
        strings.add(fid)
    for ch in choice_specs:
        strings.add(ch["id"])
    for nid in sorted_node_ids:
        strings.add(nid)
        strings.add(node_specs[nid]["label"])
    for tr in tran_specs:
        strings.add(tr["id"])

    sorted_strs = [""] + sorted(s for s in strings if s != "")
    sorted_strs[1:] = sorted(sorted_strs[1:], key=lambda s: s.encode("utf-8"))
    str_idx = {s: i for i, s in enumerate(sorted_strs)}

    # 6. Serialize each of the 14 canonical KTRF typed-core sections
    # STRS
    blob = bytearray()
    str_offs = [0]
    for s in sorted_strs:
        b = s.encode("utf-8")
        blob.extend(b)
        str_offs.append(len(blob))
    strs_payload = bytearray()
    strs_payload.extend(struct.pack("<II", len(sorted_strs), len(blob)))
    for off in str_offs:
        strs_payload.extend(u32(off))
    strs_payload.extend(blob)

    # META (32 B)
    meta_payload = struct.pack(
        "<IIIIIIII",
        str_idx["ktrf"],
        str_idx["0.1.0"],
        str_idx["overflow.cross-days:retail-jp-385k"],
        str_idx[PROFILE_ID],
        str_idx[PROFILE_VERSION],
        0,
        0,
        0,
    )

    # NSPC (8 B/rec, sorted by prefix)
    nspc_recs = sorted(
        [("cd", "urn:kotonoha:profile:overflow.cross-days"), ("ktrf", "urn:kotonoha:ktrf:0.1")],
        key=lambda x: x[0].encode("utf-8"),
    )
    nspc_payload = b"".join(struct.pack("<II", str_idx[p], str_idx[u]) for p, u in nspc_recs)

    # FEAT (12 B/rec, sorted by required then id)
    feat_recs = sorted(
        [("ktrf:typed-core", "0.1.0", KTRF_FEATURE_REQUIRED),
         ("overflow.cross-days:route-proc", "1.0.0", KTRF_FEATURE_REQUIRED)],
        key=lambda x: (0 if x[2] == KTRF_FEATURE_REQUIRED else 1, x[0].encode("utf-8")),
    )
    feat_payload = b"".join(struct.pack("<III", str_idx[i], str_idx[v], f) for i, v, f in feat_recs)

    # ENTR (12 B/rec)
    start_nid = coord_to_node_id[(0, 0)]
    entr_payload = struct.pack("<III", str_idx[NEW_GAME_ENTRY_ID], node_id_to_idx[start_nid], str_idx["ktrf:next"])

    # VARS (16 B header + 32 B/rec)
    vars_recs = bytearray()
    for vid in sorted_var_ids:
        scope, default_val = var_defs[vid]
        default_u32 = struct.unpack("<I", struct.pack("<i", default_val))[0]
        vars_recs.extend(
            struct.pack(
                "<IIIBBHIIQ",
                str_idx[vid],
                str_idx["ktrf:int32"],
                str_idx[scope],
                VAR_INT32,
                0,
                0,
                0,
                0,
                default_u32,
            )
        )
    vars_payload = struct.pack("<IIII", len(sorted_var_ids), 32, 16 + len(vars_recs), 0) + bytes(vars_recs)

    # RSRC (24 B/rec)
    rsrc_payload = b"".join(
        struct.pack(
            "<IIIIII",
            str_idx[rid],
            str_idx[SCENE_SCHEME],
            str_idx[sk],
            str_idx[SCENE_MEDIA_TYPE],
            KTRF_RSRC_REQUIRED_FLAGS,
            0,
        )
        for rid, sk in rsrc_specs
    )

    # HOOK (16 B/rec)
    hook_payload = b"".join(
        struct.pack("<IIII", str_idx[hid], str_idx[hsym], str_idx[hcon], 0)
        for hid, hsym, hcon in hooks
    )

    # ENDG (24 B/rec)
    endg_payload = b"".join(
        struct.pack("<IIBBHIQ", str_idx[eid], str_idx[elbl], SCALAR_INT64, 0, 0, 0, i64_u64(code))
        for eid, elbl, code in endings
    )

    # EXPR (24 B header + 32 B/rec + 24 B/arg pool)
    expr_recs = bytearray()
    expr_pool = bytearray()
    arg_cursor = 0
    for exid in sorted_expr_ids:
        op, args = expr_defs[exid]
        expr_recs.extend(
            struct.pack("<IIIIIIII", str_idx[exid], str_idx[op], str_idx["ktrf:bool"], arg_cursor, len(args), 0, 0, 0)
        )
        for ak, av in args:
            if ak == "var":
                expr_pool.extend(pack_value_ref_var(var_id_to_idx[av]))
            elif ak == "i64":
                expr_pool.extend(pack_value_ref_literal_i64(int(av)))
            elif ak == "expr":
                expr_pool.extend(pack_value_ref_expr(expr_id_to_idx[av]))
            else:
                raise ValueError(ak)
        arg_cursor += len(args)
    expr_pool_off = 24 + len(expr_recs)
    expr_payload = (
        struct.pack("<IIIIII", len(sorted_expr_ids), 32, arg_cursor, 24, 24, expr_pool_off)
        + bytes(expr_recs)
        + bytes(expr_pool)
    )

    # EFFT (24 B header + 32 B/rec + 24 B/value pool)
    efft_recs = bytearray()
    efft_pool = bytearray()
    val_cursor = 0
    for fid in sorted_eff_ids:
        spec = eff_defs[fid]
        sk = spec[0]
        if sk == "set":
            vidx = var_id_to_idx[spec[1]]
            efft_recs.extend(struct.pack("<IIBBHIIIII", str_idx[fid], str_idx["ktrf:set"], EFF_SET, 0, 0, vidx, 0, val_cursor, 1, 0))
            efft_pool.extend(pack_value_ref_literal_i64(spec[2]))
            val_cursor += 1
        elif sk == "add":
            vidx = var_id_to_idx[spec[1]]
            efft_recs.extend(struct.pack("<IIBBHIIIII", str_idx[fid], str_idx["ktrf:add"], EFF_ADD, 0, 0, vidx, 0, val_cursor, 1, 0))
            efft_pool.extend(pack_value_ref_literal_i64(spec[2]))
            val_cursor += 1
        elif sk == "ending":
            eidx = ending_code_to_idx[spec[1]]
            efft_recs.extend(struct.pack("<IIBBHIIIII", str_idx[fid], str_idx["ktrf:register-ending"], EFF_REGISTER_ENDING, 0, 0, eidx, 0, val_cursor, 0, 0))
        elif sk == "hook":
            hidx = hook_id_to_idx[spec[1]]
            efft_recs.extend(struct.pack("<IIBBHIIIII", str_idx[fid], str_idx["ktrf:call-hook"], EFF_CALL_HOOK, 0, 0, hidx, 0, val_cursor, 0, 0))
        else:
            raise ValueError(spec)
    efft_pool_off = 24 + len(efft_recs)
    efft_payload = (
        struct.pack("<IIIIII", len(sorted_eff_ids), 32, val_cursor, 24, 24, efft_pool_off)
        + bytes(efft_recs)
        + bytes(efft_pool)
    )

    # CHOI (48 B header + 32 B/choice + 36 B/opt + 28 B/timeout + 4 B/eff)
    choi_recs = bytearray()
    choi_opts = bytearray()
    choi_tos = bytearray()
    opt_cursor = 0
    to_cursor = 0
    for ch in choice_specs:
        choi_recs.extend(
            struct.pack(
                "<IIIIIIII",
                str_idx[ch["id"]],
                node_id_to_idx[ch["nid"]],
                var_id_to_idx[ch["result_var_id"]],
                str_idx[ch["policy"]],
                opt_cursor,
                len(ch["options"]),
                to_cursor,
                0,
            )
        )
        for oid, oval in ch["options"]:
            choi_opts.extend(struct.pack("<IIBBHIQIII", str_idx[oid], KTRF_NULL_INDEX, SCALAR_INT64, 0, 0, 0, i64_u64(oval), 0, 0, 0))
            opt_cursor += 1
        choi_tos.extend(struct.pack("<BBHIQIII", SCALAR_INT64, 0, 0, 0, i64_u64(ch["timeout"]), 0, 0, 0))
        to_cursor += 1
    co = 48
    oo = co + len(choi_recs)
    to = oo + len(choi_opts)
    eo = to + len(choi_tos)
    choi_payload = (
        struct.pack("<IIIIIIIIIIII", len(choice_specs), 32, opt_cursor, 36, to_cursor, 28, 0, 4, co, oo, to, eo)
        + bytes(choi_recs)
        + bytes(choi_opts)
        + bytes(choi_tos)
    )

    # NODE (24 B header + 32 B/node + 4 B/rsrc pool)
    node_recs = bytearray()
    node_pool = bytearray()
    rsrc_cursor = 0
    for nid in sorted_node_ids:
        ns = node_specs[nid]
        node_recs.extend(
            struct.pack("<IIIIIIII", str_idx[nid], str_idx["ktrf:scene"], str_idx[ns["label"]], rsrc_cursor, 1, 0, 0, 0)
        )
        node_pool.extend(u32(rsrc_id_to_idx[node_to_rsrc_id[nid]]))
        rsrc_cursor += 1
    node_pool_off = 24 + len(node_recs)
    node_payload = (
        struct.pack("<IIIIII", len(sorted_node_ids), 32, rsrc_cursor, 4, 24, node_pool_off)
        + bytes(node_recs)
        + bytes(node_pool)
    )

    # TRAN (32 B header + 48 B/tran + 4 B/eff pool + 4 B/trigger pool)
    tran_recs = bytearray()
    tran_effs = bytearray()
    te_cursor = 0
    for tr in tran_specs:
        src_i = node_id_to_idx[tr["src_nid"]]
        dst_i = KTRF_NULL_INDEX if tr["terminal"] else node_id_to_idx[tr["dst_nid"]]
        pred_i = KTRF_NULL_INDEX if tr["pred_eid"] is None else expr_id_to_idx[tr["pred_eid"]]
        tflags = KTRF_TRAN_TERMINAL if tr["terminal"] else 0
        tran_recs.extend(
            struct.pack(
                "<IIIIIIIIIIII",
                str_idx[tr["id"]],
                src_i,
                dst_i,
                tr["priority"],
                pred_i,
                te_cursor,
                len(tr["eff_ids"]),
                0,
                0,
                tflags,
                0,
                0,
            )
        )
        for fid in tr["eff_ids"]:
            tran_effs.extend(u32(eff_id_to_idx[fid]))
        te_cursor += len(tr["eff_ids"])
    te_off = 32 + len(tran_recs)
    tt_off = te_off + len(tran_effs)
    tran_payload = (
        struct.pack("<IIIIIIII", len(tran_specs), 48, te_cursor, 4, 0, 4, te_off, tt_off)
        + bytes(tran_recs)
        + bytes(tran_effs)
    )

    # Optional profile-specific sections (flags = 0, sorted canonically after TRAN):
    # - CDBK: exact _GetBackScriptFile@8 rule table (0 dialogue/commercial text)
    # - CDSP: exact SP100..SP417 checkpoint -> (route, scene, node_index) table
    cdbk_rules = sorted(
        ir.get("back_transitions", []),
        key=lambda b: (int(b["src_route"]), int(b["src_scene"]), int(b.get("priority", 0))),
    )
    cdbk_sym_set: set[str] = set()
    for b in cdbk_rules:
        for c in b.get("conds", []):
            if c.get("kind") == "cmp":
                cdbk_sym_set.add(str(c["sym"][1]))
        for ef in b.get("effects", []):
            if ef[0] in ("set_session_int", "set_session_bool", "feeling"):
                cdbk_sym_set.add(str(ef[1]))
    cdbk_syms = sorted(cdbk_sym_set, key=lambda s: s.encode("utf-8"))
    cdbk_str_blob = bytearray(b"\x00")
    cdbk_sym_off: dict[str, int] = {"": 0}
    for s in cdbk_syms:
        cdbk_sym_off[s] = len(cdbk_str_blob)
        cdbk_str_blob.extend(s.encode("utf-8") + b"\x00")

    cdbk_rule_bytes = bytearray()
    cdbk_cond_bytes = bytearray()
    cdbk_eff_bytes = bytearray()
    cond_cursor = 0
    eff_cursor = 0
    for b in cdbk_rules:
        conds = b.get("conds", [])
        effs = b.get("effects", [])
        bflags = 0
        if b.get("terminal"):
            bflags |= 1
        if any(ef[0] == "clear_session" for ef in effs):
            bflags |= 2
        dst_r = -1 if b.get("terminal") else int(b["dst_route"])
        dst_s = -1 if b.get("terminal") else int(b["dst_scene"])
        cdbk_rule_bytes.extend(
            struct.pack(
                "<iiiiIIIII",
                int(b["src_route"]),
                int(b["src_scene"]),
                dst_r,
                dst_s,
                bflags,
                cond_cursor,
                len(conds),
                eff_cursor,
                len(effs),
            )
        )
        for c in conds:
            if c.get("kind") != "cmp":
                raise ValueError(f"Unsupported back cond: {c}")
            op_code = 0 if c["op"] == "==" else 1
            rhs_u32 = struct.unpack("<I", struct.pack("<i", int(c["rhs"])))[0]
            cdbk_cond_bytes.extend(struct.pack("<III", cdbk_sym_off[str(c["sym"][1])], op_code, rhs_u32))
            cond_cursor += 1
        for ef in effs:
            ek = ef[0]
            if ek == "set_session_int":
                val_u32 = struct.unpack("<I", struct.pack("<i", int(ef[2])))[0]
                cdbk_eff_bytes.extend(struct.pack("<III", cdbk_sym_off[str(ef[1])], 0, val_u32))
            elif ek == "set_session_bool":
                val_u32 = struct.unpack("<I", struct.pack("<i", int(ef[2])))[0]
                cdbk_eff_bytes.extend(struct.pack("<III", cdbk_sym_off[str(ef[1])], 1, val_u32))
            elif ek == "feeling":
                val_u32 = struct.unpack("<I", struct.pack("<i", int(ef[2])))[0]
                cdbk_eff_bytes.extend(struct.pack("<III", cdbk_sym_off[str(ef[1])], 2, val_u32))
            elif ek == "clear_session":
                cdbk_eff_bytes.extend(struct.pack("<III", 0, 3, 0))
            else:
                raise ValueError(f"Unsupported back effect: {ef}")
            eff_cursor += 1

    cdbk_payload = (
        struct.pack("<IIIIII", len(cdbk_rules), cond_cursor, eff_cursor, len(cdbk_str_blob), 1, 0)
        + bytes(cdbk_rule_bytes)
        + bytes(cdbk_cond_bytes)
        + bytes(cdbk_eff_bytes)
        + bytes(cdbk_str_blob)
    )

    sp_items = sorted(ir.get("sp_checkpoints", {}).items(), key=lambda kv: kv[0].encode("utf-8"))
    cdsp_recs = bytearray()
    for sp_key, sp_info in sp_items:
        sp_r = int(sp_info["route"])
        sp_s = int(sp_info["scene"])
        sp_nid = coord_to_node_id[(sp_r, sp_s)]
        sp_nidx = node_id_to_idx[sp_nid]
        key_bytes = sp_key.encode("ascii")[:8].ljust(8, b"\x00")
        cdsp_recs.extend(struct.pack("<8siiI", key_bytes, sp_r, sp_s, sp_nidx))
    cdsp_payload = struct.pack("<II", len(sp_items), 1) + bytes(cdsp_recs)

    sections = [
        ("META", KTRF_SECTION_REQUIRED, 1, meta_payload),
        ("STRS", KTRF_SECTION_REQUIRED, len(sorted_strs), bytes(strs_payload)),
        ("NSPC", KTRF_SECTION_REQUIRED, len(nspc_recs), nspc_payload),
        ("FEAT", KTRF_SECTION_REQUIRED, len(feat_recs), feat_payload),
        ("ENTR", KTRF_SECTION_REQUIRED, 1, entr_payload),
        ("VARS", KTRF_SECTION_REQUIRED, len(sorted_var_ids), vars_payload),
        ("RSRC", KTRF_SECTION_REQUIRED, len(rsrc_specs), rsrc_payload),
        ("HOOK", KTRF_SECTION_REQUIRED, len(hooks), hook_payload),
        ("ENDG", KTRF_SECTION_REQUIRED, len(endings), endg_payload),
        ("EXPR", KTRF_SECTION_REQUIRED, len(sorted_expr_ids), expr_payload),
        ("EFFT", KTRF_SECTION_REQUIRED, len(sorted_eff_ids), efft_payload),
        ("CHOI", KTRF_SECTION_REQUIRED, len(choice_specs), choi_payload),
        ("NODE", KTRF_SECTION_REQUIRED, len(sorted_node_ids), node_payload),
        ("TRAN", KTRF_SECTION_REQUIRED, len(tran_specs), tran_payload),
    ]
    if cdbk_rules:
        sections.append(("CDBK", 0, len(cdbk_rules), cdbk_payload))
    if sp_items:
        sections.append(("CDSP", 0, len(sp_items), cdsp_payload))
    blob_out = build_ktrf_container(sections)
    stats = {
        "bytes": len(blob_out),
        "sha256": hashlib.sha256(blob_out).hexdigest().upper(),
        "sections": len(sections),
        "strings": len(sorted_strs),
        "vars": len(sorted_var_ids),
        "resources": len(rsrc_specs),
        "hooks": len(hooks),
        "endings": len(endings),
        "expressions": len(sorted_expr_ids),
        "effects": len(sorted_eff_ids),
        "choices": len(choice_specs),
        "nodes": len(sorted_node_ids),
        "transitions": len(tran_specs),
        "back_rules": len(cdbk_rules),
        "sp_checkpoints": len(sp_items),
    }
    return blob_out, stats


def main() -> int:
    parser = argparse.ArgumentParser(description="Compile Cross Days route IR JSON to deterministic KTRF.")
    parser.add_argument("--ir", required=True, type=Path, help="Input normalized metadata-only IR JSON")
    parser.add_argument("--out", required=True, type=Path, help="Output .ktnroute file")
    parser.add_argument("--verify-determinism", action="store_true", help="Compile twice and assert identical SHA-256")
    args = parser.parse_args()

    ir = json.loads(args.ir.read_text(encoding="utf-8"))
    blob1, stats1 = compile_ir_to_ktrf(ir)
    if args.verify_determinism:
        blob2, stats2 = compile_ir_to_ktrf(ir)
        if blob1 != blob2 or stats1["sha256"] != stats2["sha256"]:
            raise RuntimeError("Non-deterministic KTRF output detected!")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob1)
    print(json.dumps(stats1, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
