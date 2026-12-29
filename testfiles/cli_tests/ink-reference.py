# SPDX-License-Identifier: GPL-2.0-or-later
"""Independent flat CMYK and spot-plate reference for the ink compositor test.

    python ink-reference.py --output FILE [--count 10000] [--seed N]

Each line of FILE is one scene for a single pixel. One space separates all tokens:

    scene = item... "=" c m y k s v
    item  = "P" kind OP OPM f q C M Y K S V
          | "G" I K q m [item...] "E"

P is a paint. kind is 0 device CMYK, 1 spot S, 2 spot V, 3 Registration (six equal
amounts) or 4 None (no operation, not even shape). Amounts of other inks are 0.
OP is overprint, OPM the overprint mode, f the geometric shape, q the opacity.
G is a group with its isolated and knockout bits, opacity and mask. E closes it, and
it may be empty. The mask scales opacity only, never shape.
The page is an isolated, non-knockout group that starts transparent. The values after
"=" are its tints on paper. Every blend mode is Normal.

The evaluator keeps straight color and alpha separately, including when
removing a group's initial backdrop. The C++ compositor stores their product.
"""
import argparse
import random
from dataclasses import dataclass
from math import isclose

CMYK, SPOT_S, SPOT_V, REGISTRATION, NONE = range(5)
# The channels each kind of paint names, in the order C M Y K S V.
MEMBERS = {CMYK: (0, 1, 2, 3), SPOT_S: (4,), SPOT_V: (5,), REGISTRATION: (0, 1, 2, 3, 4, 5), NONE: ()}
CLEAR = (0.0,) * 6
MAX_DEPTH = 4


@dataclass
class Paint:
    kind: int
    overprint: int
    mode: int
    shape: float
    opacity: float
    tints: list

    def sets(self, channel):
        """Whether the paint replaces this channel, even with zero, or leaves the backdrop."""
        if not self.overprint:
            return True
        if self.kind == CMYK and self.mode == 1 and self.tints[channel] == 0:
            return False
        return channel in MEMBERS[self.kind]


@dataclass
class Group:
    isolated: int
    knockout: int
    opacity: float
    mask: float
    items: list


def union(a, b):
    return a + b - a * b


def composite(group, backdrop, backdrop_alpha):
    """Return the group's own color, shape and alpha, with its backdrop removed."""
    # C0 and alpha0, the initial backdrop.
    c0, a0 = (CLEAR, 0.0) if group.isolated else (backdrop, backdrop_alpha)
    # Ci and alpha_i include that backdrop. fg_i and alpha_g_i are of the elements alone.
    color, alpha = c0, a0
    group_shape = group_alpha = 0.0

    for item in group.items:
        if isinstance(item, Paint) and item.kind == NONE:
            continue

        # Cb, alpha_b and alpha_g_b, which this element is painted over.
        if group.knockout:
            below, below_alpha, below_group_alpha = c0, a0, 0.0
        else:
            below, below_alpha, below_group_alpha = color, alpha, group_alpha

        # Cs, fs and alpha_s, and the blend function's result B(Cb, Cs).
        if isinstance(item, Group):
            source, shape, source_alpha = composite(item, below, below_alpha)
            source_alpha *= item.opacity * item.mask
            blend = source
        else:
            # A channel that is left alone has Cs = 0 already and B = Cb.
            source, shape = item.tints, item.shape
            source_alpha = shape * item.opacity
            blend = [source[i] if item.sets(i) else below[i] for i in range(6)]

        # Shape alone removes earlier elements, so zero alpha still knocks out.
        group_shape = union(group_shape, shape)
        group_alpha = ((1 - shape) * group_alpha
                       + (shape - source_alpha) * below_group_alpha
                       + source_alpha)
        previous, previous_alpha = color, alpha
        alpha = union(a0, group_alpha)
        if alpha == 0:
            color = CLEAR  # Undefined, and always weighted by zero.
            continue
        color = [((1 - shape) * previous_alpha * previous[i]
                  + (shape - source_alpha) * below_alpha * below[i]
                  + source_alpha * ((1 - below_alpha) * source[i] + below_alpha * blend[i])) / alpha
                 for i in range(6)]

    if group_alpha > 0:
        # C = Cn + (Cn - C0) * (alpha0 / alpha_g_n - alpha0)
        removal = a0 / group_alpha - a0
        color = [color[i] + (color[i] - c0[i]) * removal for i in range(6)]
    return color, group_shape, group_alpha


