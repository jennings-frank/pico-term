# PICO-TERM

**A Dual-Silicon Retro BASIC Computer & CRT Serial Console for the Shrike-Fi (ESP32-S3 + Renesas ForgeFPGA)**

PICO-TERM transforms the Vicharak Shrike-Fi development board into a self-contained, wireless 1980s-style interactive microcomputer. At boot, the ESP32-S3 programs a soft-core **PicoRV32 RISC-V processor** onto the onboard **Renesas ForgeFPGA**, launches an offline Wi-Fi Access Point, and serves a curved, glowing green-phosphor CRT web terminal directly to your laptop, tablet, or smartphone browser—zero external monitors, serial adapters, or cloud dependencies required.

---

![pico-term screenshot](pico_term.png)

## Overview & The Nostalgic Factor

In the late 1970s and 1980s, engineers and hobbyists interacted with single-board microcontrollers—like the Intel 8031/8051 running **MCS-51 BASIC**—by hooking up a dumb serial terminal over RS-232. Powering on the board greeted you with a blinking cursor and a `READY >` prompt. You didn't wait for toolchains to compile or link; you typed line-numbered statements directly into memory, listed your code, poked hardware registers live, and watched results appear instantaneously on a cathode-ray tube.

**PICO-TERM** recreates that exact tactile workflow on modern dual-silicon hardware:

* **Authentic CRT Experience:** Features horizontal beam power-on expansion, scanlines, radial phosphor bloom, switchable **P31 Green**, **P3 Amber**, and **Classic White** screens, 40/80-column text modes, and synthesized WebAudio mechanical keyclicks and terminal bells.
* **Why FPGA + MCU is the Ideal Pairing:** Just as classic 1980s home computers paired a general-purpose CPU with custom co-processors (like the VIC-II or SID) accessed via `PEEK` and `POKE`, PICO-TERM pairs the ESP32-S3's Wi-Fi and BASIC interpreter with the ForgeFPGA's reconfigurable hardware fabric. While BASIC orchestrates program flow and user interaction, the FPGA executes deterministic hardware logic and exposes memory-mapped registers across the internal SPI bridge.

---

## System Architecture

```text
+-----------------------+       Wi-Fi / WebSockets       +------------------------+
|   Browser CRT UI      | <============================> |       ESP32-S3         |
|  - Green/Amber/White  |      [http://192.168.4.1](http://192.168.4.1)        |  - SoftAP ("PICO-TERM")|
|  - 40/80 Col & Full   |                                |  - BASIC Interpreter   |
|  - WebAudio Key/Bell  |                                |  - 256B Virtual RAM    |
+-----------------------+                                |  - LittleFS Storage    |
                                                         +-----------+------------+
                                                                     |
                                                          Internal SPI Bridge
                                                           (16-bit RW Frames)
                                                                     |
                                                         +-----------v------------+
                                                         |   Renesas ForgeFPGA    |
                                                         |     (SLG47910V)        |
                                                         |  - PicoRV32 Soft-Core  |
                                                         |  - 16 Regs (0x00-0x0F) |
                                                         +------------------------+
```

---

## Key Features

### Interactive BASIC Language & Runtime
* **Full Expression Engine:** Recursive-descent parser supporting `+`, `-`, `*`, `/`, `%`, `MOD`, nested parentheses `()`, and relational operators (`=`, `<>`, `<`, `>`, `<=`, `>=`).
* **Complete Control Flow:** `FOR...TO...STEP...NEXT` (up to 8 nested loops), `IF...THEN` (inline statements or line jumps), `GOTO`, `GOSUB...RETURN` (16-level call stack), `INPUT` (non-blocking interactive prompts), `REM`, `DELAY`, `END`, and `STOP`.
* **Built-In Functions:** `INT(x)`, `ABS(x)`, `RND(x)`, `PEEK(addr)`, `PIN(gpio)`, and `MILLIS()`.
* **Hardware & Memory Bus:**
  * `POKE addr, val` & `PEEK(addr)`: Reads/writes 256 bytes of virtual RAM. Addresses `0` through `15` (`0x00`–`0x0F`) automatically synchronize over SPI with the ForgeFPGA.
  * `FPGA val`: Sends a raw byte over SPI to the PicoRV32/FPGA bridge and displays the returned response byte.
  * `OUT gpio, state` & `PIN(gpio)`: Direct digital control and sensing on ESP32-S3 pins.
