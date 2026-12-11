"""A second, separately written rules engine of the draughts game (Russian draughts, the Estonian "kabe"), slow and plain, for
checking client/draughts.c: the board is a dict {(file, rank): 'w' | 'W' | 'b' | 'B'} (capital = a king), file and rank 0..7,
a1 = (0, 0) is dark.  A move is (from, path tuple, taken frozenset); two ways to the same square over the same pieces count once
(as in draughts.c: they end in the same position).

    python3 -I tests/draughts_ref.py perft FEN DEPTH
    python3 -I tests/draughts_ref.py moves FEN
"""
import sys

DIRS = ((1, 1), (-1, 1), (1, -1), (-1, -1))


def on_board(f, r):
    return 0 <= f < 8 and 0 <= r < 8


def parse(fen):
    side = 'w' if fen[0] in 'Ww' else 'b'
    board = {}
    for part in fen[1:].split(':'):
        if not part:
            continue
        colour = 'w' if part[0] in 'Ww' else 'b'
        for sq in part[1:].split(','):
            if not sq:
                continue
            king = sq[0] in 'Kk'
            if king:
                sq = sq[1:]
            f, r = ord(sq[0]) - ord('a'), int(sq[1]) - 1
            board[(f, r)] = colour.upper() if king else colour
    return board, side


def name(sq):
    return 'abcdefgh'[sq[0]] + str(sq[1] + 1)


def colour_of(piece):
    return piece.lower()


def last_rank(side):
    return 7 if side == 'w' else 0


def captures_from(board, side, start, king):
    """Every finished capture sequence of the piece on `start`."""
    out = []

    def empty(sq, taken):
        # the moving piece has left its square; the taken pieces are still there
        return sq == start or sq not in board

    def enemy(sq, taken):
        return sq != start and sq in board and colour_of(board[sq]) != side and sq not in taken

    def king_jumps(sq, taken):
        res = []
        for df, dr in DIRS:
            f, r = sq[0] + df, sq[1] + dr
            while on_board(f, r) and empty((f, r), taken):
                f, r = f + df, r + dr
            if not on_board(f, r) or not enemy((f, r), taken):
                continue
            victim = (f, r)
            f, r = f + df, r + dr
            lands = []
            while on_board(f, r) and empty((f, r), taken):
                lands.append((f, r))
                f, r = f + df, r + dr
            if lands:
                res.append((victim, lands))
        return res

    def man_jumps(sq, taken):
        res = []
        for df, dr in DIRS:
            v = (sq[0] + df, sq[1] + dr)
            l = (sq[0] + 2 * df, sq[1] + 2 * dr)
            if on_board(*l) and enemy(v, taken) and empty(l, taken):
                res.append((v, [l]))
        return res

    def walk(sq, path, taken, is_king, promoted):
        jumps = king_jumps(sq, taken) if is_king else man_jumps(sq, taken)
        if not jumps:
            if path:
                out.append((start, tuple(path), frozenset(taken), promoted))
            return
        for victim, lands in jumps:
            nt = taken | {victim}
            if is_king:
                going_on = [l for l in lands if king_jumps(l, nt)]
                if going_on:
                    for l in going_on:
                        walk(l, path + [l], nt, True, promoted)
                else:
                    for l in lands:
                        out.append((start, tuple(path + [l]), frozenset(nt), promoted))
            else:
                l = lands[0]
                if l[1] == last_rank(side):
                    walk(l, path + [l], nt, True, True)
                else:
                    walk(l, path + [l], nt, False, False)

    walk(start, [], set(), king, False)
    return out


def moves(board, side):
    caps = []
    for sq, piece in list(board.items()):
        if colour_of(piece) == side:
            caps += captures_from(board, side, sq, piece.isupper())
    if caps:
        seen, res = set(), []
        for start, path, taken, promoted in caps:
            k = (start, path[-1], taken, promoted)
            if k not in seen:
                seen.add(k)
                res.append((start, path, taken, promoted))
        return res
    res = []
    fwd = 1 if side == 'w' else -1
    for sq, piece in board.items():
        if colour_of(piece) != side:
            continue
        if piece.isupper():
            for df, dr in DIRS:
                f, r = sq[0] + df, sq[1] + dr
                while on_board(f, r) and (f, r) not in board:
                    res.append((sq, ((f, r),), frozenset(), False))
                    f, r = f + df, r + dr
        else:
            for df in (1, -1):
                t = (sq[0] + df, sq[1] + fwd)
                if on_board(*t) and t not in board:
                    res.append((sq, (t,), frozenset(), t[1] == last_rank(side)))
    return res


def play(board, side, move):
    start, path, taken, promoted = move
    b = dict(board)
    piece = b.pop(start)
    for v in taken:
        del b[v]
    if promoted:
        piece = piece.upper()
    b[path[-1]] = piece
    return b, ('b' if side == 'w' else 'w')


def text(move):
    start, path, taken, promoted = move
    sep = ':' if taken else '-'
    return name(start) + ''.join(sep + name(p) for p in path)


def perft(board, side, depth):
    ms = moves(board, side)
    if depth <= 1:
        return len(ms) if depth == 1 else 1
    return sum(perft(*play(board, side, m), depth - 1) for m in ms)


if __name__ == '__main__':
    if len(sys.argv) >= 4 and sys.argv[1] == 'perft':
        b, s = parse(sys.argv[2])
        print(perft(b, s, int(sys.argv[3])))
    elif len(sys.argv) >= 3 and sys.argv[1] == 'moves':
        b, s = parse(sys.argv[2])
        for m in sorted(text(m) for m in moves(b, s)):
            print(m)
    else:
        print(__doc__)
        sys.exit(2)
