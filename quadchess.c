#include "quadchess.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static QCPos make_pos(int r, int c) {
    QCPos p = {r, c};
    return p;
}

static bool same_pos(QCPos a, QCPos b) {
    return a.row == b.row && a.col == b.col;
}

static int sign_int(int x) {
    return (x > 0) - (x < 0);
}

static void place_piece(QCGame *g, int r, int c, QCPieceType type, QCColor color, bool moved) {
    if (!qc_is_valid_square(r, c)) return;
    g->grid[r][c].type = type;
    g->grid[r][c].color = color;
    g->grid[r][c].has_moved = moved;
}

static void clear_square(QCGame *g, int r, int c) {
    if (!qc_is_valid_square(r, c)) return;
    g->grid[r][c].type = QC_EMPTY;
    g->grid[r][c].color = QC_NONE;
    g->grid[r][c].has_moved = false;
}

bool qc_is_corner_cutout(int row, int col) {
    return ((row <= 2 || row >= 11) && (col <= 2 || col >= 11));
}

bool qc_is_valid_square(int row, int col) {
    if (row < 0 || row >= BOARD_SIZE || col < 0 || col >= BOARD_SIZE) return false;
    if (qc_is_corner_cutout(row, col)) return false;
    return true;
}

bool qc_is_player_active(const QCGame *g, QCColor color) {
    if (color < QC_RED || color > QC_YELLOW) return false;
    return g->status[color] == QC_STATUS_ACTIVE;
}

static bool can_target_square(const QCGame *g, QCColor mover_color, int r, int c) {
    if (!qc_is_valid_square(r, c)) return false;
    QCPiece target = g->grid[r][c];
    if (target.type == QC_EMPTY) return true;
    if (target.color == mover_color) return false;
    // Eliminated players' kings cannot be captured by other players
    if (target.type == QC_KING && !qc_is_player_active(g, target.color)) {
        return false;
    }
    return true;
}

int qc_piece_value(QCPieceType type) {
    switch (type) {
        case QC_PAWN:   return 1;
        case QC_KNIGHT:
        case QC_BISHOP: return 3;
        case QC_ROOK:   return 5;
        case QC_QUEEN:  return 9;
        case QC_KING:
        default:        return 0;
    }
}

int qc_total_score(const QCGame *g, QCColor color) {
    if (color < QC_RED || color > QC_YELLOW) return 0;
    return g->capture_score[color] + g->bonus_score[color];
}

const char *qc_color_name(QCColor color) {
    switch (color) {
        case QC_RED:    return "RED";
        case QC_GREEN:  return "GREEN";
        case QC_BLUE:   return "BLUE";
        case QC_YELLOW: return "YELLOW";
        default:        return "NONE";
    }
}

char qc_piece_symbol(QCPieceType type) {
    switch (type) {
        case QC_PAWN:   return 'P';
        case QC_KNIGHT: return 'N';
        case QC_BISHOP: return 'B';
        case QC_ROOK:   return 'R';
        case QC_QUEEN:  return 'Q';
        case QC_KING:   return 'K';
        default:        return '.';
    }
}

static void recalculate_captures(QCGame *g) {
    for (int c = 1; c <= 4; c++) {
        g->capture_score[c] = 0;
        g->captured_log_count[c] = 0;
    }
    for (int i = 0; i < g->history_count; i++) {
        const QCMoveRecord *m = &g->history[i];
        if (!m->was_castling && m->captured_piece.type != QC_EMPTY) {
            QCColor capturer = m->moved_piece.color;
            if (capturer >= QC_RED && capturer <= QC_YELLOW) {
                // No points gained when capturing pieces of an eliminated player
                if (!m->captured_from_eliminated_player) {
                    g->capture_score[capturer] += qc_piece_value(m->captured_piece.type);
                }
                int idx = g->captured_log_count[capturer];
                if (idx < MAX_HISTORY) {
                    g->captured_log[capturer][idx] = m->captured_piece;
                    g->captured_log_count[capturer]++;
                }
            }
        }
    }
}

static void reset_scores_and_timers(QCGame *g) {
    for (int c = 1; c <= 4; c++) {
        g->capture_score[c] = 0;
        g->bonus_score[c] = 0;
        g->time_remaining[c] = INITIAL_TIME_SECONDS;
        g->status[c] = QC_STATUS_ACTIVE;
        g->captured_log_count[c] = 0;
    }
}

