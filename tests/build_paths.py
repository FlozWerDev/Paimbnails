"""Locate the configured build and the bindings it actually uses."""

import os
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def build_directory(explicit=None):
    if explicit:
        candidate = Path(explicit)
        return candidate if candidate.is_absolute() else ROOT / candidate
    configured = os.environ.get("PAIMBNAILS_BUILD_DIR")
    if configured:
        return build_directory(configured)
    candidates = []
    for name in ("build-clang", "build-win", "build"):
        candidate = ROOT / name
        cache = candidate / "CMakeCache.txt"
        if cache.is_file():
            candidates.append((cache.stat().st_mtime, candidate))
    if candidates:
        # Prefer the most recently configured build (stale build dirs can hold
        # a different bindings revision than the one pinned in CMakeLists).
        candidates.sort(key=lambda item: item[0], reverse=True)
        return candidates[0][1]
    raise FileNotFoundError("Configure a build or pass --build-dir before auditing generated bindings")


def cache_values(directory=None):
    directory = build_directory(directory)
    text = (directory / "CMakeCache.txt").read_text(encoding="utf-8-sig")
    return {
        key: value.rstrip("\r")
        for key, value in re.findall(r"^([^#/:][^:=\r\n]*):[^=\r\n]*=(.*)$", text, re.MULTILINE)
    }


def target_platform(directory=None):
    """Return the normalized target platform for the configured build."""
    values = cache_values(directory)
    target = values.get("GEODE_TARGET_PLATFORM", "").strip().lower()
    abi = values.get("ANDROID_ABI", "").strip().lower()
    if "android64" in target or abi == "arm64-v8a":
        return "android64"
    if "android32" in target or abi == "armeabi-v7a":
        return "android32"
    if "android" in target or abi:
        return "android64"
    if "mac" in target:
        return "macos"
    if "ios" in target:
        return "ios"
    return "win"


_PLATFORM_MACROS = {
    "win": {
        "GEODE_IS_WINDOWS": True,
        "GEODE_IS_DESKTOP": True,
        "GEODE_IS_ANDROID": False,
        "GEODE_IS_ANDROID32": False,
        "GEODE_IS_ANDROID64": False,
        "GEODE_IS_MOBILE": False,
        "GEODE_IS_MACOS": False,
        "GEODE_IS_ARM_MAC": False,
        "GEODE_IS_INTEL_MAC": False,
        "GEODE_IS_IOS": False,
        "_WIN32": True,
        "__ANDROID__": False,
        "__APPLE__": False,
    },
    "android64": {
        "GEODE_IS_WINDOWS": False,
        "GEODE_IS_DESKTOP": False,
        "GEODE_IS_ANDROID": True,
        "GEODE_IS_ANDROID32": False,
        "GEODE_IS_ANDROID64": True,
        "GEODE_IS_MOBILE": True,
        "GEODE_IS_MACOS": False,
        "GEODE_IS_ARM_MAC": False,
        "GEODE_IS_INTEL_MAC": False,
        "GEODE_IS_IOS": False,
        "_WIN32": False,
        "__ANDROID__": True,
        "__APPLE__": False,
    },
    "android32": {
        "GEODE_IS_WINDOWS": False,
        "GEODE_IS_DESKTOP": False,
        "GEODE_IS_ANDROID": True,
        "GEODE_IS_ANDROID32": True,
        "GEODE_IS_ANDROID64": False,
        "GEODE_IS_MOBILE": True,
        "GEODE_IS_MACOS": False,
        "GEODE_IS_ARM_MAC": False,
        "GEODE_IS_INTEL_MAC": False,
        "GEODE_IS_IOS": False,
        "_WIN32": False,
        "__ANDROID__": True,
        "__APPLE__": False,
    },
    "macos": {
        "GEODE_IS_WINDOWS": False,
        "GEODE_IS_DESKTOP": True,
        "GEODE_IS_ANDROID": False,
        "GEODE_IS_ANDROID32": False,
        "GEODE_IS_ANDROID64": False,
        "GEODE_IS_MOBILE": False,
        "GEODE_IS_MACOS": True,
        "GEODE_IS_IOS": False,
        "_WIN32": False,
        "__ANDROID__": False,
        "__APPLE__": True,
    },
    "ios": {
        "GEODE_IS_WINDOWS": False,
        "GEODE_IS_DESKTOP": False,
        "GEODE_IS_ANDROID": False,
        "GEODE_IS_ANDROID32": False,
        "GEODE_IS_ANDROID64": False,
        "GEODE_IS_MOBILE": True,
        "GEODE_IS_MACOS": False,
        "GEODE_IS_ARM_MAC": False,
        "GEODE_IS_INTEL_MAC": False,
        "GEODE_IS_IOS": True,
        "_WIN32": False,
        "__ANDROID__": False,
        "__APPLE__": True,
    },
}

_EXPR_TOKEN_RE = re.compile(r"\s*(?:(&&|\|\||!|\(|\))|([A-Za-z_]\w*)|(\d+)|(\S))")


