#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <SPI.h>
#include <LittleFS.h>
#include <Shrike.h>
#include "bitstream.h"

// Wi-Fi Access Point Credentials
const char* AP_SSID = "PICO-TERM";
const char* AP_PASS = "12345678";

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");
ShrikeFlash fpga;

// --- BASIC Interpreter State ---
#define MAX_LINES 128
#define MAX_FOR_DEPTH 8
#define MAX_GOSUB_DEPTH 16

struct BasicLine {
  int lineNum;
  String code;
};

struct ForFrame {
  int varIdx;
  long endVal;
  long stepVal;
  int returnLineIdx;
};

BasicLine program[MAX_LINES];
int progCount = 0;
long vars[26] = {0};          // Variables A-Z
uint8_t vram[256] = {0};      // 256-byte memory (0-15 mapped to FPGA SPI)
ForFrame forStack[MAX_FOR_DEPTH];
int forSP = 0;
int gosubStack[MAX_GOSUB_DEPTH];
int gosubSP = 0;

volatile bool breakFlag = false;
volatile bool startRunRequested = false;
bool isRunning = false;

// Interactive INPUT state
volatile bool waitingForInput = false;
int inputTargetVar = -1;
long inputReceivedVal = 0;

// --- CRT Terminal Output ---
void crtPrint(const String& msg) {
  ws.textAll(msg);
  Serial.print(msg);
}

void crtState(const String& state) {
  ws.textAll("\x1B" + state);
}

// --- FPGA SPI Bridge Helper ---
uint8_t fpgaXfer(uint8_t addr, uint8_t val, bool isWrite) {
  uint16_t frame = ((isWrite ? 1 : 0) << 15) | ((addr & 0x7F) << 8) | val;
  uint16_t resp = SPI.transfer16(frame);
  return (uint8_t)(resp & 0xFF);
}