* **Flash Persistence & Monitor Tools:** `SAVE "NAME"`, `LOAD "NAME"`, `FILES`, `RENUM` (automatic line renumbering), `DUMP` (live 16-column hex memory/FPGA register inspector), `VARS` (active variable dump), and `DEMO` (built-in hardware sweep loader).

### Retro Terminal UX
* **Zero-Config Offline Hotspot:** Broadcasts its own Wi-Fi network (`PICO-TERM`) with a captive IP (`192.168.4.1`).
* **Touch & Keyboard Friendly:** Includes a bezel toolbar (`LIST`, `RUN`, `BREAK`, `DUMP`, `VARS`, `DEMO`, `CLS`, `HELP`, `40/80`, `PHOSPHOR`, `SFX`, `FULL`), Up/Down command history, `Ctrl+C` break interrupt, and `Alt+Enter` / `F11` fullscreen mode.

---

## Hardware & Software Requirements

* **Board:** Vicharak Shrike-Fi (ESP32-S3 + Renesas SLG47910V ForgeFPGA)
* **Cable:** USB-C data cable (or USB-C OTG adapter if flashing from Android via ArduinoDroid)
* **FPGA Bitstream:** `shrike_picorv32.bin` from Vicharak's official `vicharak-in/shrike` repository (or any custom ForgeFPGA `.bin` bitstream)
* **Arduino Libraries:**
  * `Shrike` (Vicharak ShrikeFlash library)
  * `ESP_Async_WebServer` (ESP32 Arduino Core 3.x compatible fork)
  * `Async_TCP`
  * Built-in ESP32 libraries: `WiFi`, `SPI`, `LittleFS`

> **Important Library Note:** Ensure only `ESP_Async_WebServer` and `Async_TCP` (with underscores) are installed. Remove any older `ESPAsyncWebServer` or `AsyncTCP` copies to prevent header redefinition conflicts on ESP32 Core 3.x.

---

## Setup & Installation

### 1. Prepare `bitstream.h`
1. Download `shrike_picorv32.bin` from `github.com/vicharak-in/shrike` (under `examples/picorv32/`).
2. Convert the binary file into a C byte array and save it as `bitstream.h` in the same folder as your `.ino` sketch:

```cpp
#pragma once
#include <Arduino.h>

const uint8_t shrike_picorv32_bin[] PROGMEM = {
  // 0xXX, 0xXX, ...
};

const size_t shrike_picorv32_bin_len = sizeof(shrike_picorv32_bin);
```

### 2. Configure Board Settings
In Arduino IDE or ArduinoDroid:
* **Board:** `ESP32S3 Dev Module`
* **Flash Size:** `4MB` (default partition scheme with LittleFS enabled)

### 3. Flash the Shrike-Fi
1. Connect your USB cable to the **UART** USB-C port on the Shrike-Fi (not the POWER-only port).
2. Compile and upload `PICO_TERM.ino`.
   * *If auto-reset does not trigger:* Hold **BOOT**, tap **RESET**, release **BOOT**, and retry upload.
3. On first boot, the ESP32-S3 mounts LittleFS, writes `/bitstream.bin`, and clocks the bitstream into the ForgeFPGA automatically.

---

## Getting Started

1. **Connect to Wi-Fi:** Open Wi-Fi settings on your phone or laptop and connect to **`PICO-TERM`** using password **`12345678`**.
   * *Mobile Tip:* If Android/iOS warns *"No internet access"*, select **Keep connection** (and temporarily disable Mobile Data if your browser tries to route around local IPs).
2. **Open the Console:** Navigate to **`http://192.168.4.1`** in your browser.
3. **Run the Built-In Demo:**
   * Click **`DEMO`** on the bottom toolbar, then click **`RUN`**.
   * Click **`DUMP`** to inspect the live hex values written to the FPGA's memory-mapped registers (`0x00`–`0x0F`).