void qc_init_game(QCGame *g) {
    memset(g, 0, sizeof(*g));

    g->player_order[0] = QC_BLUE;
    g->player_order[1] = QC_YELLOW;
    g->player_order[2] = QC_RED;
    g->player_order[3] = QC_GREEN;

    g->active_count = 4;
    for (int i = 0; i < 4; i++) {
        g->active_players[i] = g->player_order[i];
    }

    g->turn_index = 0;
    g->current_turn = g->active_players[0];
    g->ep_target = make_pos(-1, -1);
    g->ep_capture_pos = make_pos(-1, -1);
    g->game_over = false;
    g->result_msg[0] = '\0';
    g->status_msg[0] = '\0';
    g->history_count = 0;

    reset_scores_and_timers(g);

    // RED (Top: row 0 & 1, cols 3..10)
    place_piece(g, 0, 3,  QC_ROOK,   QC_RED, false);
    place_piece(g, 0, 4,  QC_KNIGHT, QC_RED, false);
    place_piece(g, 0, 5,  QC_BISHOP, QC_RED, false);
    place_piece(g, 0, 6,  QC_QUEEN,  QC_RED, false);
    place_piece(g, 0, 7,  QC_KING,   QC_RED, false);
    place_piece(g, 0, 8,  QC_BISHOP, QC_RED, false);
    place_piece(g, 0, 9,  QC_KNIGHT, QC_RED, false);
    place_piece(g, 0, 10, QC_ROOK,   QC_RED, false);
    for (int c = 3; c <= 10; c++) {
        place_piece(g, 1, c, QC_PAWN, QC_RED, false);
    }

    // GREEN (Right: col 13 & 12, rows 3..10)
    place_piece(g, 3, 13,  QC_ROOK,   QC_GREEN, false);
    place_piece(g, 4, 13,  QC_KNIGHT, QC_GREEN, false);
    place_piece(g, 5, 13,  QC_BISHOP, QC_GREEN, false);
    place_piece(g, 6, 13,  QC_KING,   QC_GREEN, false);
    place_piece(g, 7, 13,  QC_QUEEN,  QC_GREEN, false);
    place_piece(g, 8, 13,  QC_BISHOP, QC_GREEN, false);
    place_piece(g, 9, 13,  QC_KNIGHT, QC_GREEN, false);
    place_piece(g, 10, 13, QC_ROOK,   QC_GREEN, false);
    for (int r = 3; r <= 10; r++) {
        place_piece(g, r, 12, QC_PAWN, QC_GREEN, false);
    }

    // BLUE (Bottom: row 13 & 12, cols 3..10)
    place_piece(g, 13, 3,  QC_ROOK,   QC_BLUE, false);
    place_piece(g, 13, 4,  QC_KNIGHT, QC_BLUE, false);
    place_piece(g, 13, 5,  QC_BISHOP, QC_BLUE, false);
    place_piece(g, 13, 6,  QC_KING,   QC_BLUE, false);
    place_piece(g, 13, 7,  QC_QUEEN,  QC_BLUE, false);
    place_piece(g, 13, 8,  QC_BISHOP, QC_BLUE, false);
    place_piece(g, 13, 9,  QC_KNIGHT, QC_BLUE, false);
    place_piece(g, 13, 10, QC_ROOK,   QC_BLUE, false);
    for (int c = 3; c <= 10; c++) {
        place_piece(g, 12, c, QC_PAWN, QC_BLUE, false);
    }

    // YELLOW (Left: col 0 & 1, rows 3..10)
    place_piece(g, 3, 0,  QC_ROOK,   QC_YELLOW, false);
    place_piece(g, 4, 0,  QC_KNIGHT, QC_YELLOW, false);
    place_piece(g, 5, 0,  QC_BISHOP, QC_YELLOW, false);
    place_piece(g, 6, 0,  QC_QUEEN,  QC_YELLOW, false);
    place_piece(g, 7, 0,  QC_KING,   QC_YELLOW, false);
    place_piece(g, 8, 0,  QC_BISHOP, QC_YELLOW, false);
    place_piece(g, 9, 0,  QC_KNIGHT, QC_YELLOW, false);
    place_piece(g, 10, 0, QC_ROOK,   QC_YELLOW, false);
    for (int r = 3; r <= 10; r++) {
        place_piece(g, r, 1, QC_PAWN, QC_YELLOW, false);
    }

    qc_evaluate_turn_state(g);
}

static void add_move_if_ok(QCPos *out, int *count, int max_moves, int r, int c) {
    if (*count < max_moves && qc_is_valid_square(r, c)) {
        out[*count] = make_pos(r, c);
        (*count)++;
    }
}

static void add_sliding_moves(const QCGame *g, int r, int c, QCColor color,
                              const int dirs[][2], int num_dirs,
                              QCPos *out, int *count, int max_moves) {
    for (int d = 0; d < num_dirs; d++) {
        for (int step = 1; step < BOARD_SIZE; step++) {
            int nr = r + dirs[d][0] * step;
            int nc = c + dirs[d][1] * step;
            if (!qc_is_valid_square(nr, nc)) break;
            QCPiece target = g->grid[nr][nc];
            if (target.type != QC_EMPTY && target.color == color) break;
            if (can_target_square(g, color, nr, nc)) {
                add_move_if_ok(out, count, max_moves, nr, nc);
            }
            if (target.type != QC_EMPTY) break;
        }
    }
}

static void check_castle_dir(const QCGame *g, int kr, int kc, QCColor color,
                             int r_dir, int c_dir, QCPos *out, int *count, int max_moves) {
    int rook_r = (r_dir == 0) ? kr : (r_dir == 1 ? 10 : 3);
    int rook_c = (r_dir == 0) ? (c_dir == 1 ? 10 : 3) : kc;

    if (!qc_is_valid_square(rook_r, rook_c)) return;
    QCPiece rook = g->grid[rook_r][rook_c];
    if (rook.type != QC_ROOK || rook.color != color || rook.has_moved) return;

    int path_squares = (rook_c == 3 || rook_r == 3) ? 3 : 2;
    for (int i = 1; i <= path_squares; i++) {
        int pr = kr + i * r_dir;
        int pc = kc + i * c_dir;
        if (!qc_is_valid_square(pr, pc)) return;
        if (i <= 2 && qc_is_square_attacked_by_any_opponent(g, pr, pc, color)) {
            return;
        }
        if (i < path_squares && g->grid[pr][pc].type != QC_EMPTY) {
            return;
        }
    }

    add_move_if_ok(out, count, max_moves, kr + 2 * r_dir, kc + 2 * c_dir);
}

