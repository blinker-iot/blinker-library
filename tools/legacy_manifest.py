"""Extract a fixed Blinker V2 field list from one legacy Arduino sketch.

This is a conservative source scanner, not a C++ preprocessor. It never runs
the sketch, expands includes or prints source lines. Look at both branches of
control flow and use --field for expressions whose types cannot be inferred.
"""

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import re
import tempfile


WIDGETS = {"BlinkerNumber": "Real", "BlinkerText": "Text",
           "BlinkerButton": "Button", "BlinkerSlider": "Slider"}
KINDS = ("Bool", "Int", "UInt", "Real", "Text", "Button", "Slider", "Input")
TYPES = {
    "bool": "Bool", "boolean": "Bool", "float": "Real", "double": "Real",
    "String": "Text", "int": "Int", "short": "Int", "long": "Int",
    "byte": "UInt", "word": "UInt", "size_t": "UInt",
    **{f"int{bits}_t": "Int" for bits in (8, 16, 32)},
    **{f"uint{bits}_t": "UInt" for bits in (8, 16, 32)},
}
CALLS = {"millis": "UInt", "micros": "UInt", "random": "Int", "analogRead": "Int"}
# Quoted code, including C++ raw strings, must not produce phantom fields.
TOKEN = re.compile(
    r'//[^\n]*|/\*[\s\S]*?(?:\*/|\Z)|'
    r'(?:u8|u|U|L)?R"(?P<delim>[^\s()\\]{0,16})\([\s\S]*?\)(?P=delim)"|'
    r'''(?:u8|u|U|L)?(?:"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')|'''
    r'[A-Za-z_]\w*|0[xX][\da-fA-F]+[uUlL]*|0[bB][01]+[uUlL]*|'
    r'(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?[fFuUlL]*|'
    r'==|!=|>=|<=|&&|\|\||[^\s]'
)
IDENT = re.compile(r"[A-Za-z_]\w*")
STRING = re.compile(r'(?:u8)?"((?:\\["\\?]|[^"\\\n])*)"')


class ManifestError(ValueError):
    pass


@dataclass(frozen=True)
class Token:
    text: str
    line: int


def tokenize(source):
    # Join continuations before handling // comments. Retain line numbers for errors.
    source = source.replace("\\\n", "")
    line, pos = 1, 0
    for m in TOKEN.finditer(source):
        line += source.count("\n", pos, m.start())
        pos = m.start()
        raw = m.group()
        if raw.startswith("/*") and not raw.endswith("*/"):
            raise ManifestError(f"line {line}: unterminated comment")
        if raw.startswith(("//", "/*")):
            continue
        if raw in ('"', "'"):
            raise ManifestError(f"line {line}: unterminated literal")
        yield Token(raw, line)


def arguments(tokens, start):
    """Read a parenthesized argument list without splitting nested expressions."""
    close = {"(": ")", "[": "]", "{": "}"}
    stack, args = [close[tokens[start]]], [[]]
    for t in tokens[start + 1:]:
        if t in close:
            stack.append(close[t])
        elif t in (")", "]", "}"):
            if stack.pop() != t:
                raise ManifestError("mismatched brackets in call")
            if not stack:
                return args
        elif t == "," and len(stack) == 1:
            args.append([])
            continue
        args[-1].append(t)
    raise ManifestError("incomplete call")


def resolve(expr, macros):
    """Resolve only unambiguous object-like aliases, never arbitrary macro code."""
    seen = set()
    while expr:
        if len(expr) == 1 and expr[0] in macros and expr[0] not in seen:
            seen.add(expr[0])
            expr = macros[expr[0]]
        elif expr[0] == "(" and expr[-1] == ")" and expr.count("(") == 1:
            expr = expr[1:-1]
        else:
            break
    return expr


def literal_key(expr):
    if not expr or not all(STRING.fullmatch(s) for s in expr):
        return None
    return "".join(re.sub(r'\\(["\\?])', r'\1', STRING.fullmatch(s)[1]) for s in expr)


def validate_key(key):
    if not 1 <= len(key.encode("utf-8")) <= 64 or re.search(r'[\x00-\x1f\x7f]', key):
        raise ManifestError("field key must be 1..64 UTF-8 bytes without control characters")


def infer(expr, scopes):
    if not expr:
        return None
    if len(expr) == 1:
        v = expr[0]
        if v in ("true", "false"):
            return "Bool"
        if STRING.fullmatch(v) or v.startswith('R"'):
            return "Text"
        if re.fullmatch(r'(?:0[xX][\da-fA-F]+|0[bB][01]+|\d+)[uUlL]*', v):
            return "UInt" if "u" in v.lower() else "Int"
        if re.fullmatch(r'(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?[fF]?', v):
            return "Real"
        return next((scope[v] for scope in reversed(scopes) if v in scope), None)
    if len(expr) == 2 and expr[0] in ("+", "-") and expr[1][0].isdigit():
        return infer(expr[1:], scopes)
    if expr[1] == "(" and expr[-1] == ")" and expr.count("(") == 1:
        return TYPES.get(expr[0]) or CALLS.get(expr[0])
    if len(expr) == 4 and expr[0] == "(" and expr[2] == ")":
        return TYPES.get(expr[1])
    return None


