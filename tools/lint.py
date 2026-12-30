"""Repository linter for YAGP.

Checks:
  1. clang-format compliance on all first-party C/C++ sources & headers.
  2. i18n.h macro parity and printf-specifier consistency between EN and ZH_CN.
  3. Python syntax (py_compile) and optional ruff linting on tools/ and tests/.
  4. Optional clang-tidy static analysis when --clang-tidy <build_dir> is passed.

Usage:
  python tools/lint.py --check
  python tools/lint.py --fix
  python tools/lint.py --check --clang-tidy build-tidy
"""

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

EXCLUDED_DIRS = {".git", ".dsh", "build", "build-tidy", "out", "out-en", "third_party"}
EXCLUDED_FILES = {"stb_image.c"}


def iter_first_party_c_files():
    """Yields all first-party .c, .cpp, and .h files in sorted order."""
    files = []
    for path in ROOT.rglob("*"):
        if not path.is_file():
            continue
        rel = path.relative_to(ROOT)
        if any(part in EXCLUDED_DIRS for part in rel.parts):
            continue
        if path.name in EXCLUDED_FILES:
            continue
        if path.suffix in {".c", ".cpp", ".h"}:
            files.append(path)
    return sorted(files)


def iter_python_files():
    files = []
    for folder in ("tests", "tools"):
        base = ROOT / folder
        if not base.exists():
            continue
        for path in base.rglob("*.py"):
            files.append(path)
    return sorted(files)


def check_clang_format(fix: bool) -> bool:
    exe = shutil.which("clang-format")
    if not exe:
        print("FAIL clang-format not found on PATH", file=sys.stderr)
        return False
    files = [str(p) for p in iter_first_party_c_files()]
    if not files:
        return True
    if fix:
        changed = 0
        for f in files:
            p = Path(f)
            orig = p.read_bytes()
            proc = subprocess.run([exe, f], capture_output=True, check=True)
            if proc.stdout != orig:
                p.write_bytes(proc.stdout)
                changed += 1
        print(f"ok   clang-format checked {len(files)} file(s), updated {changed}")
        return True
    proc = subprocess.run([exe, "--dry-run", "--Werror", *files], capture_output=True, text=True)
    if proc.returncode != 0:
        print("FAIL clang-format violations found (run `python tools/lint.py --fix`):", file=sys.stderr)
        if proc.stderr:
            print(proc.stderr, file=sys.stderr)
        return False
    print(f"ok   clang-format ({len(files)} file(s))")
    return True


def _extract_format_specs(value: str):
    """Returns printf conversion specifiers (ignoring %% escapes) in order."""
    specs = []
    i = 0
    while i < len(value):
        if value[i] == "%":
            if i + 1 < len(value) and value[i + 1] == "%":
                i += 2
                continue
            m = re.match(r"%[-+0 #]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[diuoxXfFeEgGaAcsp]", value[i:])
            if m:
                specs.append(m.group(0))
                i += len(m.group(0))
                continue
        i += 1
    return specs


def check_i18n_parity() -> bool:
    """Verifies EN and ZH_CN blocks in i18n.h define identical macros and format args."""
    text = (ROOT / "i18n.h").read_text(encoding="utf-8")
    m_en = re.search(r"#if\s+defined\(YAGP_LANG_EN\)(.*?)#else", text, re.S)
    m_zh = re.search(r"#else(.*?)#endif", text, re.S)
    if not m_en or not m_zh:
        print("FAIL i18n.h: could not locate YAGP_LANG_EN / #else blocks", file=sys.stderr)
        return False

    def parse_macros(block: str):
        macros = {}
        lines = block.splitlines()
        idx = 0
        while idx < len(lines):
            line = lines[idx]
            m = re.match(r"^\s*#define\s+(TXT_[A-Z0-9_]+)\s+(.*)$", line)
            if m:
                name, val = m.group(1), m.group(2)
                while val.rstrip().endswith("\\") and idx + 1 < len(lines):
                    idx += 1
                    val = val.rstrip()[:-1] + " " + lines[idx].strip()
                macros[name] = val
            idx += 1
        return macros

    en_macros = parse_macros(m_en.group(1))
    zh_macros = parse_macros(m_zh.group(1))
    errors = []
    for name in sorted(set(en_macros) - set(zh_macros)):
        errors.append(f"macro {name} defined in EN but missing in ZH_CN")
    for name in sorted(set(zh_macros) - set(en_macros)):
        errors.append(f"macro {name} defined in ZH_CN but missing in EN")
    for name in sorted(set(en_macros) & set(zh_macros)):
        # Skip multi-line compose template (comments contain %d documentation).
        if name == "TXT_U8_COMPOSE_TEMPLATE":
            continue
        en_s = _extract_format_specs(en_macros[name])
        zh_s = _extract_format_specs(zh_macros[name])
        if en_s != zh_s:
            errors.append(f"format specifier mismatch in {name}: EN={en_s} vs ZH_CN={zh_s}")
    if errors:
        for e in errors:
            print(f"FAIL i18n.h: {e}", file=sys.stderr)
        return False
    print(f"ok   i18n.h parity ({len(en_macros)} macros)")
    return True


def check_python() -> bool:
    py_files = iter_python_files()
    ok = True
    for p in py_files:
        try:
            compile(p.read_text(encoding="utf-8"), str(p), "exec")
        except SyntaxError as exc:
            print(f"FAIL python syntax: {exc}", file=sys.stderr)
            ok = False
    if ok:
        print(f"ok   python syntax ({len(py_files)} file(s))")

    ruff = shutil.which("ruff")
    if ruff and py_files:
        proc = subprocess.run([ruff, "check", *[str(p) for p in py_files]], capture_output=True, text=True)
        if proc.returncode != 0:
            print("FAIL ruff violations:", file=sys.stderr)
            print(proc.stdout or proc.stderr, file=sys.stderr)
            ok = False
        else:
            print("ok   ruff")
    return ok


def check_clang_tidy(build_dir: str) -> bool:
    exe = shutil.which("clang-tidy")
    if not exe:
        print("FAIL clang-tidy not found on PATH", file=sys.stderr)
        return False
    compdb = Path(build_dir) / "compile_commands.json"
    if not compdb.exists():
        print(f"FAIL {compdb} not found (configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)", file=sys.stderr)
        return False
    sources = [p for p in iter_first_party_c_files() if p.suffix in {".c", ".cpp"}]
    ok = True
    for src in sources:
        proc = subprocess.run([exe, "-p", str(build_dir), str(src)], capture_output=True, text=True)
        if proc.returncode != 0:
            print(f"FAIL clang-tidy: {src.relative_to(ROOT)}", file=sys.stderr)
            if proc.stdout:
                print(proc.stdout, file=sys.stderr)
            if proc.stderr:
                print(proc.stderr, file=sys.stderr)
            ok = False
    if ok:
        print(f"ok   clang-tidy ({len(sources)} translation unit(s))")
    return ok


def main():
    parser = argparse.ArgumentParser(description="Run YAGP linters")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="Check without modifying files (default)")
    mode.add_argument("--fix", action="store_true", help="Auto-format C/C++ files in place")
    parser.add_argument("--clang-tidy", metavar="BUILD_DIR", help="Also run clang-tidy using compile_commands.json")
    args = parser.parse_args()

    ok = True
    ok = check_clang_format(fix=args.fix) and ok
    ok = check_i18n_parity() and ok
    ok = check_python() and ok
    if args.clang_tidy:
        ok = check_clang_tidy(args.clang_tidy) and ok
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
