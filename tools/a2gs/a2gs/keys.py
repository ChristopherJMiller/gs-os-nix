"""Key names to MAME input fields, for Lua's `press` verb (`a2gs key`).

A field is named "<port tag>\\t<field name>": a tab, since a port tag holds
colons and one field (";  :") does too. The table is MAME 0.289's, from Lua's
`ports` listing on `apple2gs`: the IIgs keyboard is the Mac ADB one
(:macadb:KEY0-KEY7). A letter or digit field is named "<plain>  <shifted>".
"""
from __future__ import annotations

SEP = "\t"
_LETTER_PORT = {**dict.fromkeys("abcdefghqrsvwxz", "KEY0"),
                **dict.fromkeys("oty", "KEY1"),
                **dict.fromkeys("ijklmnpu", "KEY2")}
_DIGIT_SHIFTED = dict(zip("0123456789", ")!@#$%^&*("))

NAMED = {
    "Return": ("KEY2", "Return"),
    "Esc": ("KEY3", "Esc"),
    "Tab": ("KEY3", "Tab"),
    "Delete": ("KEY3", "Backspace"),            # the IIgs DELETE key ($7F); KEY7 "Delete" is forward delete
    "Space": ("KEY3", "Space"),
    "Left": ("KEY3", "Left Arrow"),
    "Right": ("KEY3", "Right Arrow"),
    "Up": ("KEY3", "Up Arrow"),
    "Down": ("KEY3", "Down Arrow"),
    "Ctrl": ("KEY3", "Control"),
    "OpenApple": ("KEY3", "Command / Open Apple"),
    "Option": ("KEY3", "Option / Solid Apple"),
    "Shift": ("KEY3", "Shift"),
    "Reset": ("KEY5", "Reset / Power"),
}


class UnknownKey(ValueError):
    pass


def field_of(name: str) -> str:
    if name in NAMED:
        port, field = NAMED[name]
    elif len(name) == 1 and name.lower() in _LETTER_PORT:
        c = name.lower()
        port, field = _LETTER_PORT[c], f"{c}  {c.upper()}"
    elif len(name) == 1 and name in _DIGIT_SHIFTED:
        port, field = "KEY1", f"{name}  {_DIGIT_SHIFTED[name]}"
    else:
        raise UnknownKey(f"no key named {name!r}: the names are {' '.join(NAMED)}, "
                         "a letter or a digit")
    return f":macadb:{port}{SEP}{field}"


def parse_chord(spec: str) -> list[str]:
    """`Ctrl+OpenApple+Esc` -> the three fields, held together."""
    return [field_of(n) for n in spec.split("+")]