// --- Retro CRT Web UI ---
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
  <title>PICO-TERM BASIC CRT</title>
  <style>
    :root {
      --fg: #33ff66;
      --bg-core: #0d2b14;
      --bg-edge: #020a04;
      --glow: rgba(51, 255, 102, 0.38);
      --font-sz: 14px;
    }
    body.amber {
      --fg: #ffb000;
      --bg-core: #2b1d05;
      --bg-edge: #0a0601;
      --glow: rgba(255, 176, 0, 0.38);
    }
    body.white {
      --fg: #e6f2ff;
      --bg-core: #1a222b;
      --bg-edge: #05080a;
      --glow: rgba(230, 242, 255, 0.32);
    }
    body.col40 { --font-sz: 18px; }
    * { box-sizing: border-box; }
    body {
      background: #070807; margin: 0; height: 100dvh;
      display: flex; flex-direction: column; justify-content: center; align-items: center;
      font-family: 'Courier New', Courier, monospace; overflow: hidden;
      user-select: none;
    }
    #bezel {
      width: 96vw; height: 95dvh; max-width: 960px;
      background: linear-gradient(145deg, #232723, #151815);
      border-radius: 26px; padding: 14px;
      display: flex; flex-direction: column;
      box-shadow: 0 12px 45px rgba(0,0,0,0.92), inset 0 2px 3px rgba(255,255,255,0.08);
      transition: all 0.2s ease;
    }
    /* Expanded Fullscreen Mode */
    body.is-fullscreen #bezel {
      width: 100vw; height: 100dvh; max-width: none;
      border-radius: 0; padding: 8px;
    }
    body.is-fullscreen #crt {
      border-radius: 8px;
    }
    #crt {
      flex: 1; background: radial-gradient(circle, var(--bg-core) 0%, var(--bg-edge) 94%);
      border-radius: 18px; padding: 16px; position: relative;
      display: flex; flex-direction: column; overflow: hidden;
      color: var(--fg); text-shadow: 0 0 6px var(--glow);
      box-shadow: inset 0 0 60px rgba(0,0,0,0.95), 0 0 22px var(--glow);
      animation: crtTurnOn 0.45s cubic-bezier(0.23, 1, 0.32, 1);
    }
    @keyframes crtTurnOn {
      0% { transform: scale(1, 0.004); filter: brightness(8); }
      55% { transform: scale(1, 0.008); filter: brightness(4); }
      100% { transform: scale(1, 1); filter: brightness(1); }
    }
    #crt::after {
      content: ""; position: absolute; inset: 0;
      background: linear-gradient(rgba(18,16,16,0) 50%, rgba(0,0,0,0.34) 50%);
      background-size: 100% 3px; pointer-events: none;
    }
    #header {
      display: flex; justify-content: space-between; align-items: center;
      font-size: 11px; opacity: 0.9; border-bottom: 1px solid var(--fg);
      padding-bottom: 5px; margin-bottom: 8px; letter-spacing: 0.5px;
    }
    #output {
      flex: 1; overflow-y: auto; white-space: pre-wrap; word-break: break-word;
      font-size: var(--font-sz); line-height: 1.38; user-select: text;
    }
    #input-line {
      display: flex; align-items: center; font-size: var(--font-sz);
      margin-top: 6px; padding-top: 5px; border-top: 1px dashed rgba(255,255,255,0.15);
    }
    #prompt-char { font-weight: bold; animation: blink 1.1s step-end infinite; }
    @keyframes blink { 50% { opacity: 0.35; } }
    input {
      background: transparent; border: none; color: var(--fg);
      text-shadow: 0 0 6px var(--glow); font-family: inherit;
      font-size: var(--font-sz); outline: none; flex: 1; margin-left: 6px;
    }
    #toolbar {
      display: flex; gap: 6px; margin-top: 10px; flex-wrap: wrap;
      justify-content: space-between; align-items: center;
    }
    .btn-group { display: flex; gap: 5px; flex-wrap: wrap; }
    .btn {
      background: #272b27; color: #cfd6cf; border: 1px solid #3c423c;
      border-radius: 6px; padding: 6px 9px; font-family: inherit;
      font-size: 11px; font-weight: bold; cursor: pointer;
    }
    .btn:active { background: var(--fg); color: #000; }
    .btn-stop { border-color: #a33; color: #ff7777; }
    .led {
      width: 8px; height: 8px; border-radius: 50%; background: #33ff66;
      box-shadow: 0 0 8px #33ff66; display: inline-block; margin-right: 5px;
    }
    .led-busy { background: #ffb000 !important; box-shadow: 0 0 8px #ffb000 !important; }
    #badge {
      background: rgba(255,255,255,0.08); padding: 2px 6px; border-radius: 4px;
      font-size: 10px; margin-left: 6px;
    }
  </style>
</head>
<body>
  <div id="bezel">
    <div id="crt" onclick="document.getElementById('cmd').focus()">
      <div id="header">
        <span><span id="led" class="led"></span>PICO-TERM // ESP32-S3 + FORGEFPGA<span id="badge">READY</span></span>
        <span id="status">LINK UP</span>
      </div>
      <div id="output"></div>
      <div id="input-line">
        <span id="prompt-char">&gt;</span>
        <input id="cmd" type="text" autofocus autocomplete="off" autocapitalize="characters" spellcheck="false">
      </div>
    </div>
    <div id="toolbar">
      <div class="btn-group">
        <button class="btn" onclick="sendQuick('LIST')">LIST</button>
        <button class="btn" onclick="sendQuick('RUN')">RUN</button>
        <button class="btn btn-stop" onclick="sendStop()">BREAK</button>
        <button class="btn" onclick="sendQuick('DUMP')">DUMP</button>
        <button class="btn" onclick="sendQuick('VARS')">VARS</button>
        <button class="btn" onclick="sendQuick('DEMO')">DEMO</button>
        <button class="btn" onclick="sendQuick('CLS')">CLS</button>
        <button class="btn" onclick="sendQuick('HELP')">HELP</button>
      </div>
      <div class="btn-group">
        <button class="btn" onclick="toggleCols()">40/80</button>
        <button class="btn" onclick="cycleTheme()">PHOSPHOR</button>
        <button class="btn" id="sndBtn" onclick="toggleSound()">SFX:ON</button>
        <button class="btn" id="fsBtn" onclick="toggleFullscreen()">FULL</button>
      </div>
    </div>
  </div>

  <script>
    const out = document.getElementById('output');
    const cmd = document.getElementById('cmd');
    const statusEl = document.getElementById('status');
    const ledEl = document.getElementById('led');
    const badgeEl = document.getElementById('badge');
    const promptEl = document.getElementById('prompt-char');
    const fsBtn = document.getElementById('fsBtn');
    let ws;
    let history = [], histIdx = -1;
    const themes = ['', 'amber', 'white'];
    let themeIdx = 0;
    let soundOn = true;

    const audioCtx = new (window.AudioContext || window.webkitAudioContext)();
    function beep(freq = 880, dur = 0.08, type = 'square', vol = 0.035) {
      if (!soundOn) return;
      if (audioCtx.state === 'suspended') audioCtx.resume();
      const osc = audioCtx.createOscillator();
      const gain = audioCtx.createGain();
      osc.type = type; osc.frequency.value = freq;
      gain.gain.setValueAtTime(vol, audioCtx.currentTime);
      gain.gain.exponentialRampToValueAtTime(0.0001, audioCtx.currentTime + dur);
      osc.connect(gain); gain.connect(audioCtx.destination);
      osc.start(); osc.stop(audioCtx.currentTime + dur);
    }

    const bootLines = [
      "PICO-TERM ROM BIOS V2.4 (C) 1981-2026",
      "CHECKING 256B VIRTUAL RAM........ OK",
      "SYNCING RENESAS FORGEFPGA........ OK",
      "PICORV32 RISC-V CORE............. ONLINE",
      "TYPE 'HELP' OR 'DEMO' TO BEGIN",
      "READY\n"
    ];
    let bIdx = 0;
    function runBoot() {
      if (bIdx < bootLines.length) {
        out.textContent += bootLines[bIdx++] + "\n";
        setTimeout(runBoot, 95);
      }
    }
    runBoot();

    function setModeBadge(mode) {
      badgeEl.textContent = mode;
      if (mode === 'RUN') {
        ledEl.classList.add('led-busy');
        promptEl.textContent = '*';
      } else if (mode === 'INPUT') {
        ledEl.classList.add('led-busy');
        promptEl.textContent = '?';
      } else {
        ledEl.classList.remove('led-busy');
        promptEl.textContent = '>';
      }
    }

    function connectWS() {
      ws = new WebSocket(`ws://${location.host}/ws`);
      ws.onopen = () => { statusEl.textContent = '9600 BAUD'; ledEl.style.background = '#33ff66'; };
      ws.onclose = () => { statusEl.textContent = 'NO CARRIER'; ledEl.style.background = '#ff4444'; setTimeout(connectWS, 1500); };
      ws.onmessage = (e) => {
        if (e.data === '\x0C') { out.textContent = ''; return; }
        if (e.data === '\x07') { beep(940, 0.16, 'square', 0.05); return; }
        if (e.data.startsWith('\x1B')) { setModeBadge(e.data.slice(1)); return; }
        out.textContent += e.data;
        if (out.textContent.length > 18000) out.textContent = out.textContent.slice(-14000);
        out.scrollTop = out.scrollHeight;
      };
    }
    connectWS();

    function sendLine(line) {
      beep(620, 0.025, 'triangle', 0.03);
      out.textContent += promptEl.textContent + line + '\n';
      if (ws && ws.readyState === WebSocket.OPEN) ws.send(line);
      out.scrollTop = out.scrollHeight;
    }

    function sendQuick(c) { sendLine(c); cmd.focus(); }
    function sendStop() {
      beep(300, 0.09, 'sawtooth', 0.04);
      if (ws && ws.readyState === WebSocket.OPEN) ws.send('__BREAK__');
    }
    function cycleTheme() {
      themeIdx = (themeIdx + 1) % themes.length;
      document.body.classList.remove('amber', 'white');
      if (themes[themeIdx]) document.body.classList.add(themes[themeIdx]);
      beep(740, 0.03);
    }
    function toggleCols() {
      document.body.classList.toggle('col40');
      beep(680, 0.03);
    }
    function toggleSound() {
      soundOn = !soundOn;
      document.getElementById('sndBtn').textContent = soundOn ? 'SFX:ON' : 'SFX:OFF';
      if (soundOn) beep(880, 0.04);
    }

    // Fullscreen Toggle (Browser Fullscreen API + edge-to-edge fallback)
    function updateFsUI(active) {
      document.body.classList.toggle('is-fullscreen', active);
      fsBtn.textContent = active ? 'EXIT' : 'FULL';
      cmd.focus();
    }
    function toggleFullscreen() {
      beep(780, 0.03);
      const docEl = document.documentElement;
      const inNativeFs = document.fullscreenElement || document.webkitFullscreenElement;
      if (!inNativeFs && !document.body.classList.contains('is-fullscreen')) {
        if (docEl.requestFullscreen) {
          docEl.requestFullscreen().then(() => updateFsUI(true)).catch(() => updateFsUI(true));
        } else if (docEl.webkitRequestFullscreen) {
          docEl.webkitRequestFullscreen();
          updateFsUI(true);
        } else {
          updateFsUI(true);
        }
      } else {
        if (document.exitFullscreen && inNativeFs) {
          document.exitFullscreen().catch(() => {});
        } else if (document.webkitExitFullscreen && inNativeFs) {
          document.webkitExitFullscreen();
        }
        updateFsUI(false);
      }
    }
    document.addEventListener('fullscreenchange', () => {
      updateFsUI(Boolean(document.fullscreenElement));
    });

    cmd.addEventListener('input', () => beep(1100, 0.012, 'triangle', 0.015));

    cmd.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') {
        const line = cmd.value;
        if (line.trim() && badgeEl.textContent !== 'INPUT') {
          history.unshift(line);
          histIdx = -1;
        }
        sendLine(line);
        cmd.value = '';
      } else if (e.key === 'ArrowUp') {
        e.preventDefault();
        if (histIdx + 1 < history.length) { histIdx++; cmd.value = history[histIdx]; }
      } else if (e.key === 'ArrowDown') {
        e.preventDefault();
        if (histIdx > 0) { histIdx--; cmd.value = history[histIdx]; }
        else { histIdx = -1; cmd.value = ''; }
      } else if (e.ctrlKey && (e.key === 'c' || e.key === 'C')) {
        e.preventDefault();
        sendStop();
      } else if (e.altKey && e.key === 'Enter') {
        e.preventDefault();
        toggleFullscreen();
      }
    });
  </script>