def tints_on_paper(items):
    page = Group(isolated=1, knockout=0, opacity=1, mask=1, items=items)
    color, _, alpha = composite(page, CLEAR, 0.0)
    tints = [alpha * c for c in color]
    if not all(-1e-9 <= t <= 1 + 1e-9 for t in tints):
        raise ArithmeticError(f"tints out of range: {tints}")
    return [min(1.0, max(0.0, t)) for t in tints]


def tokens(items):
    """Inputs have at most four decimals, so six digits read back as the very same numbers."""
    result = []
    for item in items:
        if isinstance(item, Paint):
            numbers = [item.kind, item.overprint, item.mode, item.shape, item.opacity, *item.tints]
            result += ["P", *(f"{n:g}" for n in numbers)]
        else:
            numbers = [item.isolated, item.knockout, item.opacity, item.mask]
            result += ["G", *(f"{n:g}" for n in numbers), *tokens(item.items), "E"]
    return result


def scene_line(items):
    return " ".join([*tokens(items), "=", *(f"{t:.12f}" for t in tints_on_paper(items))])


def control(knockout):
    """K 40%, then a half-masked group: S 80%, and V 100% overprinting at half opacity."""
    return [
        Paint(CMYK, 0, 0, 1, 1, [0, 0, 0, 0.4, 0, 0]),
        Group(isolated=0, knockout=knockout, opacity=1, mask=0.5, items=[
            Paint(SPOT_S, 0, 0, 1, 1, [0, 0, 0, 0, 0.8, 0]),
            Paint(SPOT_V, 1, 0, 1, 0.5, [0, 0, 0, 0, 0, 1]),
        ]),
    ]


CONTROLS = [
    (control(knockout=1), [0, 0, 0, 0.4, 0, 0.25]),
    (control(knockout=0), [0, 0, 0, 0.2, 0.4, 0.25]),
]


def check_controls():
    for items, expected in CONTROLS:
        actual = tints_on_paper(items)
        if not all(isclose(a, e, abs_tol=1e-12) for a, e in zip(actual, expected)):
            raise SystemExit(f"FAIL control: expected {expected}, got {actual}")


# Python promises the same sequence in every version for random() only, not for choice() etc.
def pick(rng, choices):
    return choices[int(rng.random() * len(choices))]


def amount(rng, zero, one):
    """0 or 1 with the given chances, otherwise a fraction with four decimals."""
    chance = rng.random()
    if chance < zero:
        return 0
    return 1 if chance < zero + one else round(rng.random(), 4)


def random_paint(rng):
    kind = pick(rng, (CMYK, CMYK, CMYK, SPOT_S, SPOT_S, SPOT_V, SPOT_V, REGISTRATION, NONE))
    overprint, mode = pick(rng, (0, 1)), pick(rng, (0, 1))
    shape, opacity = amount(rng, 0.05, 0.45), amount(rng, 0.05, 0.45)
    tints = [0] * 6
    for channel in MEMBERS[kind]:
        tints[channel] = amount(rng, 0.3, 0.15)
    if kind == REGISTRATION:
        tints = [tints[0]] * 6
    return Paint(kind, overprint, mode, shape, opacity, tints)


def random_items(rng, count, depth=0):
    items = []
    for _ in range(count):
        if depth < MAX_DEPTH and rng.random() < 0.4:
            isolated, knockout = pick(rng, (0, 1)), pick(rng, (0, 1))
            opacity, mask = amount(rng, 0.05, 0.45), amount(rng, 0.05, 0.45)
            children = random_items(rng, pick(rng, (0, 1, 2, 3, 4)), depth + 1)
            items.append(Group(isolated, knockout, opacity, mask, children))
        else:
            items.append(random_paint(rng))
    return items


def main():
    parser = argparse.ArgumentParser(description="Write single-pixel ink scenes with their expected tints.")
    parser.add_argument("--output", required=True, metavar="FILE")
    parser.add_argument("--count", type=int, default=10000, help="lines in all, the controls included")
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    if args.count < len(CONTROLS):
        parser.error(f"--count must be at least {len(CONTROLS)}")

    check_controls()
    rng = random.Random(args.seed)
    with open(args.output, "w", encoding="ascii", newline="\n") as output:
        for items, _ in CONTROLS:
            output.write(scene_line(items) + "\n")
        for _ in range(args.count - len(CONTROLS)):
            output.write(scene_line(random_items(rng, pick(rng, (1, 2, 3, 4)))) + "\n")
    print(f"PASS {len(CONTROLS)} controls, wrote {args.count} scenes with seed {args.seed}")


if __name__ == "__main__":
    main()
