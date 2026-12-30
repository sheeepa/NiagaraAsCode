import json
import os
import re
import traceback
import unreal


def sanitize_name(asset_path):
    base = asset_path.split("/")[-1].split(".")[0]
    cleaned = re.sub(r"[^A-Za-z0-9_]", "_", base)
    return cleaned[:42] if cleaned else "Asset"


def collect_assets():
    ar = unreal.AssetRegistryHelpers.get_asset_registry()
    ar.search_all_assets(True)

    def gather(class_path, limit=None):
        flt = unreal.ARFilter(
            class_paths=[unreal.TopLevelAssetPath("/Script/Niagara", class_path)],
            recursive_paths=True,
        )
        found = ar.get_assets(flt)
        paths = []
        for ad in found:
            pkg = str(ad.package_name)
            if pkg.startswith("/Game/_StressTest") or pkg.startswith("/Game/Tests"):
                continue
            if not pkg.startswith("/"):
                continue
            obj_path = f"{pkg}.{ad.asset_name}"
            paths.append(obj_path)
        paths.sort()
        if limit is not None and len(paths) > limit:
            step = max(1, len(paths) // limit)
            paths = paths[::step][:limit]
        return paths

    return gather("NiagaraSystem"), gather("NiagaraEmitter"), gather("NiagaraScript", limit=40)


def test_asset(kind, asset_path, idx, sandbox_folder):
    rec = {
        "idx": idx,
        "kind": kind,
        "asset": asset_path,
        "read_ok": False,
        "read_lines": 0,
        "opaque_count": 0,
        "copy_roundtrip_ok": None,
        "copy_idempotent": None,
        "copy_second_pass_idempotent": None,
        "copy_warnings": [],
        "copy_error": "",
        "cold_rebuild_ok": None,
        "cold_compile_ok": None,
        "cold_error": "",
        "cold_compile_errors": [],
        "read_error": "",
    }

    # 1. Read stock asset
    try:
        r = unreal.NiagaraDslToolset.read(asset_path, "")
        dsl = r.dsl or ""
        rec["read_ok"] = bool(dsl)
        rec["read_lines"] = dsl.count("\n") + 1 if dsl else 0
        rec["opaque_count"] = dsl.count("(opaque ")
    except Exception as e:
        rec["read_error"] = str(e)
        return rec

    if not rec["read_ok"]:
        rec["read_error"] = "Empty DSL returned"
        return rec

    short = sanitize_name(asset_path)

    # 2. In-place Copy Round-Trip (Duplicate -> Read -> Write(same DSL))
    dup_name = f"Dup_{idx:03d}_{short}"
    dup_pkg = f"{sandbox_folder}/{dup_name}"
    dup_obj = f"{dup_pkg}.{dup_name}"
    try:
        if unreal.EditorAssetLibrary.does_asset_exist(dup_pkg):
            unreal.EditorAssetLibrary.delete_asset(dup_pkg)
        src_pkg = asset_path.split(".")[0]
        dup_asset = unreal.EditorAssetLibrary.duplicate_asset(src_pkg, dup_pkg)
        if dup_asset is None:
            rec["copy_roundtrip_ok"] = False
            rec["copy_error"] = "duplicate_asset returned None"
        else:
            # Drain any compilation started by PostDuplicate before mutating
            if kind in ("System", "Emitter"):
                try:
                    unreal.NiagaraDslToolset.compile(dup_obj, False, False)
                except Exception:
                    pass
            r_dup = unreal.NiagaraDslToolset.read(dup_obj, "")
            w_dup = unreal.NiagaraDslToolset.write(dup_obj, r_dup.dsl, "")
            rec["copy_roundtrip_ok"] = bool(w_dup.revision)
            rec["copy_idempotent"] = bool(w_dup.dsl_omitted)
            rec["copy_warnings"] = [str(w) for w in w_dup.warnings]
            if not w_dup.dsl_omitted and w_dup.dsl:
                w_dup2 = unreal.NiagaraDslToolset.write(dup_obj, w_dup.dsl, "")
                rec["copy_second_pass_idempotent"] = bool(w_dup2.dsl_omitted)
    except Exception as e:
        rec["copy_roundtrip_ok"] = False
        rec["copy_error"] = str(e)

    # 3. Cold Rebuild From Scratch (System & Emitter; skip if contains opaque forms)
    if kind in ("System", "Emitter"):
        if rec["opaque_count"] > 0:
            rec["cold_rebuild_ok"] = "SKIP_OPAQUE"
        else:
            reb_name = f"Reb_{idx:03d}_{short}"
            reb_pkg = f"{sandbox_folder}/{reb_name}"
            try:
                if unreal.EditorAssetLibrary.does_asset_exist(reb_pkg):
                    unreal.EditorAssetLibrary.delete_asset(reb_pkg)
                if kind == "System":
                    reb_obj = unreal.NiagaraDslToolset.create_system(reb_name, sandbox_folder)
                else:
                    reb_obj = unreal.NiagaraDslToolset.create_emitter(reb_name, sandbox_folder, "")

                if not reb_obj:
                    rec["cold_rebuild_ok"] = False
                    rec["cold_error"] = "Create returned empty path"
                else:
                    write_dsl = dsl
                    if kind == "Emitter":
                        old_sym = asset_path.split(".")[-1]
                        write_dsl = write_dsl.replace(f"(emitter `{old_sym}`", f"(emitter `{reb_name}`", 1)
                    w_reb = unreal.NiagaraDslToolset.write(reb_obj, write_dsl, "")
                    rec["cold_rebuild_ok"] = bool(w_reb.revision)
                    comp = unreal.NiagaraDslToolset.compile(reb_obj, False, False)
                    rec["cold_compile_ok"] = bool(comp.success)
                    rec["cold_compile_errors"] = [str(x) for x in comp.errors]
            except Exception as e:
                rec["cold_rebuild_ok"] = False
                rec["cold_error"] = str(e)

    return rec


def main():
    out_dir = os.path.join(unreal.Paths.project_saved_dir(), "StressTest")
    os.makedirs(out_dir, exist_ok=True)
    live_path = os.path.join(out_dir, "corpus_live.jsonl")
    if os.path.exists(live_path):
        os.remove(live_path)

    sandbox = "/Game/_StressTest"
    if unreal.EditorAssetLibrary.does_directory_exist(sandbox):
        unreal.EditorAssetLibrary.delete_directory(sandbox)

    unreal.NiagaraDslToolset.set_disk_sync_options(False, False, "")

    systems, emitters, scripts = collect_assets()
    unreal.log(f"[StressTest] Discovered corpus: {len(systems)} Systems, {len(emitters)} Emitters, {len(scripts)} sampled Scripts")

    results = []
    idx = 0
    for kind, lst in [("System", systems), ("Emitter", emitters), ("Script", scripts)]:
        for path in lst:
            idx += 1
            unreal.log(f"[StressTest] ({idx}) {kind}: {path}")
            rec = test_asset(kind, path, idx, sandbox)
            results.append(rec)
            with open(live_path, "a", encoding="utf-8") as lf:
                lf.write(json.dumps(rec, ensure_ascii=False) + "\n")

    unreal.NiagaraDslToolset.set_disk_sync_options(True, False, "")

    report_path = os.path.join(out_dir, "corpus_report.json")
    with open(report_path, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=2, ensure_ascii=False)

    lines = []
    total = len(results)
    read_pass = sum(1 for r in results if r["read_ok"])
    copy_pass = sum(1 for r in results if r["copy_roundtrip_ok"] is True)
    copy_idem = sum(1 for r in results if r["copy_idempotent"] is True)
    opaque_assets = [r for r in results if r["opaque_count"] > 0]
    cold_attempted = [r for r in results if r["cold_rebuild_ok"] in (True, False)]
    cold_pass = [r for r in cold_attempted if r["cold_rebuild_ok"] is True and r["cold_compile_ok"] is True]

    lines.append("=== NIAGARA DSL WILD CORPUS STRESS TEST SUMMARY ===")
    lines.append(f"Total Assets Tested : {total} (Systems={len(systems)}, Emitters={len(emitters)}, Scripts={len(scripts)})")
    lines.append(f"Read PASS           : {read_pass}/{total}")
    lines.append(f"Copy RoundTrip PASS : {copy_pass}/{total} (Byte-Idempotent 1st pass: {copy_idem}/{total})")
    lines.append(f"Assets w/ (opaque)  : {len(opaque_assets)}")
    lines.append(f"Cold Rebuild PASS   : {len(cold_pass)}/{len(cold_attempted)}")
    lines.append("")

    for title, subset, fmt in [
        ("READ FAILURES", [r for r in results if not r["read_ok"]], lambda r: f"[{r['kind']}] {r['asset']} -> {r['read_error']}"),
        ("COPY ROUND-TRIP FAILURES", [r for r in results if r["copy_roundtrip_ok"] is False], lambda r: f"[{r['kind']}] {r['asset']} -> {r['copy_error']}"),
        ("NON-IDEMPOTENT ON 1ST PASS", [r for r in results if r["copy_roundtrip_ok"] is True and not r["copy_idempotent"]], lambda r: f"[{r['kind']}] {r['asset']} (2nd={r['copy_second_pass_idempotent']}, warn={r['copy_warnings'][:2]})"),
        ("COLD REBUILD / COMPILE FAILURES", [r for r in cold_attempted if not (r["cold_rebuild_ok"] is True and r["cold_compile_ok"] is True)], lambda r: f"[{r['kind']}] {r['asset']} -> rebuild={r['cold_rebuild_ok']} compile={r['cold_compile_ok']} err={r['cold_error'] or '; '.join(r['cold_compile_errors'][:2])}"),
    ]:
        if subset:
            lines.append(f"--- {title} ({len(subset)}) ---")
            for r in subset:
                lines.append("  " + fmt(r))
            lines.append("")

    summary_text = "\n".join(lines)
    with open(os.path.join(out_dir, "corpus_summary.txt"), "w", encoding="utf-8") as f:
        f.write(summary_text)

    unreal.log("\n" + summary_text)

    # Defer sandbox deletion to the very end (never save transient stress assets)
    if unreal.EditorAssetLibrary.does_directory_exist(sandbox):
        unreal.EditorAssetLibrary.delete_directory(sandbox)


try:
    main()
except Exception:
    unreal.log_error("[StressTest] FATAL:\n" + traceback.format_exc())
finally:
    unreal.SystemLibrary.quit_editor()