</body>
</html>
)rawliteral";

// --- Recursive Descent Expression Parser ---
class ExprParser {
  const char* s;
  int pos;

  void skipSpaces() { while (s[pos] == ' ' || s[pos] == '\t') pos++; }

  long parseFactor() {
    skipSpaces();
    if (s[pos] == '(') {
      pos++;
      long v = parseComparison();
      skipSpaces();
      if (s[pos] == ')') pos++;
      return v;
    }
    if (s[pos] == '-') { pos++; return -parseFactor(); }
    if (s[pos] == '+') { pos++; return parseFactor(); }

    if (strncmp(&s[pos], "INT(", 4) == 0) {
      pos += 4; long v = parseComparison(); skipSpaces(); if (s[pos] == ')') pos++; return v;
    }
    if (strncmp(&s[pos], "ABS(", 4) == 0) {
      pos += 4; long v = parseComparison(); skipSpaces(); if (s[pos] == ')') pos++; return abs(v);
    }
    if (strncmp(&s[pos], "RND(", 4) == 0) {
      pos += 4; long v = parseComparison(); skipSpaces(); if (s[pos] == ')') pos++;
      return (v > 0) ? random(0, v) : 0;
    }
    if (strncmp(&s[pos], "PEEK(", 5) == 0) {
      pos += 5; long addr = parseComparison(); skipSpaces(); if (s[pos] == ')') pos++;
      addr &= 0xFF;
      if (addr < 16) vram[addr] = fpgaXfer((uint8_t)addr, 0, false);
      return vram[addr];
    }
    if (strncmp(&s[pos], "PIN(", 4) == 0) {
      pos += 4; long p = parseComparison(); skipSpaces(); if (s[pos] == ')') pos++;
      pinMode(p, INPUT);
      return digitalRead(p);
    }
    if (strncmp(&s[pos], "MILLIS()", 8) == 0) {
      pos += 8; return (long)millis();
    }

    if (s[pos] >= 'A' && s[pos] <= 'Z' && !isalnum(s[pos + 1])) {
      int idx = s[pos] - 'A';
      pos++;
      return vars[idx];
    }

    long num = 0;
    while (isdigit(s[pos])) {
      num = num * 10 + (s[pos] - '0');
      pos++;
    }
    return num;
  }

