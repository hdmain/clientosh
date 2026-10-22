#!/usr/bin/env python3
"""Mirror TerminalWidget::resizeGrid primary-screen logic and assert content survival."""

from __future__ import annotations


def make_grid(cols: int, rows: int, label_fn):
    return [label_fn(r, c) for r in range(rows) for c in range(cols)]


def cell(buf, cols, r, c):
    return buf[r * cols + c]


def resize(buf, old_cols, old_rows, cols, rows, scrollback: list[list]):
    """Returns (new_buf, row_delta, scrollback)."""
    next_buf = [""] * (cols * rows)
    copy_cols = min(cols, old_cols)
    row_delta = 0

    if rows < old_rows:
        drop = old_rows - rows
        row_delta = -drop
        for i in range(drop):
            line = [""] * cols
            for c in range(copy_cols):
                line[c] = cell(buf, old_cols, i, c)
            scrollback.append(line)
        for r in range(rows):
            for c in range(copy_cols):
                next_buf[r * cols + c] = cell(buf, old_cols, r + drop, c)
    elif rows > old_rows:
        want = rows - old_rows
        take = min(want, len(scrollback))
        blank = want - take
        row_delta = want
        for i in range(take):
            line = scrollback[len(scrollback) - take + i]
            for c in range(min(cols, len(line))):
                next_buf[(blank + i) * cols + c] = line[c]
        if take:
            del scrollback[-take:]
        for r in range(old_rows):
            for c in range(copy_cols):
                next_buf[(want + r) * cols + c] = cell(buf, old_cols, r, c)
    else:
        for r in range(rows):
            for c in range(copy_cols):
                next_buf[r * cols + c] = cell(buf, old_cols, r, c)

    return next_buf, row_delta, scrollback


def row_labels(buf, cols, rows):
    return [cell(buf, cols, r, 0) for r in range(rows)]


def main() -> None:
    cols, rows = 10, 8
    buf = make_grid(cols, rows, lambda r, c: f"R{r}" if c == 0 else ".")
    scrollback: list[list] = []

    # Shrink by 3 → keep bottom 5 rows (R3..R7), push R0..R2 to scrollback
    buf2, delta, scrollback = resize(buf, cols, rows, cols, 5, scrollback)
    assert delta == -3, delta
    assert row_labels(buf2, cols, 5) == ["R3", "R4", "R5", "R6", "R7"], row_labels(buf2, cols, 5)
    assert [line[0] for line in scrollback] == ["R0", "R1", "R2"]

    # Grow by 3 → pull scrollback back, restore original order
    buf3, delta2, scrollback = resize(buf2, cols, 5, cols, 8, scrollback)
    assert delta2 == 3, delta2
    assert row_labels(buf3, cols, 8) == [f"R{i}" for i in range(8)], row_labels(buf3, cols, 8)
    assert scrollback == []

    # Shrink then grow with wider cols still preserves row ids
    buf = make_grid(10, 6, lambda r, c: f"R{r}")
    scrollback = []
    buf_s, _, scrollback = resize(buf, 10, 6, 12, 4, scrollback)
    assert row_labels(buf_s, 12, 4) == ["R2", "R3", "R4", "R5"]
    buf_g, _, scrollback = resize(buf_s, 12, 4, 12, 6, scrollback)
    assert row_labels(buf_g, 12, 6) == ["R0", "R1", "R2", "R3", "R4", "R5"]
    assert scrollback == []

    # Old (buggy) top-copy behaviour would keep R0..R4 on shrink-to-5 — prove we don't
    buf = make_grid(8, 8, lambda r, c: f"R{r}")
    scrollback = []
    buf_s, _, scrollback = resize(buf, 8, 8, 8, 5, scrollback)
    assert row_labels(buf_s, 8, 5) != ["R0", "R1", "R2", "R3", "R4"]
    assert row_labels(buf_s, 8, 5) == ["R3", "R4", "R5", "R6", "R7"]

    print("OK: resize grid preserves bottom on shrink and restores from scrollback on grow")


if __name__ == "__main__":
    main()
