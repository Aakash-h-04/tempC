import asyncio
import ctypes
import json
import os
import platform
import secrets
import string
import subprocess
import time
from typing import Dict, Optional, Set
from aiohttp import web, WSMsgType

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
MAX_ROOMS = 4
MAX_PLAYERS_PER_ROOM = 4
SEAT_ORDER = ["BLUE", "YELLOW", "RED", "GREEN"]
PROMO_MAP = {"QUEEN": 5, "ROOK": 4, "BISHOP": 3, "KNIGHT": 2}


# ---------------------------------------------------------------------------
# C Engine (ctypes) Setup
# ---------------------------------------------------------------------------
def ensure_shared_lib() -> str:
    ext = "dylib" if platform.system() == "Darwin" else "so"
    lib_path = os.path.join(BASE_DIR, f"libquadchess.{ext}")
    if not os.path.exists(lib_path):
        subprocess.run(["make", f"libquadchess.{ext}"], cwd=BASE_DIR, check=True)
    return lib_path


class QCPos(ctypes.Structure):
    _fields_ = [("row", ctypes.c_int), ("col", ctypes.c_int)]


lib = ctypes.CDLL(ensure_shared_lib())
lib.qc_init_game.argtypes = [ctypes.c_void_p]
lib.qc_init_game.restype = None
lib.qc_get_legal_moves.argtypes = [
    ctypes.c_void_p,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.POINTER(QCPos),
    ctypes.c_int,
]
lib.qc_get_legal_moves.restype = ctypes.c_int
lib.qc_needs_promotion.argtypes = [
    ctypes.c_void_p,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
]
lib.qc_needs_promotion.restype = ctypes.c_bool
lib.qc_apply_move.argtypes = [
    ctypes.c_void_p,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
]
lib.qc_apply_move.restype = ctypes.c_bool
lib.qc_undo_move.argtypes = [ctypes.c_void_p]
lib.qc_undo_move.restype = ctypes.c_bool
lib.qc_tick_timer.argtypes = [ctypes.c_void_p, ctypes.c_int]
lib.qc_tick_timer.restype = None
lib.qc_export_state_json.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
lib.qc_export_state_json.restype = ctypes.c_int


