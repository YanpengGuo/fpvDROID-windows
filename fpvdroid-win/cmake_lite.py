"""A tiny reader for the subset of CMake the vendored trees use.

devourer's CMakeLists decides which chip sources are compiled with plain
`if(OPTION)` blocks around `target_sources()`. Rather than build a CMake, this
walks the file with the options this port pins and returns exactly the source
list, compile definitions and include directories the real build would use.
"""
import re

TRUTHY = {"1", "ON", "TRUE", "YES", "Y"}


def _strip_comment(line):
    out, depth = [], 0
    for ch in line:
        if ch == '"':
            depth ^= 1
        if ch == "#" and not depth:
            break
        out.append(ch)
    return "".join(out)


def _eval(expr, var):
    """Evaluate a CMake if() condition. Unknown identifiers are false."""
    e = expr.strip()
    if not e:
        return False
    # X STREQUAL "Y"
    m = re.fullmatch(r'(\w+)\s+STREQUAL\s+"?([^"]*)"?', e)
    if m:
        return str(var.get(m.group(1), "")) == m.group(2)
    m = re.fullmatch(r'NOT\s+(.+)', e)
    if m and not re.search(r"\s+AND\s+|\s+OR\s+", m.group(1)):
        return not _eval(m.group(1), var)
    # split on OR (lowest precedence), then AND
    parts = re.split(r"\s+OR\s+", e)
    if len(parts) > 1:
        return any(_eval(p, var) for p in parts)
    parts = re.split(r"\s+AND\s+", e)
    if len(parts) > 1:
        return all(_eval(p, var) for p in parts)
    if e.startswith("(") and e.endswith(")"):
        return _eval(e[1:-1], var)
    if e in var:
        v = var[e]
        return str(v).upper() in TRUTHY if not isinstance(v, str) else v.upper() in TRUTHY
    return False


def _statements(text):
    """Yield (line_no, statement) with parenthesised commands joined up."""
    buf, depth, start = "", 0, 1
    for i, raw in enumerate(text.splitlines(), 1):
        line = _strip_comment(raw)
        if not buf:
            start = i
        buf += (" " if buf else "") + line
        depth = buf.count("(") - buf.count(")")
        if depth <= 0 and buf.strip():
            yield start, buf.strip()
            buf = ""


def read(path, options):
    """Return dict(sources=[...], defines=[...], includes=[...]).

    options maps CMake option names to "ON"/"OFF"/strings; WIN32/UNIX/... and
    the variables the vendored files test are pre-seeded by the caller.
    """
    text = open(path, encoding="utf-8", errors="replace").read()
    var = dict(options)
    sources, defines, includes = [], [], []

    def collect(cmd_head, args):
        toks = args.split()
        toks = [t for t in toks if not t.startswith("PRIVATE") and not t.startswith("PUBLIC")
                and not t.startswith("INTERFACE")]
        for t in toks:
            t = t.strip('"')
            if not t or "$" in t:
                continue
            if cmd_head == "target_sources" and re.search(r"\.(c|cc|cpp|cxx)$", t):
                sources.append(t)
            elif cmd_head == "target_compile_definitions":
                defines.append(t)
            elif cmd_head == "target_include_directories":
                includes.append(t)

    stack = []  # (currently_active, any_branch_taken, parent_active)
    for _no, stmt in _statements(text):
        head = re.match(r"(\w+)\s*\((.*)\)\s*$", stmt, re.S)
        if not head:
            continue
        cmd, args = head.group(1).lower(), head.group(2)
        active = all(s[0] for s in stack)
        if cmd == "if":
            taken = active and _eval(args, var)
            stack.append([taken, taken or not active])
        elif cmd == "elseif" and stack:
            top = stack[-1]
            parent = all(s[0] for s in stack[:-1])
            if top[1] or not parent:
                top[0] = False
            else:
                top[0] = _eval(args, var)
                top[1] = top[0]
        elif cmd == "else" and stack:
            top = stack[-1]
            parent = all(s[0] for s in stack[:-1])
            top[0] = parent and not top[1]
            top[1] = True
        elif cmd == "endif" and stack:
            stack.pop()
        elif cmd == "option":
            m = re.match(r"(\w+)", args)
            if m and m.group(1) not in var:
                var[m.group(1)] = "ON" if "ON" in args.upper().split()[-1:] else "OFF"
        elif active and cmd in ("target_sources", "target_compile_definitions",
                                "target_include_directories"):
            sub = re.match(r"\w+\s+(.*)", args, re.S)
            if sub:
                collect(cmd, sub.group(1))
        elif active and cmd in ("add_library", "add_executable"):
            if re.match(r"devourer\b", args):
                sub = re.match(r"\w+\s+(.*)", args, re.S)
                if sub:
                    collect("target_sources", sub.group(1))
    return {"sources": list(dict.fromkeys(sources)),
            "defines": list(dict.fromkeys(defines)),
            "includes": list(dict.fromkeys(includes))}