def _eval_platform_expr(expr, macros):
    """Evaluate a C preprocessor boolean expression for known platform macros.

    Returns True/False when every referenced symbol is known, or None when an
    unknown macro is referenced so callers can keep branches conservatively.
    """
    cleaned = re.sub(r"//.*|/\*.*?\*/", "", expr).strip()
    if not cleaned:
        return None

    tokens = []
    pos = 0
    while pos < len(cleaned):
        match = _EXPR_TOKEN_RE.match(cleaned, pos)
        if not match:
            break
        pos = match.end()
        op, ident, num, other = match.groups()
        if other is not None:
            return None
        if op is not None:
            tokens.append((op, op))
        elif ident is not None:
            tokens.append(("ID", ident))
        elif num is not None:
            tokens.append(("NUM", num))

    if not tokens:
        return None

    state = {"idx": 0}

    def peek():
        return tokens[state["idx"]] if state["idx"] < len(tokens) else None

    def consume():
        tok = tokens[state["idx"]]
        state["idx"] += 1
        return tok

    def parse_or():
        val = parse_and()
        while (tok := peek()) is not None and tok[0] == "||":
            consume()
            rhs = parse_and()
            if val is True or rhs is True:
                val = True
            elif val is False and rhs is False:
                val = False
            else:
                val = None
        return val

    def parse_and():
        val = parse_unary()
        while (tok := peek()) is not None and tok[0] == "&&":
            consume()
            rhs = parse_unary()
            if val is False or rhs is False:
                val = False
            elif val is True and rhs is True:
                val = True
            else:
                val = None
        return val

    def parse_unary():
        tok = peek()
        if tok is not None and tok[0] == "!":
            consume()
            inner = parse_unary()
            return None if inner is None else (not inner)
        return parse_primary()

    def parse_primary():
        tok = peek()
        if tok is None:
            return None
        kind, text = tok
        if kind == "(":
            consume()
            val = parse_or()
            closing = peek()
            if closing is None or closing[0] != ")":
                return None
            consume()
            return val
        if kind == "NUM":
            consume()
            try:
                return int(text, 0) != 0
            except ValueError:
                return None
        if kind == "ID":
            consume()
            if text == "defined":
                nxt = peek()
                if nxt is not None and nxt[0] == "(":
                    consume()
                    arg = peek()
                    if arg is None or arg[0] != "ID":
                        return None
                    macro = consume()[1]
                    close = peek()
                    if close is None or close[0] != ")":
                        return None
                    consume()
                    return macros.get(macro)
                if nxt is not None and nxt[0] == "ID":
                    macro = consume()[1]
                    return macros.get(macro)
                return None
            if text == "true":
                return True
            if text == "false":
                return False
            return macros.get(text)
        return None

    result = parse_or()
    if state["idx"] != len(tokens):
        return None
    return result


def strip_inactive_platform_blocks(source, platform):
    """Blank out lines inside preprocessor blocks inactive on `platform`.

    Preserves line count and keeps blocks with unknown/non-platform macros
    active so hooks guarded by custom macros are never dropped.
    """
    macros = _PLATFORM_MACROS.get(platform)
    if macros is None:
        return source

    lines = source.splitlines()
    out = []
    stack = []
    directive_re = re.compile(r"^\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)$")

    for line in lines:
        parent_active = all(frame["active"] for frame in stack)
        match = directive_re.match(line)
        if not match:
            out.append(line if parent_active else "")
            continue

        directive, rest = match.group(1), match.group(2).strip()
        if directive in ("ifdef", "ifndef", "if"):
            if directive == "ifdef":
                macro = rest.split()[0] if rest else ""
                cond = macros.get(macro) if re.fullmatch(r"[A-Za-z_]\w*", macro) else None
            elif directive == "ifndef":
                macro = rest.split()[0] if rest else ""
                val = macros.get(macro) if re.fullmatch(r"[A-Za-z_]\w*", macro) else None
                cond = None if val is None else (not val)
            else:
                cond = _eval_platform_expr(rest, macros)

            if cond is None:
                frame = {"parent_active": parent_active, "known": False, "taken": False, "active": parent_active}
            else:
                frame = {"parent_active": parent_active, "known": True, "taken": cond, "active": parent_active and cond}
            stack.append(frame)
            out.append(line if parent_active else "")
        elif directive == "elif":
            if not stack:
                out.append(line)
                continue
            frame = stack[-1]
            if not frame["known"]:
                frame["active"] = frame["parent_active"]
            elif frame["taken"]:
                frame["active"] = False
            else:
                cond = _eval_platform_expr(rest, macros)
                if cond is None:
                    frame["known"] = False
                    frame["active"] = frame["parent_active"]
                else:
                    frame["taken"] = cond
                    frame["active"] = frame["parent_active"] and cond
            out.append(line if frame["parent_active"] else "")
        elif directive == "else":
            if not stack:
                out.append(line)
                continue
            frame = stack[-1]
            if not frame["known"]:
                frame["active"] = frame["parent_active"]
            else:
                frame["active"] = frame["parent_active"] and (not frame["taken"])
                frame["taken"] = True
            out.append(line if frame["parent_active"] else "")
        elif directive == "endif":
            if stack:
                frame = stack.pop()
                out.append(line if frame["parent_active"] else "")
            else:
                out.append(line)

    result = "\n".join(out)
    if source.endswith("\n"):
        result += "\n"
    return result


def bindings_directory(directory=None):
    directory = build_directory(directory)
    values = cache_values(directory)
    version = values.get("GEODE_GD_VERSION", "").strip()
    roots = [values.get("GEODE_BINDINGS_REPO_PATH"),
             directory / "_deps/bindings-src", ROOT / "build/_deps/bindings-src"]
    for root in roots:
        if not root:
            continue
        path = Path(root) / "bindings" / version
        if (path / "Entry.bro").is_file():
            return path
    raise FileNotFoundError(f"Missing bindings for GD {version} in build {directory}")