4. **Go Fullscreen:** Click **`FULL`** on the toolbar (or press `Alt + Enter`) for an edge-to-edge CRT experience.

---

## Command Reference

### Statements (Immediate or Line-Numbered)
| Command | Syntax Example | Description |
| :--- | :--- | :--- |
| `PRINT` | `10 PRINT "VAL="; X` | Prints strings, expressions, and variables (`;` suppresses newline, `,` tabs). |
| `INPUT` | `10 INPUT "LIMIT: "; N` | Pauses execution and prompts the user for a numeric value or expression. |
| `LET` | `20 LET A = (B + 5) * 2` | Assigns an evaluated expression to a variable (`A`–`Z`). `LET` keyword is optional. |
| `IF...THEN` | `30 IF X >= 10 THEN 100` | Jumps to line number or executes an inline statement when condition is non-zero. |
| `FOR...NEXT` | `40 FOR I = 1 TO 10 STEP 2` | Loops variable `I` from start to end value until `NEXT I`. |
| `GOTO` | `50 GOTO 10` | Unconditional jump to target line number. |
| `GOSUB` / `RETURN` | `60 GOSUB 500` | Calls a subroutine and returns to the line following `GOSUB`. |
| `POKE` | `70 POKE 0, 255` | Writes a byte to VRAM (`0–255`). Addresses `0–15` write to the ForgeFPGA over SPI. |
| `FPGA` | `80 FPGA 170` | Transfers a raw byte over SPI to the PicoRV32/FPGA bridge and prints the response. |
| `OUT` | `90 OUT 2, 1` | Sets an ESP32-S3 GPIO pin `HIGH` (`1`) or `LOW` (`0`). |
| `DELAY` | `100 DELAY 250` | Pauses execution for `ms` milliseconds while listening for `BREAK`. |
| `BEEP` | `110 BEEP` | Triggers the retro terminal bell over WebAudio. |
| `END` / `STOP` | `120 END` | Halts program execution and returns to the `READY` prompt. |

### Monitor & File Commands
| Command | Description |
| :--- | :--- |
| `LIST` | Displays all stored program lines in ascending order and free memory. |
| `RUN` | Executes the stored program from the lowest line number. |
| `NEW` | Clears program memory and resets all variables (`A`–`Z`) to `0`. |
| `RENUM` | Renumbers all lines cleanly in increments of `10` (`10, 20, 30...`). |
| `DUMP` | Displays a 64-byte hex dump of VRAM, highlighting live FPGA registers (`0x00–0x0F`). |
| `VARS` | Prints all non-zero variables currently in memory. |
| `SAVE "NAME"` | Saves the current program to `/NAME.bas` on LittleFS flash. |
| `LOAD "NAME"` | Loads `/NAME.bas` from flash into program memory. |
| `FILES` | Lists all saved `.bas` programs stored on flash. |
| `CLS` | Clears the CRT screen. |
| `DEMO` | Loads a sample FPGA register-sweep program into memory. |

---

## Example Programs

### 1. Classic 8031 Project Euler Sum (Multiples of 3 and 5)
```basic
NEW
10 REM SUM OF MULTIPLES OF 3 OR 5 BELOW 1000
20 LET A = 0
30 FOR C = 1 TO 999
40 IF C - (INT(C / 3) * 3) = 0 THEN 70
50 IF C - (INT(C / 5) * 5) = 0 THEN 70
60 GOTO 80
70 LET A = A + C
80 NEXT C
90 PRINT "RESULT = "; A
100 BEEP
RUN
```

### 2. Interactive FPGA Register Sweeper
```basic
NEW
10 INPUT "ENTER STEP VALUE (1-32): "; S
20 FOR R = 0 TO 15
30 LET V = (R * S) MOD 256
40 POKE R, V
50 PRINT "FPGA REG "; R; " <- "; PEEK(R)
60 DELAY 50
70 NEXT R
80 BEEP
90 PRINT "SWEEP COMPLETE"
RUN
```