  long parseTerm() {
    long v = parseFactor();
    while (true) {
      skipSpaces();
      if (s[pos] == '*') { pos++; v *= parseFactor(); }
      else if (s[pos] == '/') {
        pos++; long d = parseFactor();
        v = (d != 0) ? (v / d) : 0;
      }
      else if (s[pos] == '%') {
        pos++; long d = parseFactor();
        v = (d != 0) ? (v % d) : 0;
      }
      else if (strncmp(&s[pos], "MOD", 3) == 0 && !isalnum(s[pos + 3])) {
        pos += 3; long d = parseFactor();
        v = (d != 0) ? (v % d) : 0;
      }
      else break;
    }
    return v;
  }

  long parseExpr() {
    long v = parseTerm();
    while (true) {
      skipSpaces();
      if (s[pos] == '+') { pos++; v += parseTerm(); }
      else if (s[pos] == '-') { pos++; v -= parseTerm(); }
      else break;
    }
    return v;
  }

public:
  long parseComparison() {
    long lhs = parseExpr();
    skipSpaces();
    if (strncmp(&s[pos], "<>", 2) == 0) { pos += 2; return lhs != parseExpr(); }
    if (strncmp(&s[pos], "<=", 2) == 0) { pos += 2; return lhs <= parseExpr(); }
    if (strncmp(&s[pos], ">=", 2) == 0) { pos += 2; return lhs >= parseExpr(); }
    if (s[pos] == '=') { pos++; return lhs == parseExpr(); }
    if (s[pos] == '<') { pos++; return lhs < parseExpr(); }
    if (s[pos] == '>') { pos++; return lhs > parseExpr(); }
    return lhs;
  }