int qc_get_pseudo_moves(const QCGame *g, int row, int col, QCPos *out_moves, int max_moves) {
    int count = 0;
    if (!qc_is_valid_square(row, col)) return 0;
    QCPiece p = g->grid[row][col];
    if (p.type == QC_EMPTY) return 0;

    switch (p.type) {
        case QC_PAWN: {
            int dr = 0, dc = 0, start_r = -1, start_c = -1;
            switch (p.color) {
                case QC_RED:    dr =  1; dc =  0; start_r = 1;  break;
                case QC_BLUE:   dr = -1; dc =  0; start_r = 12; break;
                case QC_GREEN:  dr =  0; dc = -1; start_c = 12; break;
                case QC_YELLOW: dr =  0; dc =  1; start_c = 1;  break;
                default: break;
            }

            int r1 = row + dr, c1 = col + dc;
            if (qc_is_valid_square(r1, c1) && g->grid[r1][c1].type == QC_EMPTY) {
                add_move_if_ok(out_moves, &count, max_moves, r1, c1);
                bool on_start = (start_r != -1 && row == start_r) || (start_c != -1 && col == start_c);
                int r2 = row + 2 * dr, c2 = col + 2 * dc;
                if (on_start && qc_is_valid_square(r2, c2) && g->grid[r2][c2].type == QC_EMPTY) {
                    add_move_if_ok(out_moves, &count, max_moves, r2, c2);
                }
            }

            QCPos cap1, cap2;
            if (p.color == QC_RED || p.color == QC_BLUE) {
                cap1 = make_pos(row + dr, col - 1);
                cap2 = make_pos(row + dr, col + 1);
            } else {
                cap1 = make_pos(row - 1, col + dc);
                cap2 = make_pos(row + 1, col + dc);
            }

            QCPos caps[2] = {cap1, cap2};
            for (int i = 0; i < 2; i++) {
                if (qc_is_valid_square(caps[i].row, caps[i].col)) {
                    QCPiece t = g->grid[caps[i].row][caps[i].col];
                    if (t.type != QC_EMPTY && t.color != p.color &&
                        can_target_square(g, p.color, caps[i].row, caps[i].col)) {
                        add_move_if_ok(out_moves, &count, max_moves, caps[i].row, caps[i].col);
                    }
                }
            }

            if (qc_is_valid_square(g->ep_target.row, g->ep_target.col)) {
                if (same_pos(g->ep_target, cap1) || same_pos(g->ep_target, cap2)) {
                    QCPos actual_pawn = make_pos(g->ep_target.row - dr, g->ep_target.col - dc);
                    bool adjacent = (p.color == QC_RED || p.color == QC_BLUE)
                                    ? (row == actual_pawn.row)
                                    : (col == actual_pawn.col);
                    if (adjacent && qc_is_valid_square(actual_pawn.row, actual_pawn.col)) {
                        QCPiece ep_p = g->grid[actual_pawn.row][actual_pawn.col];
                        if (ep_p.type != QC_EMPTY && ep_p.color != p.color) {
                            add_move_if_ok(out_moves, &count, max_moves, g->ep_target.row, g->ep_target.col);
                        }
                    }
                }
            }
            break;
        }
        case QC_ROOK: {
            static const int dirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            add_sliding_moves(g, row, col, p.color, dirs, 4, out_moves, &count, max_moves);
            break;
        }
        case QC_BISHOP: {
            static const int dirs[4][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
            add_sliding_moves(g, row, col, p.color, dirs, 4, out_moves, &count, max_moves);
            break;
        }
        case QC_QUEEN: {
            static const int dirs[8][2] = {
                {-1, -1}, {-1, 0}, {-1, 1}, {0, -1},
                {0, 1},   {1, -1}, {1, 0},  {1, 1}
            };
            add_sliding_moves(g, row, col, p.color, dirs, 8, out_moves, &count, max_moves);
            break;
        }
        case QC_KNIGHT: {
            static const int jumps[8][2] = {
                {-2, -1}, {-2, 1}, {-1, -2}, {-1, 2},
                {1, -2},  {1, 2},  {2, -1},  {2, 1}
            };
            for (int i = 0; i < 8; i++) {
                int nr = row + jumps[i][0];
                int nc = col + jumps[i][1];
                if (can_target_square(g, p.color, nr, nc)) {
                    add_move_if_ok(out_moves, &count, max_moves, nr, nc);
                }
            }
            break;
        }
        case QC_KING: {
            static const int dirs[8][2] = {
                {-1, -1}, {-1, 0}, {-1, 1}, {0, -1},
                {0, 1},   {1, -1}, {1, 0},  {1, 1}
            };
            for (int i = 0; i < 8; i++) {
                int nr = row + dirs[i][0];
                int nc = col + dirs[i][1];
                if (can_target_square(g, p.color, nr, nc)) {
                    add_move_if_ok(out_moves, &count, max_moves, nr, nc);
                }
            }
            if (!p.has_moved) {
                if (p.color == QC_RED || p.color == QC_BLUE) {
                    check_castle_dir(g, row, col, p.color, 0, 1, out_moves, &count, max_moves);
                    check_castle_dir(g, row, col, p.color, 0, -1, out_moves, &count, max_moves);
                } else if (p.color == QC_YELLOW || p.color == QC_GREEN) {
                    check_castle_dir(g, row, col, p.color, 1, 0, out_moves, &count, max_moves);
                    check_castle_dir(g, row, col, p.color, -1, 0, out_moves, &count, max_moves);
                }
            }
            break;
        }
        default:
            break;
    }

    return count;
}

bool qc_is_square_attacked_by(const QCGame *g, int target_r, int target_c, QCColor attacker) {
    if (!qc_is_valid_square(target_r, target_c) || attacker < QC_RED || attacker > QC_YELLOW) {
        return false;
    }
    QCPos target = make_pos(target_r, target_c);

    for (int r = 0; r < BOARD_SIZE; r++) {
        for (int c = 0; c < BOARD_SIZE; c++) {
            if (!qc_is_valid_square(r, c)) continue;
            QCPiece p = g->grid[r][c];
            if (p.type == QC_EMPTY || p.color != attacker) continue;

            if (p.type == QC_PAWN) {
                int dr = 0, dc = 0;
                switch (attacker) {
                    case QC_RED:    dr =  1; break;
                    case QC_BLUE:   dr = -1; break;
                    case QC_GREEN:  dc = -1; break;
                    case QC_YELLOW: dc =  1; break;
                    default: break;
                }
                QCPos a1, a2;
                if (dr != 0) {
                    a1 = make_pos(r + dr, c - 1);
                    a2 = make_pos(r + dr, c + 1);
                } else {
                    a1 = make_pos(r - 1, c + dc);
                    a2 = make_pos(r + 1, c + dc);
                }
                if (same_pos(a1, target) || same_pos(a2, target)) return true;
            } else if (p.type == QC_KING) {
                static const int dirs[8][2] = {
                    {-1, -1}, {-1, 0}, {-1, 1}, {0, -1},
                    {0, 1},   {1, -1}, {1, 0},  {1, 1}
                };
                for (int i = 0; i < 8; i++) {
                    if (r + dirs[i][0] == target_r && c + dirs[i][1] == target_c) {
                        return true;
                    }
                }
            } else {
                QCPos moves[128];
                int n = qc_get_pseudo_moves(g, r, c, moves, 128);
                for (int i = 0; i < n; i++) {
                    if (same_pos(moves[i], target)) return true;
                }
            }
        }
    }
    return false;
}

bool qc_is_square_attacked_by_any_opponent(const QCGame *g, int target_r, int target_c, QCColor defender) {
    for (int c = 1; c <= 4; c++) {
        QCColor opp = (QCColor)c;
        if (opp != defender && qc_is_player_active(g, opp) &&
            qc_is_square_attacked_by(g, target_r, target_c, opp)) {
            return true;
        }
    }
    return false;
}

static QCPos find_king(const QCGame *g, QCColor color) {
    for (int r = 0; r < BOARD_SIZE; r++) {
        for (int c = 0; c < BOARD_SIZE; c++) {
            if (!qc_is_valid_square(r, c)) continue;
            QCPiece p = g->grid[r][c];
            if (p.type == QC_KING && p.color == color) {
                return make_pos(r, c);
            }
        }
    }
    return make_pos(-1, -1);
}

bool qc_is_in_check(const QCGame *g, QCColor color) {
    if (!qc_is_player_active(g, color)) return false;
    QCPos k = find_king(g, color);
    if (!qc_is_valid_square(k.row, k.col)) return false;
    return qc_is_square_attacked_by_any_opponent(g, k.row, k.col, color);
}

bool qc_needs_promotion(const QCGame *g, int from_r, int from_c, int to_r, int to_c) {
    if (!qc_is_valid_square(from_r, from_c) || !qc_is_valid_square(to_r, to_c)) return false;
    QCPiece p = g->grid[from_r][from_c];
    if (p.type != QC_PAWN) return false;

    switch (p.color) {
        case QC_RED:    return (to_r == 7);
        case QC_BLUE:   return (to_r == 6);
        case QC_GREEN:  return (to_c == 6);
        case QC_YELLOW: return (to_c == 7);
        default:        return false;
    }
}

static void apply_raw_move(QCGame *g, int from_r, int from_c, int to_r, int to_c, QCPieceType promo) {
    QCPiece piece = g->grid[from_r][from_c];
    QCMoveRecord rec;
    memset(&rec, 0, sizeof(rec));

    rec.from = make_pos(from_r, from_c);
    rec.to = make_pos(to_r, to_c);
    rec.moved_piece = piece;
    rec.captured_piece = g->grid[to_r][to_c];
    rec.captured_owner_color = rec.captured_piece.color;
    rec.captured_from_eliminated_player =
        (rec.captured_piece.type != QC_EMPTY && !qc_is_player_active(g, rec.captured_piece.color));
    rec.piece_had_moved = piece.has_moved;
    rec.promotion_type = QC_EMPTY;
    rec.was_en_passant = false;
    rec.ep_captured_pos = make_pos(-1, -1);
    rec.was_castling = false;
    rec.rook_from = make_pos(-1, -1);
    rec.rook_to = make_pos(-1, -1);
    rec.prev_ep_target = g->ep_target;
    rec.prev_ep_capture_pos = g->ep_capture_pos;
    rec.prev_current_turn = g->current_turn;
    rec.prev_turn_index = g->turn_index;
    rec.prev_game_over = g->game_over;
    rec.prev_active_count = g->active_count;
    for (int i = 0; i < 4; i++) rec.prev_active_players[i] = g->active_players[i];
    for (int c = 0; c < 5; c++) {
        rec.prev_status[c] = g->status[c];
        rec.prev_bonus_score[c] = g->bonus_score[c];
    }
    snprintf(rec.prev_result_msg, sizeof(rec.prev_result_msg), "%s", g->result_msg);

    // Evaluate promotion while the pawn is still at (from_r, from_c)
    bool do_promote = (piece.type == QC_PAWN) && qc_needs_promotion(g, from_r, from_c, to_r, to_c);

    QCPos active_ep_target = g->ep_target;
    QCPos active_ep_cap_pos = g->ep_capture_pos;
    g->ep_target = make_pos(-1, -1);
    g->ep_capture_pos = make_pos(-1, -1);

    if (piece.type == QC_PAWN && same_pos(make_pos(to_r, to_c), active_ep_target) &&
        qc_is_valid_square(active_ep_cap_pos.row, active_ep_cap_pos.col)) {
        rec.was_en_passant = true;
        rec.ep_captured_pos = active_ep_cap_pos;
        rec.captured_piece = g->grid[active_ep_cap_pos.row][active_ep_cap_pos.col];
        rec.captured_owner_color = rec.captured_piece.color;
        rec.captured_from_eliminated_player =
            (rec.captured_piece.type != QC_EMPTY && !qc_is_player_active(g, rec.captured_piece.color));
        clear_square(g, active_ep_cap_pos.row, active_ep_cap_pos.col);
    }

    if (piece.type == QC_KING && (abs(from_c - to_c) == 2 || abs(from_r - to_r) == 2)) {
        int r_dir = sign_int(to_r - from_r);
        int c_dir = sign_int(to_c - from_c);
        int rook_from_r = (r_dir == 0) ? from_r : (r_dir == 1 ? 10 : 3);
        int rook_from_c = (r_dir == 0) ? (c_dir == 1 ? 10 : 3) : from_c;
        int rook_to_r = from_r + r_dir;
        int rook_to_c = from_c + c_dir;

        if (qc_is_valid_square(rook_from_r, rook_from_c) && qc_is_valid_square(rook_to_r, rook_to_c)) {
            QCPiece rook = g->grid[rook_from_r][rook_from_c];
            if (rook.type == QC_ROOK) {
                rec.was_castling = true;
                rec.rook_from = make_pos(rook_from_r, rook_from_c);
                rec.rook_to = make_pos(rook_to_r, rook_to_c);
                rec.rook_had_moved = rook.has_moved;
                clear_square(g, rook_from_r, rook_from_c);
                place_piece(g, rook_to_r, rook_to_c, rook.type, rook.color, true);
            }
        }
    }

    if (piece.type == QC_PAWN && (abs(from_r - to_r) == 2 || abs(from_c - to_c) == 2)) {
        g->ep_target = make_pos((from_r + to_r) / 2, (from_c + to_c) / 2);
        g->ep_capture_pos = make_pos(to_r, to_c);
    }

    clear_square(g, from_r, from_c);

    if (do_promote) {
        QCPieceType chosen = (promo == QC_QUEEN || promo == QC_ROOK ||
                             promo == QC_BISHOP || promo == QC_KNIGHT)
                             ? promo : QC_QUEEN;
        place_piece(g, to_r, to_c, chosen, piece.color, true);
        rec.promotion_type = chosen;
    } else {
        place_piece(g, to_r, to_c, piece.type, piece.color, true);
    }

    if (g->history_count < MAX_HISTORY) {
        g->history[g->history_count++] = rec;
    }
}

static void undo_raw_move(QCGame *g) {
    if (g->history_count <= 0) return;
    QCMoveRecord rec = g->history[--g->history_count];

    clear_square(g, rec.to.row, rec.to.col);
    place_piece(g, rec.from.row, rec.from.col, rec.moved_piece.type, rec.moved_piece.color, rec.piece_had_moved);

    if (rec.was_castling) {
        clear_square(g, rec.rook_to.row, rec.rook_to.col);
        place_piece(g, rec.rook_from.row, rec.rook_from.col, QC_ROOK, rec.moved_piece.color, rec.rook_had_moved);
    } else if (rec.was_en_passant) {
        place_piece(g, rec.ep_captured_pos.row, rec.ep_captured_pos.col,
                    rec.captured_piece.type, rec.captured_piece.color, rec.captured_piece.has_moved);
    } else if (rec.captured_piece.type != QC_EMPTY) {
        place_piece(g, rec.to.row, rec.to.col,
                    rec.captured_piece.type, rec.captured_piece.color, rec.captured_piece.has_moved);
    }

    g->ep_target = rec.prev_ep_target;
    g->ep_capture_pos = rec.prev_ep_capture_pos;
    g->current_turn = rec.prev_current_turn;
    g->turn_index = rec.prev_turn_index;
    g->game_over = rec.prev_game_over;
    g->active_count = rec.prev_active_count;
    for (int i = 0; i < 4; i++) g->active_players[i] = rec.prev_active_players[i];
    for (int c = 0; c < 5; c++) {
        g->status[c] = rec.prev_status[c];
        g->bonus_score[c] = rec.prev_bonus_score[c];
    }
    snprintf(g->result_msg, sizeof(g->result_msg), "%s", rec.prev_result_msg);
}

bool qc_is_move_legal(const QCGame *g, int from_r, int from_c, int to_r, int to_c, QCPieceType promo) {
    if (!qc_is_valid_square(from_r, from_c) || !qc_is_valid_square(to_r, to_c)) return false;
    QCPiece p = g->grid[from_r][from_c];
    if (p.type == QC_EMPTY) return false;
    if (!can_target_square(g, p.color, to_r, to_c)) return false;

    QCPos pseudo[128];
    int n = qc_get_pseudo_moves(g, from_r, from_c, pseudo, 128);
    bool found = false;
    for (int i = 0; i < n; i++) {
        if (pseudo[i].row == to_r && pseudo[i].col == to_c) {
            found = true;
            break;
        }
    }
    if (!found) return false;

    QCGame sim = *g;
    sim.history_count = MAX_HISTORY;
    apply_raw_move(&sim, from_r, from_c, to_r, to_c, promo);
    return !qc_is_in_check(&sim, p.color);
}

int qc_get_legal_moves(const QCGame *g, int row, int col, QCPos *out_moves, int max_moves) {
    QCPos pseudo[128];
    int n = qc_get_pseudo_moves(g, row, col, pseudo, 128);
    int legal = 0;
    for (int i = 0; i < n && legal < max_moves; i++) {
        if (qc_is_move_legal(g, row, col, pseudo[i].row, pseudo[i].col, QC_QUEEN)) {
            out_moves[legal++] = pseudo[i];
        }
    }
    return legal;
}

bool qc_has_any_legal_move(const QCGame *g, QCColor color) {
    QCPos buf[128];
    for (int r = 0; r < BOARD_SIZE; r++) {
        for (int c = 0; c < BOARD_SIZE; c++) {
            if (!qc_is_valid_square(r, c)) continue;
            QCPiece p = g->grid[r][c];
            if (p.type != QC_EMPTY && p.color == color) {
                if (qc_get_legal_moves(g, r, c, buf, 128) > 0) {
                    return true;
                }
            }
        }
    }
    return false;
}

static void advance_turn(QCGame *g) {
    if (g->active_count <= 0) {
        g->game_over = true;
        snprintf(g->result_msg, sizeof(g->result_msg), "GAME OVER! IT'S A DRAW!");
        return;
    }
    g->turn_index = (g->turn_index + 1) % g->active_count;
    g->current_turn = (QCColor)g->active_players[g->turn_index];
}

void qc_eliminate_player(QCGame *g, QCColor color, QCPlayerStatus reason_status, const char *reason_text) {
    if (color < QC_RED || color > QC_YELLOW) return;
    g->status[color] = reason_status;
    snprintf(g->result_msg, sizeof(g->result_msg), "%s", reason_text);

    int new_active[4];
    int new_count = 0;
    for (int i = 0; i < g->active_count; i++) {
        if (g->active_players[i] != (int)color) {
            new_active[new_count++] = g->active_players[i];
        }
    }

    g->active_count = new_count;
    for (int i = 0; i < 4; i++) {
        g->active_players[i] = (i < new_count) ? new_active[i] : 0;
    }

    if (g->active_count == 0) {
        g->game_over = true;
        snprintf(g->result_msg, sizeof(g->result_msg), "GAME OVER! IT'S A DRAW!");
        return;
    }

    g->turn_index = g->turn_index % g->active_count;
    if (g->active_count < 2) {
        g->game_over = true;
        snprintf(g->result_msg, sizeof(g->result_msg), "GAME OVER! %s WINS!",
                 qc_color_name((QCColor)g->active_players[0]));
    } else {
        g->current_turn = (QCColor)g->active_players[g->turn_index];
    }
}

void qc_evaluate_turn_state(QCGame *g) {
    g->status_msg[0] = '\0';
    if (g->game_over || g->active_count <= 0) return;

    bool found = false;
    for (int i = 0; i < g->active_count; i++) {
        if (g->active_players[i] == (int)g->current_turn) {
            g->turn_index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        g->turn_index = g->turn_index % g->active_count;
        g->current_turn = (QCColor)g->active_players[g->turn_index];
    }

    bool in_check = qc_is_in_check(g, g->current_turn);
    bool has_moves = qc_has_any_legal_move(g, g->current_turn);

    if (!has_moves && in_check) {
        QCColor victim = g->current_turn;
        int prev_idx = (g->turn_index - 1 + g->active_count) % g->active_count;
        QCColor attacker = (QCColor)g->active_players[prev_idx];
        g->bonus_score[attacker] += 25;
        char msg[160];
        snprintf(msg, sizeof(msg), "Checkmate! %s is eliminated!", qc_color_name(victim));
        qc_eliminate_player(g, victim, QC_STATUS_CHECKMATED, msg);
        if (!g->game_over) {
            qc_evaluate_turn_state(g);
        }
        return;
    }

    if (!has_moves && !in_check) {
        QCColor victim = g->current_turn;
        for (int i = 0; i < g->active_count; i++) {
            QCColor c = (QCColor)g->active_players[i];
            if (c != victim) {
                g->bonus_score[c] += 10;
            }
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "Stalemate for %s!", qc_color_name(victim));
        qc_eliminate_player(g, victim, QC_STATUS_STALEMATED, msg);
        if (!g->game_over) {
            qc_evaluate_turn_state(g);
        }
        return;
    }

    if (in_check) {
        snprintf(g->status_msg, sizeof(g->status_msg), "Check!");
    }
}

bool qc_apply_move(QCGame *g, int from_r, int from_c, int to_r, int to_c, QCPieceType promo) {
    if (g->game_over) return false;
    if (!qc_is_valid_square(from_r, from_c)) return false;
    QCPiece p = g->grid[from_r][from_c];
    if (p.type == QC_EMPTY || p.color != g->current_turn) return false;
    if (!qc_is_move_legal(g, from_r, from_c, to_r, to_c, promo)) return false;

    apply_raw_move(g, from_r, from_c, to_r, to_c, promo);
    recalculate_captures(g);
    advance_turn(g);
    qc_evaluate_turn_state(g);
    return true;
}

bool qc_undo_move(QCGame *g) {
    if (g->history_count <= 0) return false;
    undo_raw_move(g);
    recalculate_captures(g);
    qc_evaluate_turn_state(g);
    return true;
}

void qc_tick_timer(QCGame *g, int seconds) {
    if (g->game_over || g->active_count <= 0 || seconds <= 0) return;
    QCColor c = g->current_turn;
    if (g->status[c] == QC_STATUS_ACTIVE) {
        g->time_remaining[c] -= seconds;
        if (g->time_remaining[c] <= 0) {
            g->time_remaining[c] = 0;
            for (int i = 0; i < g->active_count; i++) {
                QCColor other = (QCColor)g->active_players[i];
                if (other != c) {
                    g->bonus_score[other] += 10;
                }
            }
            char msg[160];
            snprintf(msg, sizeof(msg), "TIME'S UP! %s is eliminated!", qc_color_name(c));
            qc_eliminate_player(g, c, QC_STATUS_TIME_UP, msg);
            if (!g->game_over) {
                qc_evaluate_turn_state(g);
            }
        }
    }
}

static const char *status_str(QCPlayerStatus s) {
    switch (s) {
        case QC_STATUS_ACTIVE:     return "ACTIVE";
        case QC_STATUS_CHECKMATED: return "CHECKMATED";
        case QC_STATUS_STALEMATED: return "STALEMATED";
        case QC_STATUS_TIME_UP:    return "TIME_UP";
        default:                   return "ACTIVE";
    }
}

static void json_escape(const char *src, char *dst, size_t dst_size) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 2 < dst_size; i++) {
        char ch = src[i];
        if (ch == '"' || ch == '\\') {
            dst[j++] = '\\';
            dst[j++] = ch;
        } else if (ch == '\n') {
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else {
            dst[j++] = ch;
        }
    }
    dst[j] = '\0';
}

int qc_export_state_json(const QCGame *g, char *buf, size_t buf_size) {
    char esc_result[320], esc_status[320];
    json_escape(g->result_msg, esc_result, sizeof(esc_result));
    json_escape(g->status_msg, esc_status, sizeof(esc_status));

    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, buf_size - pos,
        "{\"currentTurn\":\"%s\",\"turnIndex\":%d,\"gameOver\":%s,"
        "\"statusMsg\":\"%s\",\"resultMsg\":\"%s\",\"historyCount\":%d,"
        "\"activePlayers\":[",
        qc_color_name(g->current_turn),
        g->turn_index,
        g->game_over ? "true" : "false",
        esc_status,
        esc_result,
        g->history_count);

    for (int i = 0; i < g->active_count && pos < buf_size - 64; i++) {
        pos += (size_t)snprintf(buf + pos, buf_size - pos, "%s\"%s\"",
                                (i > 0 ? "," : ""),
                                qc_color_name((QCColor)g->active_players[i]));
    }
    pos += (size_t)snprintf(buf + pos, buf_size - pos, "],\"scores\":{");

    for (int c = 1; c <= 4 && pos < buf_size - 256; c++) {
        QCColor col = (QCColor)c;
        pos += (size_t)snprintf(buf + pos, buf_size - pos,
            "%s\"%s\":{\"capture\":%d,\"bonus\":%d,\"total\":%d,\"time\":%d,\"status\":\"%s\",\"captures\":[",
            (c > 1 ? "," : ""),
            qc_color_name(col),
            g->capture_score[c],
            g->bonus_score[c],
            qc_total_score(g, col),
            g->time_remaining[c],
            status_str(g->status[c]));

        for (int k = 0; k < g->captured_log_count[c] && pos < buf_size - 128; k++) {
            QCPiece cp = g->captured_log[c][k];
            pos += (size_t)snprintf(buf + pos, buf_size - pos,
                "%s{\"type\":\"%c\",\"color\":\"%s\"}",
                (k > 0 ? "," : ""),
                qc_piece_symbol(cp.type),
                qc_color_name(cp.color));
        }
        pos += (size_t)snprintf(buf + pos, buf_size - pos, "]}");
    }

    pos += (size_t)snprintf(buf + pos, buf_size - pos, "},\"board\":[");

    for (int r = 0; r < BOARD_SIZE && pos < buf_size - 256; r++) {
        pos += (size_t)snprintf(buf + pos, buf_size - pos, "%s[", (r > 0 ? "," : ""));
        for (int c = 0; c < BOARD_SIZE && pos < buf_size - 128; c++) {
            bool cutout = qc_is_corner_cutout(r, c);
            QCPiece p = g->grid[r][c];
            if (cutout) {
                pos += (size_t)snprintf(buf + pos, buf_size - pos,
                    "%s{\"cutout\":true,\"piece\":null}", (c > 0 ? "," : ""));
            } else if (p.type == QC_EMPTY) {
                pos += (size_t)snprintf(buf + pos, buf_size - pos,
                    "%s{\"cutout\":false,\"piece\":null}", (c > 0 ? "," : ""));
            } else {
                pos += (size_t)snprintf(buf + pos, buf_size - pos,
                    "%s{\"cutout\":false,\"piece\":{\"type\":\"%c\",\"color\":\"%s\",\"moved\":%s}}",
                    (c > 0 ? "," : ""),
                    qc_piece_symbol(p.type),
                    qc_color_name(p.color),
                    p.has_moved ? "true" : "false");
            }
        }
        pos += (size_t)snprintf(buf + pos, buf_size - pos, "]");
    }

    pos += (size_t)snprintf(buf + pos, buf_size - pos, "]}");
    return (int)pos;
}

