"""Key names to MAME input fields (keys.py)."""
import pytest

from a2gs.keys import UnknownKey, parse_chord


def test_chord():
    fields = parse_chord("Ctrl+OpenApple+Esc")
    assert len(fields) == 3
    assert len(set(fields)) == 3
    assert all(":" in f for f in fields)        # "port:field", as Lua's `press` takes


def test_unknown():
    with pytest.raises(UnknownKey) as e:
        parse_chord("Hyper")
    assert "Return" in str(e.value)             # it lists the names it knows


def test_letters_and_digits():
    assert parse_chord("a") == parse_chord("A")
    assert len(parse_chord("Shift+7")) == 2


def test_every_name_is_a_field_mame_lists():
    from a2gs.keys import NAMED, SEP, field_of
    listed = {l.rstrip("\n").replace("\t", SEP)
              for l in open(__file__.replace("test_keys.py", "ports-0.289.txt"))
              if not l.startswith("#")}
    names = list(NAMED) + list("abcdefghijklmnopqrstuvwxyz0123456789")
    assert [n for n in names if field_of(n) not in listed] == []
