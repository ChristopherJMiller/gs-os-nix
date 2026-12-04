"""The mouse: plans in ADB counts, and where the screen is in a snapshot.

harness.lua's `mouse` verb moves MAME's ADB mouse by counts (its comment has
MAME's quirks). A position is reached by "home then step": a move of HOME
pins the cursor at the top left from anywhere, then steps of at most
MOUSE_STEP counts take it to the point. Every screen coordinate here is in
the 640 x 200 super hi-res screen. Measured under the Finder on MAME 0.289
(docs/EMULATOR.md, "The mouse").
"""
from __future__ import annotations

MOUSE_STEP = 63         # counts a step: the most MAME's 7-bit ADB report holds; linear to it
MOUSE_HOLD = 2          # frames a step is held: MAME drops a report equal to the one before
HOME = (-4000, -4000)
SCREEN = (640, 200)
DEFAULT_SCALE = (1.0, 1.0)  # counts per pixel under the Finder (640 mode); `mouse calibrate` measures

RAW_SIZE = (704, 231)   # MAME's IIgs snapshot; `a2gs shot` doubles its height
SHR_ORIGIN = (32, 16)   # the screen's top left in the raw snapshot (the border before it)
SHR_SCALE = (1, 1)      # raw pixels per screen pixel

HOME_BOX = 16           # the cursor at home lies within the top-left 16 x 16

CAL_B = (100, 40)       # `mouse calibrate`'s two moves from home, in counts: even,
CAL_C = (200, 80)       # so the cursor lands on the desktop pattern's same phase


def plan_steps(dx: int, dy: int) -> list[tuple[int, int]]:
    """(dx, dy) counts as the fewest steps of at most MOUSE_STEP on each axis."""
    n = max(-(-abs(dx) // MOUSE_STEP), -(-abs(dy) // MOUSE_STEP))
    steps, px, py = [], 0, 0
    for i in range(1, n + 1):
        cx, cy = dx * i // n, dy * i // n
        steps.append((cx - px, cy - py))
        px, py = cx, cy
    return steps


def to_counts(x: int, y: int, scale: tuple[float, float]) -> tuple[int, int]:
    """Screen pixel (x, y), in counts from the top left."""
    if not (0 <= x < SCREEN[0] and 0 <= y < SCREEN[1]):
        raise ValueError(f"({x}, {y}) is off the 640 x 200 screen")
    return round(x * scale[0]), round(y * scale[1])


def plan_moves(x: int, y: int, scale: tuple[float, float]) -> list[tuple[int, int]]:
    """The moves to screen pixel (x, y): home, then steps."""
    return [HOME, *plan_steps(*to_counts(x, y, scale))]


def shot_box(size: tuple[int, int], x: int, y: int, w: int, h: int) -> tuple[int, int, int, int]:
    """The screen's rectangle (x, y, w, h) as a box in a shot of `size`:
    MAME's raw snapshot or `a2gs shot`'s, twice as tall."""
    if size == RAW_SIZE:
        k = 1
    elif size == (RAW_SIZE[0], RAW_SIZE[1] * 2):
        k = 2
    else:
        raise ValueError(f"a shot of {size[0]} x {size[1]}: a2gs shots are 704 x 231 (--raw) or 704 x 462")
    ox, oy = SHR_ORIGIN
    sx, sy = SHR_SCALE
    return (ox + x * sx, (oy + y * sy) * k, ox + (x + w) * sx, (oy + (y + h) * sy) * k)


def changed_corner(home, moved) -> tuple[int, int] | None:
    """The top-left corner, in screen pixels, of what changed between two raw
    snapshots outside the top-left HOME_BOX: the cursor, moved from home."""
    from PIL import ImageChops
    box = shot_box(RAW_SIZE, 0, 0, *SCREEN)
    diff = ImageChops.difference(home.convert("RGB").crop(box), moved.convert("RGB").crop(box)).convert("L")
    px = diff.load()
    xs, ys = [], []
    for y in range(SCREEN[1]):
        for x in range(SCREEN[0]):
            if px[x, y] and not (x < HOME_BOX and y < HOME_BOX):
                xs.append(x)
                ys.append(y)
    return (min(xs) // SHR_SCALE[0], min(ys) // SHR_SCALE[1]) if xs else None


def scale_from(home, b, c, counts: tuple[int, int]) -> tuple[float, float]:
    """Counts per pixel, from the cursor at b and at c, `counts` apart."""
    pb, pc = changed_corner(home, b), changed_corner(home, c)
    if pb is None or pc is None:
        raise ValueError("the cursor was not found away from home")
    dx, dy = pc[0] - pb[0], pc[1] - pb[1]
    if dx <= 0 or dy <= 0:
        raise ValueError(f"the cursor moved ({dx}, {dy}) pixels for ({counts[0]}, {counts[1]}) counts")
    return round(counts[0] / dx, 3), round(counts[1] / dy, 3)
