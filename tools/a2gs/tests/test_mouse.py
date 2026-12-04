"""The mouse's plans and the screen's geometry (mouse.py): no machine."""
import pytest
from PIL import Image, ImageDraw

from a2gs import mouse
from a2gs.mouse import HOME, MOUSE_STEP


def test_home_first():
    assert mouse.plan_moves(10, 10, (1.0, 1.0))[0] == HOME


@pytest.mark.parametrize("x,y,scale", [(639, 199, (1.0, 1.0)), (0, 0, (1.0, 1.0)),
                                       (320, 100, (2.0, 0.5)), (5, 190, (1.5, 1.0))])
def test_steps_bounded(x, y, scale):
    for dx, dy in mouse.plan_moves(x, y, scale)[1:]:
        assert abs(dx) <= MOUSE_STEP and abs(dy) <= MOUSE_STEP


@pytest.mark.parametrize("x,y,scale", [(639, 199, (1.0, 1.0)), (0, 0, (1.0, 1.0)),
                                       (320, 100, (2.0, 0.5)), (5, 190, (1.5, 1.0))])
def test_sum(x, y, scale):
    steps = mouse.plan_moves(x, y, scale)[1:]
    assert (sum(s[0] for s in steps), sum(s[1] for s in steps)) == (round(x * scale[0]), round(y * scale[1]))


def test_relative_steps_for_a_drag():
    steps = mouse.plan_steps(-300, 7)
    assert all(abs(dx) <= MOUSE_STEP and abs(dy) <= MOUSE_STEP for dx, dy in steps)
    assert (sum(s[0] for s in steps), sum(s[1] for s in steps)) == (-300, 7)
    assert mouse.plan_steps(0, 0) == []


@pytest.mark.parametrize("x,y", [(640, 0), (0, 200), (-1, 5)])
def test_off_screen_refused(x, y):
    with pytest.raises(ValueError, match="640 x 200"):
        mouse.plan_moves(x, y, (1.0, 1.0))


def test_box_in_a_raw_shot():
    assert mouse.shot_box((704, 231), 330, 12, 120, 60) == (362, 28, 482, 88)


def test_box_in_a_doubled_shot():
    assert mouse.shot_box((704, 462), 330, 12, 120, 60) == (362, 56, 482, 176)


def test_box_in_a_shot_of_another_size():
    with pytest.raises(ValueError, match="704 x 231"):
        mouse.shot_box((640, 480), 0, 0, 10, 10)


def _raw_with_arrow(at=None, striped=True):
    """A raw snapshot: border, a desktop (striped like the Finder's, or
    plain), an arrow-ish blob with a white outline at `at`."""
    im = Image.new("RGB", (704, 231), (34, 34, 255))
    d = ImageDraw.Draw(im)
    for x in range(640):
        d.line([(32 + x, 16), (32 + x, 215)], fill=(255, 255, 255) if x % 2 and striped else (90, 90, 90))
    if at:
        x, y = at[0] + 32, at[1] + 16
        d.rectangle([x - 1, y - 1, x + 6, y + 9], fill=(255, 255, 255))
        for r in range(8):
            d.line([(x, y + r), (x + min(r, 5), y + r)], fill=(0, 0, 0))
    return im


def test_changed_corner_finds_the_moved_cursor():
    home, moved = _raw_with_arrow((0, 0), striped=False), _raw_with_arrow((100, 40), striped=False)
    assert mouse.changed_corner(home, moved) == (99, 39)       # the outline's corner


def test_changed_corner_without_a_change():
    assert mouse.changed_corner(_raw_with_arrow((0, 0)), _raw_with_arrow((0, 0))) is None


def test_scale_from_two_moves():
    home = _raw_with_arrow((0, 0))
    b, c = _raw_with_arrow((50, 20)), _raw_with_arrow((100, 40))
    assert mouse.scale_from(home, b, c, (100, 40)) == (2.0, 2.0)