void qc_rooms_init(QCRoomManager *mgr) {
    if (!mgr) return;
    memset(mgr, 0, sizeof(*mgr));
}

int qc_rooms_count_active(const QCRoomManager *mgr) {
    if (!mgr) return 0;
    int count = 0;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (mgr->rooms[i].active) {
            count++;
        }
    }
    return count;
}

int qc_rooms_find_by_code(const QCRoomManager *mgr, const char *code) {
    if (!mgr || !code || code[0] == '\0') return -1;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (mgr->rooms[i].active && strncmp(mgr->rooms[i].code, code, ROOM_CODE_LEN - 1) == 0) {
            return i;
        }
    }
    return -1;
}

int qc_rooms_create(QCRoomManager *mgr, const char *code) {
    if (!mgr || !code || code[0] == '\0') return -1;
    if (qc_rooms_find_by_code(mgr, code) >= 0) return -2; // duplicate code
    if (qc_rooms_count_active(mgr) >= MAX_ROOMS) return -3; // max 4 rooms reached

    for (int i = 0; i < MAX_ROOMS; i++) {
        if (!mgr->rooms[i].active) {
            mgr->rooms[i].active = true;
            snprintf(mgr->rooms[i].code, ROOM_CODE_LEN, "%s", code);
            qc_init_game(&mgr->rooms[i].game);
            return i;
        }
    }
    return -3;
}

