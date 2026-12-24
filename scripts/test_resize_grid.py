#!/usr/bin/env python3
"""Mirror TerminalWidget::resizeGrid primary-screen logic and assert content survival."""

from __future__ import annotations


def make_grid(cols: int, rows: int, label_fn):
    return [label_fn(r, c) for r in range(rows) for c in range(cols)]


def cell(buf, cols, r, c):
    return buf[r * cols + c]


def resize(buf, old_cols, old_rows, cols, rows, scrollback: list[list], cursor_row=None):
    """Returns (new_buf, row_delta, scrollback). The cursor defaults to the last row."""
    if cursor_row is None:
        cursor_row = old_rows - 1
    next_buf = [""] * (cols * rows)
    copy_cols = min(cols, old_cols)
    row_delta = 0

    if rows < old_rows:
        # Unused rows below the cursor are given up before any content scrolls away.
        last_used = max(0, min(cursor_row, old_rows - 1))
        for r in range(old_rows - 1, last_used, -1):
            if any(cell(buf, old_cols, r, c) for c in range(old_cols)):
                last_used = r
                break
        drop = max(0, last_used - (rows - 1))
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
        # Rows the scrollback cannot fill stay blank at the bottom.
        take = min(rows - old_rows, len(scrollback))
        row_delta = take
        for i in range(take):
            line = scrollback[len(scrollback) - take + i]
            for c in range(min(cols, len(line))):
                next_buf[i * cols + c] = line[c]
        if take:
            del scrollback[-take:]
        for r in range(old_rows):
            for c in range(copy_cols):
                next_buf[(take + r) * cols + c] = cell(buf, old_cols, r, c)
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

    # A mostly empty screen keeps its content in place in both directions
    buf = make_grid(8, 8, lambda r, c: f"R{r}" if r < 2 else "")
    scrollback = []
    buf_s, delta, scrollback = resize(buf, 8, 8, 8, 5, scrollback, cursor_row=1)
    assert delta == 0 and scrollback == []
    assert row_labels(buf_s, 8, 5) == ["R0", "R1", "", "", ""]
    buf_g, delta, scrollback = resize(buf_s, 8, 5, 8, 8, scrollback, cursor_row=1)
    assert delta == 0
    assert row_labels(buf_g, 8, 8) == ["R0", "R1"] + [""] * 6

    print("OK: resize grid preserves bottom on shrink and restores from scrollback on grow")


if __name__ == "__main__":
    main()