  long eval(const String& expr) {
    s = expr.c_str();
    pos = 0;
    return parseComparison();
  }
};

ExprParser parser;

// --- Program Line Management ---
int findLineIndex(int lineNum) {
  for (int i = 0; i < progCount; i++) {
    if (program[i].lineNum == lineNum) return i;
  }
  return -1;
}

void storeLine(int num, String code) {
  code.trim();
  int idx = findLineIndex(num);
  if (idx >= 0) {
    if (code.length() == 0) {
      for (int j = idx; j < progCount - 1; j++) program[j] = program[j + 1];
      progCount--;
    } else {
      program[idx].code = code;
    }
    return;
  }
  if (code.length() > 0 && progCount < MAX_LINES) {
    program[progCount++] = {num, code};
    for (int i = 0; i < progCount - 1; i++) {
      for (int j = i + 1; j < progCount; j++) {
        if (program[i].lineNum > program[j].lineNum) {
          BasicLine tmp = program[i]; program[i] = program[j]; program[j] = tmp;
        }
      }
    }
  }
}

void loadDemoProgram() {
  progCount = 0;
  storeLine(10, "REM PICO-TERM FPGA BUS & EULER DEMO");
  storeLine(20, "PRINT \"--- FPGA REGISTER SWEEP ---\"");
  storeLine(30, "FOR I = 0 TO 7");
  storeLine(40, "POKE I, (I + 1) * 17");
  storeLine(50, "PRINT \"REG \"; I; \" = \"; PEEK(I)");
  storeLine(60, "DELAY 80");
  storeLine(70, "NEXT I");
  storeLine(80, "BEEP");
  storeLine(90, "PRINT \"DEMO COMPLETE! TYPE 'DUMP' TO INSPECT VRAM\"");
  crtPrint("DEMO PROGRAM LOADED (9 LINES). TYPE 'RUN'.\nREADY\n");
}

void printHexDump() {
  crtPrint("ADDR  00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F\n");
  crtPrint("-----------------------------------------------------\n");
  for (int row = 0; row < 4; row++) {
    char lineBuf[80];
    int base = row * 16;
    sprintf(lineBuf, "00%02X: ", base);
    String rowStr = String(lineBuf);
    for (int col = 0; col < 16; col++) {
      uint8_t addr = base + col;
      if (addr < 16) vram[addr] = fpgaXfer(addr, 0, false);
      char hexB[4];
      sprintf(hexB, "%02X ", vram[addr]);
      rowStr += hexB;
    }
    if (row == 0) rowStr += " [FPGA]";
    crtPrint(rowStr + "\n");
  }
  crtPrint("READY\n");
}

void printVars() {
  String outStr = "";
  int shown = 0;
  for (int i = 0; i < 26; i++) {
    if (vars[i] != 0) {
      outStr += String((char)('A' + i)) + "=" + String(vars[i]) + "  ";
      shown++;
      if (shown % 6 == 0) outStr += "\n";
    }
  }
  if (shown == 0) outStr = "ALL VARIABLES = 0";
  crtPrint(outStr + "\nREADY\n");
}

void renumberProgram() {
  for (int i = 0; i < progCount; i++) {
    program[i].lineNum = (i + 1) * 10;
  }
  crtPrint("RENUMBERED (10.." + String(progCount * 10) + ")\nREADY\n");
}