# ---------------------------------------------------------------------------
# Room & Session Management
# ---------------------------------------------------------------------------
class RoomSession:
    def __init__(self, code: str):
        self.code = code
        self.game_buf = ctypes.create_string_buffer(1024 * 1024)
        self.json_buf = ctypes.create_string_buffer(512 * 1024)
        self.clients: Set[web.WebSocketResponse] = set()
        self.seats: Dict[str, web.WebSocketResponse] = {}
        self.started: bool = False
        self.last_tick: float = time.monotonic()
        lib.qc_init_game(self.game_buf)

    @property
    def player_count(self) -> int:
        return len(self.clients)

    def assign_seat(self, ws: web.WebSocketResponse, preferred: Optional[str] = None) -> Optional[str]:
        if preferred in SEAT_ORDER and preferred not in self.seats:
            self.seats[preferred] = ws
            return preferred
        for seat in SEAT_ORDER:
            if seat not in self.seats:
                self.seats[seat] = ws
                return seat
        return None

    def seat_for_client(self, ws: web.WebSocketResponse) -> Optional[str]:
        for seat, owner in self.seats.items():
            if owner is ws:
                return seat
        return None

    def add_player(self, ws: web.WebSocketResponse, preferred_seat: Optional[str] = None) -> tuple[bool, str]:
        if self.player_count >= MAX_PLAYERS_PER_ROOM:
            return False, f"Room {self.code} already has 4 players."
        seat = self.assign_seat(ws, preferred_seat)
        if seat is None:
            return False, f"No seats available in room {self.code}."
        self.clients.add(ws)
        if self.player_count == MAX_PLAYERS_PER_ROOM and not self.started:
            self.started = True
            self.last_tick = time.monotonic()
        return True, seat

    def remove_client(self, ws: web.WebSocketResponse) -> Optional[str]:
        self.clients.discard(ws)
        removed_seat = None
        for seat, owner in list(self.seats.items()):
            if owner is ws:
                removed_seat = seat
                del self.seats[seat]
        return removed_seat

    def state_dict(self) -> dict:
        lib.qc_export_state_json(self.game_buf, self.json_buf, ctypes.sizeof(self.json_buf))
        st = json.loads(self.json_buf.value.decode("utf-8"))
        st["roomCode"] = self.code
        st["connectedPlayers"] = self.player_count
        st["maxPlayers"] = MAX_PLAYERS_PER_ROOM
        st["gameStarted"] = self.started
        st["occupiedSeats"] = {seat: (seat in self.seats) for seat in SEAT_ORDER}
        return st

    def legal_moves(self, row: int, col: int) -> list[dict]:
        buf = (QCPos * 128)()
        n = lib.qc_get_legal_moves(self.game_buf, row, col, buf, 128)
        return [{"row": buf[i].row, "col": buf[i].col} for i in range(n)]

    def needs_promotion(self, fr: int, fc: int, tr: int, tc: int) -> bool:
        return bool(lib.qc_needs_promotion(self.game_buf, fr, fc, tr, tc))

    def apply_move(self, fr: int, fc: int, tr: int, tc: int, promo: str) -> bool:
        return bool(lib.qc_apply_move(self.game_buf, fr, fc, tr, tc, PROMO_MAP.get(promo.upper(), 5)))

    def undo(self) -> bool:
        return bool(lib.qc_undo_move(self.game_buf))

    def reset(self):
        lib.qc_init_game(self.game_buf)
        self.last_tick = time.monotonic()

    def tick_if_elapsed(self) -> bool:
        if not self.started or self.player_count < MAX_PLAYERS_PER_ROOM:
            self.last_tick = time.monotonic()
            return False
        now = time.monotonic()
        elapsed = int(now - self.last_tick)
        if elapsed >= 1:
            self.last_tick += elapsed
            st = self.state_dict()
            if not st.get("gameOver"):
                lib.qc_tick_timer(self.game_buf, elapsed)
            return True
        return False

    async def broadcast(self, payload: dict):
        if not self.clients:
            return
        raw = json.dumps(payload)
        dead = []
        for ws in list(self.clients):
            if ws.closed:
                dead.append(ws)
                continue
            try:
                await ws.send_str(raw)
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.remove_client(ws)


rooms: Dict[str, RoomSession] = {}
state_lock = asyncio.Lock()


def generate_unique_code() -> str:
    alphabet = string.ascii_uppercase + string.digits
    while True:
        code = "".join(secrets.choice(alphabet) for _ in range(6))
        if code not in rooms:
            return code


def rooms_summary() -> dict:
    return {
        "maxRooms": MAX_ROOMS,
        "activeRooms": len(rooms),
        "rooms": [
            {
                "code": r.code,
                "players": r.player_count,
                "maxPlayers": MAX_PLAYERS_PER_ROOM,
                "started": r.started,
                "occupiedSeats": list(r.seats.keys()),
                "currentTurn": r.state_dict().get("currentTurn"),
            }
            for r in rooms.values()
        ],
    }


