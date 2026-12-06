#ifndef QUADCHESS_H
#define QUADCHESS_H

#include <stdbool.h>
#include <stddef.h>

#define BOARD_SIZE 14
#define MAX_HISTORY 2048
#define INITIAL_TIME_SECONDS 300

#define MAX_ROOMS 4
#define ROOM_CODE_LEN 8

typedef enum {
    QC_NONE = 0,
    QC_RED = 1,
    QC_GREEN = 2,
    QC_BLUE = 3,
    QC_YELLOW = 4
} QCColor;

typedef enum {
    QC_EMPTY = 0,
    QC_PAWN = 1,
    QC_KNIGHT = 2,
    QC_BISHOP = 3,
    QC_ROOK = 4,
    QC_QUEEN = 5,
    QC_KING = 6
} QCPieceType;

typedef enum {
    QC_STATUS_ACTIVE = 0,
    QC_STATUS_CHECKMATED = 1,
    QC_STATUS_STALEMATED = 2,
    QC_STATUS_TIME_UP = 3
} QCPlayerStatus;

typedef struct {
    int row;
    int col;
} QCPos;

typedef struct {
    QCPieceType type;
    QCColor color;
    bool has_moved;
} QCPiece;

typedef struct {
    QCPos from;
    QCPos to;
    QCPiece moved_piece;
    QCPiece captured_piece;
    QCColor captured_owner_color;
    bool captured_from_eliminated_player;
    bool piece_had_moved;
    QCPieceType promotion_type;
    bool was_en_passant;
    QCPos ep_captured_pos;
    bool was_castling;
    QCPos rook_from;
    QCPos rook_to;
    bool rook_had_moved;
    QCPos prev_ep_target;
    QCPos prev_ep_capture_pos;
    QCColor prev_current_turn;
    int prev_turn_index;
    bool prev_game_over;
    QCPlayerStatus prev_status[5];
    int prev_bonus_score[5];
    int prev_active_players[4];
    int prev_active_count;
    char prev_result_msg[160];
} QCMoveRecord;

typedef struct {
    QCPiece grid[BOARD_SIZE][BOARD_SIZE];
    QCColor player_order[4];
    int active_players[4];
    int active_count;
    int turn_index;
    QCColor current_turn;

    QCPos ep_target;
    QCPos ep_capture_pos;

    int capture_score[5];
    int bonus_score[5];
    int time_remaining[5];
    QCPlayerStatus status[5];

    QCPiece captured_log[5][MAX_HISTORY];
    int captured_log_count[5];

    bool game_over;
    char result_msg[160];
    char status_msg[160];

    QCMoveRecord history[MAX_HISTORY];
    int history_count;
} QCGame;

void qc_init_game(QCGame *g);
bool qc_is_valid_square(int row, int col);
bool qc_is_corner_cutout(int row, int col);
bool qc_is_player_active(const QCGame *g, QCColor color);

int qc_get_pseudo_moves(const QCGame *g, int row, int col, QCPos *out_moves, int max_moves);
int qc_get_legal_moves(const QCGame *g, int row, int col, QCPos *out_moves, int max_moves);
bool qc_is_move_legal(const QCGame *g, int from_r, int from_c, int to_r, int to_c, QCPieceType promo);

bool qc_is_square_attacked_by(const QCGame *g, int target_r, int target_c, QCColor attacker);
bool qc_is_square_attacked_by_any_opponent(const QCGame *g, int target_r, int target_c, QCColor defender);
bool qc_is_in_check(const QCGame *g, QCColor color);
bool qc_has_any_legal_move(const QCGame *g, QCColor color);

bool qc_needs_promotion(const QCGame *g, int from_r, int from_c, int to_r, int to_c);
bool qc_apply_move(QCGame *g, int from_r, int from_c, int to_r, int to_c, QCPieceType promo);
bool qc_undo_move(QCGame *g);
void qc_tick_timer(QCGame *g, int seconds);
void qc_eliminate_player(QCGame *g, QCColor color, QCPlayerStatus reason_status, const char *reason_text);
void qc_evaluate_turn_state(QCGame *g);

int qc_piece_value(QCPieceType type);
int qc_total_score(const QCGame *g, QCColor color);
const char *qc_color_name(QCColor color);
char qc_piece_symbol(QCPieceType type);
int qc_export_state_json(const QCGame *g, char *buf, size_t buf_size);


typedef struct {
    bool active;
    char code[ROOM_CODE_LEN];
    QCGame game;
} QCRoom;

typedef struct {
    QCRoom rooms[MAX_ROOMS];
} QCRoomManager;

void qc_rooms_init(QCRoomManager *mgr);
int qc_rooms_count_active(const QCRoomManager *mgr);
int qc_rooms_find_by_code(const QCRoomManager *mgr, const char *code);
int qc_rooms_create(QCRoomManager *mgr, const char *code);
bool qc_rooms_close(QCRoomManager *mgr, const char *code);
QCGame *qc_rooms_get_game(QCRoomManager *mgr, const char *code);
int qc_rooms_export_list_json(const QCRoomManager *mgr, char *buf, size_t buf_size);

#endif