// --- Statement Executor ---
int execStatement(String stmt, int currentIdx) {
  stmt.trim();
  if (stmt.length() == 0) return -1;

  String upper = "";
  bool inQuotes = false;
  for (size_t i = 0; i < stmt.length(); i++) {
    char c = stmt[i];
    if (c == '"') inQuotes = !inQuotes;
    upper += inQuotes ? c : (char)toupper(c);
  }
  stmt = upper;

  if (stmt.startsWith("REM")) return -1;
  if (stmt == "END" || stmt == "STOP") return -2;
  if (stmt == "CLS") { crtPrint("\x0C"); return -1; }
  if (stmt == "BEEP") { crtPrint("\x07"); return -1; }
  if (stmt == "DEMO") { loadDemoProgram(); return -1; }
  if (stmt == "DUMP") { printHexDump(); return -1; }
  if (stmt == "VARS") { printVars(); return -1; }
  if (stmt == "RENUM") { renumberProgram(); return -1; }

  if (stmt == "HELP") {
    crtPrint("STATEMENTS: PRINT, INPUT, LET, IF..THEN, FOR..TO..STEP,\n");
    crtPrint("NEXT, GOTO, GOSUB, RETURN, POKE, PEEK(), OUT, PIN(),\n");
    crtPrint("FPGA, DELAY, BEEP, END, STOP\n");
    crtPrint("MONITOR   : LIST, RUN, NEW, RENUM, DUMP, VARS, DEMO,\n");
    crtPrint("            SAVE \"F\", LOAD \"F\", FILES, CLS\n");
    crtPrint("READY\n");
    return -1;
  }

  if (stmt == "NEW") {
    progCount = 0;
    forSP = 0; gosubSP = 0;
    memset(vars, 0, sizeof(vars));
    crtPrint("MEMORY CLEARED\nREADY\n");
    return -1;
  }

  if (stmt == "LIST") {
    for (int i = 0; i < progCount; i++) {
      crtPrint(String(program[i].lineNum) + " " + program[i].code + "\n");
    }
    crtPrint("FREE: " + String((MAX_LINES - progCount) * 32) + " BYTES\nREADY\n");
    return -1;
  }

  if (stmt == "FILES") {
    File root = LittleFS.open("/");
    File file = root.openNextFile();
    while (file) {
      String fn = String(file.name());
      if (fn.endsWith(".bas")) crtPrint("  " + fn + " (" + String(file.size()) + "B)\n");
      file = root.openNextFile();
    }
    crtPrint("READY\n");
    return -1;
  }

  if (stmt.startsWith("SAVE ")) {
    String name = stmt.substring(5); name.replace("\"", ""); name.trim();
    if (!name.endsWith(".bas")) name += ".bas";
    if (!name.startsWith("/")) name = "/" + name;
    File f = LittleFS.open(name, "w");
    if (f) {
      for (int i = 0; i < progCount; i++) {
        f.println(String(program[i].lineNum) + " " + program[i].code);
      }
      f.close();
      crtPrint("SAVED " + name + "\nREADY\n");
    } else crtPrint("SAVE ERROR\n");
    return -1;
  }

  if (stmt.startsWith("LOAD ")) {
    String name = stmt.substring(5); name.replace("\"", ""); name.trim();
    if (!name.endsWith(".bas")) name += ".bas";
    if (!name.startsWith("/")) name = "/" + name;
    File f = LittleFS.open(name, "r");
    if (f) {
      progCount = 0;
      while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        int sp = line.indexOf(' ');
        if (sp > 0 && isDigit(line[0])) {
          storeLine(line.substring(0, sp).toInt(), line.substring(sp + 1));
        }
      }
      f.close();
      crtPrint("LOADED " + name + "\nREADY\n");
    } else crtPrint("FILE NOT FOUND\n");
    return -1;
  }

  // Interactive INPUT ["Prompt";] V
  if (stmt.startsWith("INPUT ")) {
    String rest = stmt.substring(6); rest.trim();
    String prompt = "? ";
    String varPart = rest;
    int semi = rest.indexOf(';');
    if (semi > 0 && rest.startsWith("\"")) {
      int endQ = rest.indexOf('"', 1);
      if (endQ > 0) prompt = rest.substring(1, endQ);
      varPart = rest.substring(semi + 1);
      varPart.trim();
    }
    if (varPart.length() == 1 && varPart[0] >= 'A' && varPart[0] <= 'Z') {
      inputTargetVar = varPart[0] - 'A';
      waitingForInput = true;
      crtPrint(prompt);
      crtState("INPUT");
      while (waitingForInput && !breakFlag) {
        delay(10);
      }
      crtState("RUN");
      if (breakFlag) return -2;
      vars[inputTargetVar] = inputReceivedVal;
      return -1;
    }
  }

  // PRINT with semicolon/comma concatenation
  if (stmt.startsWith("PRINT")) {
    String rest = stmt.substring(5);
    rest.trim();
    if (rest.length() == 0) { crtPrint("\n"); return -1; }
    bool newline = true;
    if (rest.endsWith(";")) { newline = false; rest.remove(rest.length() - 1); }

    int idx = 0;
    while (idx < (int)rest.length()) {
      while (idx < (int)rest.length() && (rest[idx] == ' ' || rest[idx] == ';')) idx++;
      if (idx >= (int)rest.length()) break;
      if (rest[idx] == ',') { crtPrint("\t"); idx++; continue; }

      if (rest[idx] == '"') {
        int endQ = rest.indexOf('"', idx + 1);
        if (endQ < 0) endQ = rest.length();
        crtPrint(rest.substring(idx + 1, endQ));
        idx = endQ + 1;
      } else {
        int nextSep = rest.length();
        for (int k = idx; k < (int)rest.length(); k++) {
          if (rest[k] == ';' || rest[k] == ',') { nextSep = k; break; }
        }
        String token = rest.substring(idx, nextSep);
        token.trim();
        if (token.length() > 0) crtPrint(String(parser.eval(token)));
        idx = nextSep;
      }
    }
    if (newline) crtPrint("\n");
    return -1;
  }

  // LET A = expr (or implicit A = expr)
  if (stmt.startsWith("LET ") || (stmt.length() >= 3 && isAlpha(stmt[0]) && stmt.indexOf('=') > 0 && !stmt.startsWith("IF ") && !stmt.startsWith("FOR "))) {
    String expr = stmt.startsWith("LET ") ? stmt.substring(4) : stmt;
    int eq = expr.indexOf('=');
    if (eq > 0) {
      String lhs = expr.substring(0, eq); lhs.trim();
      if (lhs.length() == 1 && lhs[0] >= 'A' && lhs[0] <= 'Z') {
        vars[lhs[0] - 'A'] = parser.eval(expr.substring(eq + 1));
        return -1;
      }
    }
  }

  // IF cond THEN stmt/line  OR  IF cond GOTO line
  if (stmt.startsWith("IF ")) {
    int thenIdx = stmt.indexOf(" THEN ");
    int gotoIdx = stmt.indexOf(" GOTO ");
    int splitIdx = (thenIdx > 0) ? thenIdx : gotoIdx;
    if (splitIdx > 0) {
      String cond = stmt.substring(3, splitIdx);
      String action = stmt.substring(splitIdx + 6);
      action.trim();
      if (parser.eval(cond) != 0) {
        if (isDigit(action[0])) {
          int target = findLineIndex(action.toInt());
          return (target >= 0) ? target : -2;
        }
        return execStatement(action, currentIdx);
      }
      return -1;
    }
  }

  // FOR V = start TO end [STEP s]
  if (stmt.startsWith("FOR ")) {
    String rest = stmt.substring(4);
    int eq = rest.indexOf('=');
    int toIdx = rest.indexOf(" TO ");
    if (eq > 0 && toIdx > eq && forSP < MAX_FOR_DEPTH) {
      String vStr = rest.substring(0, eq); vStr.trim();
      int vIdx = vStr[0] - 'A';
      long startVal = parser.eval(rest.substring(eq + 1, toIdx));
      int stepIdx = rest.indexOf(" STEP ", toIdx);
      long endVal = (stepIdx > 0) ? parser.eval(rest.substring(toIdx + 4, stepIdx))
                                  : parser.eval(rest.substring(toIdx + 4));
      long stepVal = (stepIdx > 0) ? parser.eval(rest.substring(stepIdx + 6)) : 1;

      vars[vIdx] = startVal;
      forStack[forSP++] = {vIdx, endVal, stepVal, currentIdx};
      return -1;
    }
  }

  // NEXT [V]
  if (stmt.startsWith("NEXT")) {
    if (forSP > 0) {
      ForFrame& f = forStack[forSP - 1];
      vars[f.varIdx] += f.stepVal;
      bool done = (f.stepVal >= 0) ? (vars[f.varIdx] > f.endVal) : (vars[f.varIdx] < f.endVal);
      if (!done) return f.returnLineIdx + 1;
      forSP--;
      return -1;
    }
  }

  // GOTO line
  if (stmt.startsWith("GOTO ")) {
    int target = findLineIndex(parser.eval(stmt.substring(5)));
    if (target >= 0) return target;
    crtPrint("UNDEFINED LINE\n");
    return -2;
  }

  // GOSUB line
  if (stmt.startsWith("GOSUB ")) {
    if (gosubSP < MAX_GOSUB_DEPTH) {
      int target = findLineIndex(parser.eval(stmt.substring(6)));
      if (target >= 0) {
        gosubStack[gosubSP++] = currentIdx + 1;
        return target;
      }
    }
    crtPrint("GOSUB ERROR\n");
    return -2;
  }

  // RETURN
  if (stmt == "RETURN") {
    if (gosubSP > 0) return gosubStack[--gosubSP];
    crtPrint("RETURN WITHOUT GOSUB\n");
    return -2;
  }

  // POKE addr, val
  if (stmt.startsWith("POKE ")) {
    String rest = stmt.substring(5);
    int comma = rest.indexOf(',');
    if (comma > 0) {
      uint8_t addr = (uint8_t)parser.eval(rest.substring(0, comma));
      uint8_t val = (uint8_t)parser.eval(rest.substring(comma + 1));
      vram[addr] = val;
      if (addr < 16) fpgaXfer(addr, val, true);
      return -1;
    }
  }

  // OUT pin, state
  if (stmt.startsWith("OUT ")) {
    String rest = stmt.substring(4);
    int comma = rest.indexOf(',');
    if (comma > 0) {
      int pin = (int)parser.eval(rest.substring(0, comma));
      int val = (int)parser.eval(rest.substring(comma + 1));
      pinMode(pin, OUTPUT);
      digitalWrite(pin, val ? HIGH : LOW);
      return -1;
    }
  }

  // FPGA val
  if (stmt.startsWith("FPGA ")) {
    uint8_t val = (uint8_t)parser.eval(stmt.substring(5));
    uint8_t resp = SPI.transfer(val);
    crtPrint("FPGA TX: 0x" + String(val, HEX) + " -> RX: 0x" + String(resp, HEX) + "\n");
    return -1;
  }

  // DELAY ms
  if (stmt.startsWith("DELAY ")) {
    long ms = parser.eval(stmt.substring(6));
    unsigned long start = millis();
    while (millis() - start < (unsigned long)ms) {
      if (breakFlag) return -2;
      delay(5);
    }
    return -1;
  }

  crtPrint("ERROR: BAD SYNTAX\nREADY\n");
  return -2;
}