# ---------------------------------------------------------------------------
# Browser Client UI (Full-Duplex WebSocket Sync)
# ---------------------------------------------------------------------------
CLIENT_HTML = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8" />
<meta name="viewport" content="width=device-width, initial-scale=1.0" />
<title>QuadChess Live — 4-Player Rooms</title>
<style>
  * { box-sizing: border-box; font-family: system-ui, -apple-system, sans-serif; }
  body { margin: 0; background: #141416; color: #f4f4f5; min-height: 100vh; display: flex; flex-direction: column; }
  header, footer { background: #222227; padding: 12px 24px; display: flex; align-items: center; justify-content: space-between; gap: 12px; flex-wrap: wrap; }
  .lobby { padding: 14px 24px; background: #1c1c21; border-bottom: 1px solid #2e2e36; display: flex; flex-wrap: wrap; gap: 10px; align-items: center; }
  input, select, button { padding: 8px 12px; border-radius: 6px; border: 1px solid #444; background: #2b2b33; color: #fff; font-size: 14px; }
  button { cursor: pointer; font-weight: 600; }
  button:hover { background: #3b3b46; }
  .main { flex: 1; display: grid; grid-template-columns: 270px 1fr 270px; gap: 16px; padding: 16px; align-items: start; }
  .card { background: #222227; border: 2px solid #444; border-radius: 8px; padding: 12px; margin-bottom: 12px; }
  .board-wrap { display: flex; flex-direction: column; align-items: center; justify-content: center; min-height: 540px; }
  .waiting-banner { background: #2b2618; border: 1px solid #eab308; color: #fde047; padding: 14px 20px; border-radius: 8px; font-weight: 700; margin-bottom: 12px; text-align: center; }
  #status { color: #93c5fd; font-weight: 600; }
  #err { color: #f87171; font-weight: 700; }
</style>
</head>
<body>
  <header>
    <div>
      <strong style="font-size:20px;">QuadChess Live</strong>
      <span id="room-info" style="margin-left:14px;color:#a1a1aa;">No room joined</span>
    </div>
    <div id="turn-info" style="font-size:18px;font-weight:800;"></div>
    <div style="display:flex;gap:14px;align-items:center;">
      <span id="status">Connecting...</span>
      <span id="err"></span>
    </div>
  </header>

  <div class="lobby">
    <button onclick="createRoom()">Create Room</button>
    <input id="code-input" placeholder="Enter Code" maxlength="7" style="width:130px;text-transform:uppercase;" />
    <select id="seat-select">
      <option value="">Any Open Seat</option>
      <option value="BLUE">BLUE</option>
      <option value="YELLOW">YELLOW</option>
      <option value="RED">RED</option>
      <option value="GREEN">GREEN</option>
    </select>
    <button onclick="joinRoom()">Join Room</button>
    <button onclick="listRooms()">Refresh Rooms</button>
    <span id="rooms-list" style="color:#d4d4d8;font-size:13px;"></span>
  </div>

  <div class="main">
    <div>
      <div id="card-BLUE" class="card" style="border-color:#60a5fa;"></div>
      <div id="card-YELLOW" class="card" style="border-color:#facc15;"></div>
    </div>
    <div class="board-wrap">
      <div id="waiting-box" class="waiting-banner" style="display:none;"></div>
      <div id="board-container"></div>
    </div>
    <div>
      <div id="card-RED" class="card" style="border-color:#f87171;"></div>
      <div id="card-GREEN" class="card" style="border-color:#4ade80;"></div>
      <div class="card">
        <div style="font-weight:700;margin-bottom:8px;">Room Controls</div>
        <button onclick="sendAct({action:'undo'})">Undo</button>
        <button onclick="sendAct({action:'reset'})">Reset</button>
        <button onclick="sendAct({action:'close_room'})">Close Room</button>
      </div>
    </div>
  </div>

<script>
const COLORS = { RED: "#f87171", BLUE: "#60a5fa", GREEN: "#4ade80", YELLOW: "#facc15" };
const GLYPHS = { K: "♔", Q: "♕", R: "♖", B: "♗", N: "♘", P: "♙" };
const wsProto = location.protocol === "https:" ? "wss:" : "ws:";
let ws = null;

let currentRoom = null;
let mySeat = null;
let gameState = null;
let selected = null;
let legalMoves = [];

function setError(msg) {
  document.getElementById("err").textContent = msg || "";
}

function setStatus(msg) {
  document.getElementById("status").textContent = msg || "";
}

function sendAct(obj) {
  if (!ws || ws.readyState !== WebSocket.OPEN) {
    setError("WebSocket not connected.");
    return;
  }
  if (currentRoom && !obj.roomCode) {
    obj.roomCode = currentRoom;
  }
  ws.send(JSON.stringify(obj));
}

function createRoom() {
  const code = document.getElementById("code-input").value.trim().toUpperCase();
  const seat = document.getElementById("seat-select").value || null;
  setError("");
  sendAct({ action: "create_room", code, seat });
}

function joinRoom() {
  const code = document.getElementById("code-input").value.trim().toUpperCase();
  const seat = document.getElementById("seat-select").value || null;
  setError("");
  if (!code) {
    setError("Please enter a room code to join.");
    return;
  }
  sendAct({ action: "join_room", code, seat });
}

function listRooms() {
  sendAct({ action: "list_rooms" });
}

function fmtTime(sec) {
  const s = Math.max(0, sec | 0);
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}

function renderAll() {
  const waitBox = document.getElementById("waiting-box");
  if (!gameState) {
    document.getElementById("room-info").textContent = "No room joined";
    document.getElementById("turn-info").textContent = "";
    waitBox.style.display = "none";
    document.getElementById("board-container").innerHTML =
      '<div style="color:#a1a1aa;font-size:15px;">Create a room or enter a 4-player room code above to join.</div>';
    return;
  }

  document.getElementById("room-info").textContent =
    `Room: ${gameState.roomCode} | Seat: ${mySeat || "Spectator"} | Players: ${gameState.connectedPlayers}/${gameState.maxPlayers}`;

  const tEl = document.getElementById("turn-info");
  if (!gameState.gameStarted) {
    tEl.textContent = `WAITING (${gameState.connectedPlayers}/4 PLAYERS)`;
    tEl.style.color = "#fde047";
    waitBox.style.display = "block";
    waitBox.textContent =
      `Game will start once all 4 players join room ${gameState.roomCode} (${gameState.connectedPlayers}/4 joined).`;
  } else {
    waitBox.style.display = "none";
    tEl.textContent = gameState.gameOver ? "GAME OVER" : `${gameState.currentTurn}'S TURN`;
    tEl.style.color = COLORS[gameState.currentTurn] || "#fff";
  }

  for (const col of ["BLUE", "YELLOW", "RED", "GREEN"]) {
    const info = gameState.scores[col];
    const seated = gameState.occupiedSeats && gameState.occupiedSeats[col];
    document.getElementById("card-" + col).innerHTML = `
      <div style="font-weight:800;color:${COLORS[col]};">${col} ${seated ? "(Joined)" : "(Open)"} — ${info.total} pts</div>
      <div style="font-family:monospace;">Time: ${info.status === "ACTIVE" ? fmtTime(info.time) : info.status}</div>
      <div style="font-size:12px;color:#d4d4d8;">Captures: ${info.captures.length ? info.captures.map(x => x.color[0] + ":" + x.type).join(", ") : "None"}</div>
    `;
  }

  const tile = 44;
  let svg = `<svg width="${tile*14}" height="${tile*14}" viewBox="0 0 ${tile*14} ${tile*14}" style="user-select:none;">`;
  for (let r = 0; r < 14; r++) {
    for (let c = 0; c < 14; c++) {
      const cell = gameState.board[r][c];
      if (cell.cutout) continue;
      const x = c * tile, y = r * tile;
      const fill = (r + c) % 2 === 0 ? "#7c8082" : "#c8cbce";
      const isSel = selected && selected.r === r && selected.c === c;
      const isLeg = legalMoves.some(m => m.row === r && m.col === c);
      const stroke = isSel ? "#ec4899" : (isLeg ? "#f59e0b" : "#3f3f46");
      const sw = (isSel || isLeg) ? 3 : 1;
      svg += `<rect x="${x}" y="${y}" width="${tile}" height="${tile}" fill="${fill}" stroke="${stroke}" stroke-width="${sw}" onclick="onSqClick(${r},${c})" style="cursor:pointer;"/>`;
      if (cell.piece) {
        svg += `<text x="${x + tile/2}" y="${y + tile*0.72}" text-anchor="middle" font-size="28" font-weight="900" fill="${COLORS[cell.piece.color]}" stroke="#111" stroke-width="1" pointer-events="none">${GLYPHS[cell.piece.type] || cell.piece.type}</text>`;
      } else if (isLeg) {
        svg += `<circle cx="${x + tile/2}" cy="${y + tile/2}" r="6" fill="#f59e0b" pointer-events="none"/>`;
      }
    }
  }
  svg += `</svg>`;
  document.getElementById("board-container").innerHTML = svg;
}

window.onSqClick = function(r, c) {
  if (!gameState || !gameState.gameStarted || gameState.gameOver) {
    if (gameState && !gameState.gameStarted) {
      setError("Wait for all 4 players to join before making moves.");
    }
    return;
  }
  const cell = gameState.board[r][c];
  if (cell.cutout) return;

  if (selected && legalMoves.some(m => m.row === r && m.col === c)) {
    const payload = { action: "move", fromRow: selected.r, fromCol: selected.c, toRow: r, toCol: c };
    selected = null;
    legalMoves = [];
    sendAct(payload);
    return;
  }

  if (cell.piece && cell.piece.color === gameState.currentTurn) {
    if (mySeat && mySeat !== gameState.currentTurn) {
      setError(`It is ${gameState.currentTurn}'s turn; your seat is ${mySeat}.`);
      return;
    }
    selected = { r, c };
    sendAct({ action: "legal_moves", row: r, col: c });
  } else {
    selected = null;
    legalMoves = [];
    renderAll();
  }
};

function connectWS() {
  ws = new WebSocket(`${wsProto}//${location.host}/ws`);
  ws.onopen = () => {
    setStatus("Connected");
    setError("");
    listRooms();
  };
  ws.onclose = () => {
    setStatus("Disconnected — reconnecting...");
    setTimeout(connectWS, 1500);
  };
  ws.onmessage = (ev) => {
    const msg = JSON.parse(ev.data);
    if (msg.error) {
      setError(msg.error);
      return;
    }
    setError("");

    if (msg.rooms) {
      document.getElementById("rooms-list").textContent =
        `Rooms (${msg.activeRooms}/${msg.maxRooms}): ` +
        (msg.rooms.length
          ? msg.rooms.map(r => `${r.code} [${r.players}/4${r.started ? " LIVE" : " WAIT"}]`).join("  ")
          : "None");
    }

    if (msg.type === "room_joined") {
      currentRoom = msg.roomCode;
      mySeat = msg.seat;
      gameState = msg.state;
      document.getElementById("code-input").value = msg.roomCode;
      selected = null;
      legalMoves = [];
      renderAll();
      listRooms();
    } else if (msg.type === "legal_moves") {
      legalMoves = msg.moves || [];
      renderAll();
    } else if (msg.type === "promotion_required") {
      const choice = (prompt("Promote to (QUEEN, ROOK, BISHOP, KNIGHT):", "QUEEN") || "QUEEN").toUpperCase();
      sendAct({
        action: "move",
        fromRow: msg.fromRow,
        fromCol: msg.fromCol,
        toRow: msg.toRow,
        toCol: msg.toCol,
        promotion: choice,
      });
    } else if (msg.state) {
      gameState = msg.state;
      renderAll();
    } else if (msg.type === "room_closed") {
      currentRoom = null;
      mySeat = null;
      gameState = null;
      selected = null;
      legalMoves = [];
      renderAll();
      listRooms();
    }
  };
}

renderAll();
connectWS();
</script>
</body>
</html>
"""


# ---------------------------------------------------------------------------
# HTTP & WebSocket Handlers
# ---------------------------------------------------------------------------
async def http_index(request: web.Request) -> web.Response:
    return web.Response(text=CLIENT_HTML, content_type="text/html")


async def ws_endpoint(request: web.Request) -> web.WebSocketResponse:
    ws = web.WebSocketResponse()
    await ws.prepare(request)

    joined_code: Optional[str] = None

    try:
        async for msg in ws:
            if msg.type != WSMsgType.TEXT:
                continue

            try:
                req = json.loads(msg.data)
            except json.JSONDecodeError:
                await ws.send_json({"type": "error", "error": "Invalid JSON message."})
                continue

            action = req.get("action", "")

            async with state_lock:
                if action == "list_rooms":
                    await ws.send_json({"type": "rooms_list", **rooms_summary()})

                elif action == "create_room":
                    if len(rooms) >= MAX_ROOMS:
                        await ws.send_json({
                            "type": "error",
                            "error": f"Maximum of {MAX_ROOMS} concurrent rooms reached.",
                            **rooms_summary(),
                        })
                        continue

                    requested = str(req.get("code", "")).strip().upper()
                    code = requested if requested else generate_unique_code()
                    if len(code) < 3 or len(code) > 7:
                        await ws.send_json({"type": "error", "error": "Room code must be 3-7 characters."})
                        continue
                    if code in rooms:
                        await ws.send_json({"type": "error", "error": f"Room {code} already exists."})
                        continue

                    session = RoomSession(code)
                    ok, seat_or_err = session.add_player(ws, req.get("seat"))
                    if not ok:
                        await ws.send_json({"type": "error", "error": seat_or_err})
                        continue

                    rooms[code] = session
                    joined_code = code

                    await ws.send_json({
                        "type": "room_joined",
                        "roomCode": code,
                        "seat": seat_or_err,
                        "state": session.state_dict(),
                        **rooms_summary(),
                    })

                elif action == "join_room":
                    code = str(req.get("code", "")).strip().upper()
                    session = rooms.get(code)
                    if session is None:
                        await ws.send_json({"type": "error", "error": f"Room {code} not found.", **rooms_summary()})
                        continue

                    # If already in this room, return current state cleanly
                    existing_seat = session.seat_for_client(ws)
                    if existing_seat is not None:
                        joined_code = code
                        await ws.send_json({
                            "type": "room_joined",
                            "roomCode": code,
                            "seat": existing_seat,
                            "state": session.state_dict(),
                            **rooms_summary(),
                        })
                        continue

                    ok, seat_or_err = session.add_player(ws, req.get("seat"))
                    if not ok:
                        await ws.send_json({"type": "error", "error": seat_or_err})
                        continue

                    joined_code = code
                    await ws.send_json({
                        "type": "room_joined",
                        "roomCode": code,
                        "seat": seat_or_err,
                        "state": session.state_dict(),
                        **rooms_summary(),
                    })
                    await session.broadcast({"type": "state_update", "state": session.state_dict()})

                elif action == "legal_moves":
                    code = str(req.get("roomCode", joined_code or "")).strip().upper()
                    session = rooms.get(code)
                    if not session or not session.started:
                        await ws.send_json({"type": "legal_moves", "roomCode": code, "moves": []})
                        continue
                    try:
                        r = int(req.get("row", -1))
                        c = int(req.get("col", -1))
                    except (TypeError, ValueError):
                        await ws.send_json({"type": "error", "error": "Invalid square coordinates."})
                        continue
                    await ws.send_json({
                        "type": "legal_moves",
                        "roomCode": code,
                        "moves": session.legal_moves(r, c),
                    })

                elif action == "move":
                    code = str(req.get("roomCode", joined_code or "")).strip().upper()
                    session = rooms.get(code)
                    if session is None:
                        await ws.send_json({"type": "error", "error": "Not in an active room."})
                        continue
                    if not session.started or session.player_count < MAX_PLAYERS_PER_ROOM:
                        await ws.send_json({
                            "type": "error",
                            "error": f"Cannot move until all 4 players join ({session.player_count}/4).",
                        })
                        continue

                    try:
                        fr = int(req["fromRow"])
                        fc = int(req["fromCol"])
                        tr = int(req["toRow"])
                        tc = int(req["toCol"])
                    except (KeyError, TypeError, ValueError):
                        await ws.send_json({"type": "error", "error": "Invalid move coordinates."})
                        continue

                    if not (0 <= fr < 14 and 0 <= fc < 14 and 0 <= tr < 14 and 0 <= tc < 14):
                        await ws.send_json({"type": "error", "error": "Move coordinates out of bounds."})
                        continue

                    promo = str(req.get("promotion", "QUEEN")).upper()
                    st_before = session.state_dict()
                    piece = st_before["board"][fr][fc].get("piece") or {}
                    seat = session.seat_for_client(ws)

                    if seat and piece.get("color") != seat:
                        await ws.send_json({
                            "type": "error",
                            "error": f"You are seated as {seat}; cannot move {piece.get('color')}.",
                        })
                        continue

                    if piece.get("color") != st_before.get("currentTurn"):
                        await ws.send_json({
                            "type": "error",
                            "error": f"It is {st_before.get('currentTurn')}'s turn.",
                        })
                        continue

                    promo_needed = session.needs_promotion(fr, fc, tr, tc)
                    if promo_needed and "promotion" not in req:
                        await ws.send_json({
                            "type": "promotion_required",
                            "roomCode": code,
                            "fromRow": fr,
                            "fromCol": fc,
                            "toRow": tr,
                            "toCol": tc,
                            "choices": ["QUEEN", "ROOK", "BISHOP", "KNIGHT"],
                        })
                        continue

                    if not session.apply_move(fr, fc, tr, tc, promo):
                        await ws.send_json({"type": "error", "error": "Illegal move rejected by C engine."})
                        continue

                    await session.broadcast({
                        "type": "state_update",
                        "lastMove": {
                            "bySeat": seat or piece.get("color"),
                            "fromRow": fr,
                            "fromCol": fc,
                            "toRow": tr,
                            "toCol": tc,
                            "promotion": promo if promo_needed else None,
                        },
                        "state": session.state_dict(),
                    })

                elif action == "undo":
                    code = str(req.get("roomCode", joined_code or "")).strip().upper()
                    session = rooms.get(code)
                    if session and session.started and session.undo():
                        await session.broadcast({"type": "state_update", "state": session.state_dict()})

                elif action == "reset":
                    code = str(req.get("roomCode", joined_code or "")).strip().upper()
                    session = rooms.get(code)
                    if session and session.started:
                        session.reset()
                        await session.broadcast({"type": "state_update", "state": session.state_dict()})

                elif action == "close_room":
                    code = str(req.get("roomCode", joined_code or "")).strip().upper()
                    session = rooms.pop(code, None)
                    if session:
                        await session.broadcast({"type": "room_closed", "roomCode": code})
                        if joined_code == code:
                            joined_code = None
                    await ws.send_json({"type": "rooms_list", **rooms_summary()})

    finally:
        async with state_lock:
            if joined_code and joined_code in rooms:
                session = rooms[joined_code]
                left_seat = session.remove_client(ws)
                if session.player_count == 0:
                    del rooms[joined_code]
                else:
                    await session.broadcast({
                        "type": "player_left",
                        "seat": left_seat,
                        "state": session.state_dict(),
                    })

    return ws


async def room_clock_loop():
    while True:
        await asyncio.sleep(0.25)
        try:
            async with state_lock:
                for session in list(rooms.values()):
                    if session.tick_if_elapsed():
                        await session.broadcast({"type": "timer_update", "state": session.state_dict()})
        except Exception as exc:
            print(f"[clock-loop error] {exc}")


async def on_startup(app: web.Application):
    app["clock_task"] = asyncio.create_task(room_clock_loop())


async def on_cleanup(app: web.Application):
    app["clock_task"].cancel()


def create_app() -> web.Application:
    app = web.Application()
    app.router.add_get("/", http_index)
    app.router.add_get("/ws", ws_endpoint)
    app.on_startup.append(on_startup)
    app.on_cleanup.append(on_cleanup)
    return app


if __name__ == "__main__":
    host = os.environ.get("HOST", "0.0.0.0")
    port = int(os.environ.get("PORT", "8080"))
    web.run_app(create_app(), host=host, port=port)