def declaration(words, i):
    # Recognize one plain scalar, pointer-to-char or Arduino String declarator.
    t = words[i]
    if i and words[i - 1] in ("unsigned", "signed", "short", "long"):
        return None
    j = i + 1
    if t in ("unsigned", "signed"):
        kind = "UInt" if t == "unsigned" else "Int"
        while words[j] in ("long", "short", "int", "char"):
            j += 1
    elif t == "char":
        kind = "Text" if words[j] == "*" or words[j + 1] == "[" else None
    else:
        kind = TYPES.get(t)
    if kind is None:
        return None
    while words[j] in ("const", "volatile", "&", "*"):
        if words[j] == "*" and t != "char":
            return None
        j += 1
    if IDENT.fullmatch(words[j]) and words[j + 1] != "(":
        return words[j], kind
    return None


def parse_fields(specs):
    fields = {}
    for spec in specs:
        key, _, kind = spec.rpartition("=")
        kind = next((k for k in KINDS if k.lower() == kind.lower()), None)
        if kind is None:
            raise ManifestError("--field requires KEY=TYPE, with TYPE one of " + ", ".join(KINDS))
        validate_key(key)
        if (kind == "Input") != (key == "legacyInput"):
            raise ManifestError("reserve legacyInput=Input for Blinker.attachData")
        if key in fields and fields[key] != kind:
            raise ManifestError("conflicting --field declarations")
        fields[key] = kind
    return fields


def generate(source, specs=(), revision=1):
    if not 1 <= revision <= 0xFFFFFFFF:
        raise ManifestError("--revision must be in 1..4294967295")
    explicit = parse_fields(specs)
    fields = dict(explicit)
    items = list(tokenize(source))
    words = [t.text for t in items] + [""] * 6
    scopes, params, macros = [{}], {}, {}
    i, depth = 0, 0
    while i < len(items):
        token, line = words[i], items[i].line
        if token == "#":
            j = i + 1
            while j < len(items) and items[j].line == line:
                j += 1
            if words[i + 1] == "define":
                macros[words[i + 2]] = words[i + 3:j]
            elif words[i + 1] == "undef":
                macros.pop(words[i + 2], None)
            i = j
            continue
        if token == "{":
            scopes.append(params)
            params = {}
        elif token == "}" and len(scopes) > 1:
            scopes.pop()
        elif token == "(":
            depth += 1
        elif token == ")":
            depth = max(depth - 1, 0)
        elif token == ";":
            params = {}
        decl = declaration(words, i)
        if decl:
            name, kind = decl
            (params if depth else scopes[-1])[name] = kind

        key = kind = None
        if token in WIDGETS and IDENT.fullmatch(words[i + 1]) and words[i + 2] in ("(", "{"):
            args = arguments(words, i + 2)
            key, kind = literal_key(resolve(args[0], macros)), WIDGETS[token]
            if key is None and kind in explicit.values():
                i += 1
                continue
        elif token == "BUILTIN_SWITCH" and words[i + 1] == ".":
            key, kind = "switch", "Button"
        elif words[i:i + 4] == ["Blinker", ".", "attachData", "("]:
            key, kind = "legacyInput", "Input"
        elif words[i:i + 4] == ["Blinker", ".", "print", "("]:
            args = arguments(words, i + 3)
            if len(args) != 2 or not all(args):
                raise ManifestError(f"line {line}: only Blinker.print(key, value) is supported")
            key = literal_key(resolve(args[0], macros))
            if key is None and explicit:
                i += 1
                continue
            if key == "legacyInput":
                raise ManifestError(f"line {line}: legacyInput is reserved for Blinker.attachData")
            kind = explicit.get(key) or infer(resolve(args[1], macros), scopes)
        else:
            i += 1
            continue

        if key is None:
            raise ManifestError(f"line {line}: dynamic key, enumerate allowed keys with --field KEY=TYPE")
        validate_key(key)
        if not kind:
            raise ManifestError(f"line {line}: unknown value type, declare --field KEY=TYPE")
        if key in fields and fields[key] != kind:
            raise ManifestError(f"line {line}: conflicting field types, split the key or set --field KEY=TYPE")
        fields[key] = kind
        i += 1

    if not fields:
        raise ManifestError("no compatible fields found, provide --field KEY=TYPE")
    lines = [f"#define BLINKER_LEGACY_REVISION {revision}U", "#define BLINKER_LEGACY_FIELDS(X)"]
    for key, kind in sorted(fields.items()):
        escaped = re.sub(r'["\\?]', lambda m: "\\" + m[0], key)
        lines.append(f'    X("{escaped}", {kind})')
    return lines[0] + "\n" + " \\\n".join(lines[1:]) + "\n"


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("sketch", type=Path)
    cli.add_argument("--output", type=Path, required=True)
    cli.add_argument("--field", action="append", default=[], metavar="KEY=TYPE",
                     help="allowed or overridden field, repeat for every possible dynamic key")
    cli.add_argument("--revision", type=int, default=1)
    args = cli.parse_args()
    try:
        if args.output.suffix.lower() not in (".h", ".hpp") or args.output.resolve() == args.sketch.resolve():
            raise ManifestError("--output must be a separate .h or .hpp file")
        data = generate(args.sketch.read_text(encoding="utf-8-sig"), args.field, args.revision)
        with tempfile.NamedTemporaryFile("w", dir=args.output.parent, encoding="utf-8",
                                         newline="\n", delete=False) as tmp:
            tmp.write(data)
        try:
            os.replace(tmp.name, args.output)
        finally:
            Path(tmp.name).unlink(missing_ok=True)
    except ManifestError as exc:
        cli.error(str(exc))
    except (OSError, UnicodeError):
        cli.error("cannot read the UTF-8 sketch or write the generated header")


if __name__ == "__main__":
    main()