void runProgram() {
  isRunning = true;
  breakFlag = false;
  forSP = 0;
  gosubSP = 0;
  int pc = 0;
  crtState("RUN");

  while (pc >= 0 && pc < progCount) {
    if (breakFlag) {
      crtPrint("\nBREAK IN LINE " + String(program[pc].lineNum) + "\n");
      break;
    }
    int nextPC = execStatement(program[pc].code, pc);
    if (nextPC == -2) break;
    pc = (nextPC >= 0) ? nextPC : (pc + 1);
    yield();
  }
  isRunning = false;
  waitingForInput = false;
  crtState("READY");
  crtPrint("READY\n");
}

void handleCommand(String raw) {
  raw.trim();
  if (raw == "__BREAK__") { breakFlag = true; waitingForInput = false; return; }

  if (waitingForInput) {
    String upper = raw; upper.toUpperCase();
    inputReceivedVal = parser.eval(upper);
    waitingForInput = false;
    return;
  }

  if (raw.length() == 0) return;

  int spaceIdx = raw.indexOf(' ');
  if (spaceIdx > 0 && isDigit(raw[0])) {
    storeLine(raw.substring(0, spaceIdx).toInt(), raw.substring(spaceIdx + 1));
  } else if (isDigit(raw[0])) {
    storeLine(raw.toInt(), "");
  } else {
    String upper = raw; upper.trim(); upper.toUpperCase();
    if (upper == "RUN") {
      if (!isRunning) startRunRequested = true;
    } else {
      execStatement(raw, -1);
    }
  }
}

void onWsEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
               AwsEventType type, void* arg, uint8_t* data, size_t len) {
  if (type == WS_EVT_DATA) {
    String msg = "";
    for (size_t i = 0; i < len; i++) msg += (char)data[i];
    handleCommand(msg);
  }
}

void setup() {
  Serial.begin(115200);

  if (LittleFS.begin(true)) {
    File f = LittleFS.open("/bitstream.bin", "w");
    if (f) {
      f.write(shrike_picorv32_bin, shrike_picorv32_bin_len);
      f.close();
    }
  }

  fpga.begin();
  fpga.flash("/bitstream.bin", shrike_picorv32_bin_len);
  delay(100);

  WiFi.softAP(AP_SSID, AP_PASS);

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send_P(200, "text/html", index_html);
  });
  server.begin();
}

void loop() {
  ws.cleanupClients();
  if (startRunRequested) {
    startRunRequested = false;
    runProgram();
  }
}