bool qc_rooms_close(QCRoomManager *mgr, const char *code) {
    int idx = qc_rooms_find_by_code(mgr, code);
    if (idx < 0) return false;
    memset(&mgr->rooms[idx], 0, sizeof(QCRoom));
    return true;
}

QCGame *qc_rooms_get_game(QCRoomManager *mgr, const char *code) {
    int idx = qc_rooms_find_by_code(mgr, code);
    if (idx < 0) return NULL;
    return &mgr->rooms[idx].game;
}

int qc_rooms_export_list_json(const QCRoomManager *mgr, char *buf, size_t buf_size) {
    size_t pos = 0;
    pos += (size_t)snprintf(buf + pos, buf_size - pos,
        "{\"maxRooms\":%d,\"activeRooms\":%d,\"rooms\":[",
        MAX_ROOMS, qc_rooms_count_active(mgr));

    bool first = true;
    for (int i = 0; i < MAX_ROOMS && pos < buf_size - 256; i++) {
        if (!mgr->rooms[i].active) continue;
        const QCGame *g = &mgr->rooms[i].game;
        pos += (size_t)snprintf(buf + pos, buf_size - pos,
            "%s{\"slot\":%d,\"code\":\"%s\",\"currentTurn\":\"%s\",\"gameOver\":%s,\"historyCount\":%d}",
            first ? "" : ",",
            i,
            mgr->rooms[i].code,
            qc_color_name(g->current_turn),
            g->game_over ? "true" : "false",
            g->history_count);
        first = false;
    }

    pos += (size_t)snprintf(buf + pos, buf_size - pos, "]}");
    return (int)pos;
}
