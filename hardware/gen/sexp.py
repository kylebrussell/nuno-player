"""Tiny KiCad s-expression reader/writer that preserves quoting."""
import re
TOK = re.compile(r'"(?:[^"\\]|\\.)*"|\(|\)|[^\s()]+')


def parse(text):
    st = [[]]
    for t in TOK.findall(text):
        if t == "(": st.append([])
        elif t == ")": x = st.pop(); st[-1].append(x)
        else: st[-1].append(t)
    return st[0]


def dump(x, ind=0):
    if not isinstance(x, list): return str(x)
    if all(not isinstance(e, list) for e in x): return "(" + " ".join(map(str, x)) + ")"
    out = "("; first = True
    for e in x:
        if isinstance(e, list): out += "\n" + "\t" * (ind + 1) + dump(e, ind + 1)
        else: out += ("" if first else " ") + str(e)
        first = False
    return out + "\n" + "\t" * ind + ")"


def q(s): return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'
def uq(s): return s[1:-1].replace('\\"', '"').replace("\\\\", "\\") if s[:1] == '"' else s
def kids(x, name): return [e for e in x if isinstance(e, list) and e and e[0] == name]
def kid(x, name): k = kids(x, name); return k[0] if k else None
